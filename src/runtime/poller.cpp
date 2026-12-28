#include "runtime/poller.h"

#include <windows.h>
#include <avrt.h>
#include <timeapi.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "runtime/log.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace et {

namespace {
std::string DescribeDevice(const DeviceInfo& d) {
    char buf[256];
    if (d.vidPidKnown) {
        std::snprintf(buf, sizeof(buf), "slot %d, VID %04X PID %04X (v%04X) - %s %s", d.slot, d.vid, d.pid,
                      d.productVersion, d.desc ? d.desc->name : "manette non repertoriee",
                      d.desc ? TransportName(d.desc->transport) : "");
    } else {
        std::snprintf(buf, sizeof(buf), "slot %d, VID/PID inconnus", d.slot);
    }
    return buf;
}
}  // namespace

Poller::Poller(std::unique_ptr<IInputSource> source) : source_(std::move(source)) {}

Poller::~Poller() { Stop(); }

void Poller::Start() {
    if (thread_.joinable()) return;
    running_.store(true);
    thread_ = std::jthread([this](std::stop_token st) { Run(st); });
}

void Poller::Stop() {
    if (!thread_.joinable()) return;
    thread_.request_stop();
    thread_.join();
    running_.store(false);
}

namespace {
uint64_t PackSticks(const RawState& s) {
    auto u = [](int16_t v) { return static_cast<uint64_t>(static_cast<uint16_t>(v)); };
    return u(s.lx) | (u(s.ly) << 16) | (u(s.rx) << 32) | (u(s.ry) << 48);
}
}  // namespace

Poller::StickOut Poller::ProcessedSticks() const {
    const uint64_t v = outSticks_.load(std::memory_order_relaxed);
    auto s = [v](int sh) { return static_cast<int16_t>(static_cast<uint16_t>((v >> sh) & 0xFFFF)); };
    return {s(0), s(16), s(32), s(48)};
}

PollerStatus Poller::Status() const {
    std::lock_guard lk(m_);
    return status_;
}

void Poller::Publish(const PollerStatus& s) {
    std::lock_guard lk(m_);
    status_ = s;
}

void Poller::SetSink(IOutputSink* sink) {
    sink_.store(sink, std::memory_order_release);
    if (!running_.load()) return;
    // Attendre deux iterations completes : l'ancienne sortie n'est plus utilisee.
    const uint64_t e0 = epoch_.load(std::memory_order_acquire);
    for (int i = 0; i < 500 && epoch_.load(std::memory_order_acquire) < e0 + 2; ++i) Sleep(1);
}

uint64_t Poller::SetEngineConfig(const EngineConfig& cfg) {
    std::lock_guard lk(cfgM_);
    pendingCfg_ = cfg;
    pendingCfg_.Sanitize();
    return cfgVersion_.fetch_add(1, std::memory_order_release) + 1;
}

void Poller::Run(std::stop_token st) {
    timeBeginPeriod(1);

    PollerStatus local;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_ALL_ACCESS);
    local.poll.highResTimer = timer != nullptr;
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Games", &taskIndex);
    local.poll.mmcss = mmcss != nullptr;
    if (mmcss)
        AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_HIGH);
    else
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    Log::Get().Info(std::string("Boucle temps reel demarree : timer ") +
                    (local.poll.highResTimer ? "haute resolution" : "standard") + ", MMCSS " +
                    (local.poll.mmcss ? "actif (Games)" : "indisponible"));
    if (!local.poll.highResTimer)
        Log::Get().Warn("Timer haute resolution indisponible (Windows < 10 1803 ?) : boucle moins reguliere.");

    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const double invF = 1.0 / static_cast<double>(f.QuadPart);
    auto nowS = [invF] {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        return static_cast<double>(c.QuadPart) * invF;
    };

    bool haveDevice = false;
    uint32_t lastPacket = 0;
    bool firstPacket = true;
    double lastScan = -10.0;
    double lastPublish = nowS();
    double lastLoop = lastPublish;
    int loops = 0;
    double maxGap = 0.0;
    double readTimeAcc = 0.0;
    int reads = 0;
    uint64_t dropped = 0;
    IOutputSink* lastSink = nullptr;
    EngineConfig cfg;  // copie locale : le traitement ne touche jamais a une donnee partagee
    uint64_t cfgSeen = 0;
    RawState lastRaw{};
    // Filtre RC : etat propre au thread (aucun partage), dt mesure entre deux traitements.
    EngineState est;
    double lastProcT = nowS();
    bool settling = false;
    RawState lastOut{};
    // Traite un etat et l'envoie a la sortie. onlyIfChanged : n'envoie que si les sticks ou
    // gachettes ont change (pas de convergence du filtre sans effet visible).
    auto processAndSubmit = [&](const RawState& in, IOutputSink* sk, double now, bool onlyIfChanged) {
        settling = false;
        const RawState o = ProcessFiltered(in, cfg, est, now - lastProcT, &settling);
        lastProcT = now;
        const bool same = o.lx == lastOut.lx && o.ly == lastOut.ly && o.rx == lastOut.rx && o.ry == lastOut.ry &&
                          o.lt == lastOut.lt && o.rt == lastOut.rt && o.buttons == lastOut.buttons;
        lastOut = o;
        outSticks_.store(PackSticks(o), std::memory_order_relaxed);
        if (!sk || (onlyIfChanged && same)) return false;
        if (sk->Submit(o)) {
            ++local.output.submitted;
            return true;
        }
        ++local.output.failures;
        return false;
    };
    auto resetFilter = [&](double now) {
        est.Reset();
        settling = false;
        lastProcT = now;
        filterResets_.fetch_add(1, std::memory_order_relaxed);
    };

    LARGE_INTEGER due{};
    constexpr double kPeriodS = 0.001;
    double nextDeadline = nowS();

    while (!st.stop_requested()) {
        const double t = nowS();
        maxGap = std::max(maxGap, t - lastLoop);
        lastLoop = t;
        ++loops;

        IOutputSink* sink = sink_.load(std::memory_order_acquire);
        if (sink != lastSink) {
            lastSink = sink;
            latency_.Reset();
            local.output.attached = sink != nullptr;
            if (sink) {
                // Etat initial : neutre si aucune manette, sinon renvoi de l'etat courant.
                firstPacket = true;
                if (!haveDevice) sink->Submit(RawState{});
                Log::Get().Info(std::string("Sortie branchee : ") + sink->Name());
            } else {
                Log::Get().Info("Sortie debranchee");
            }
        }
        source_->SetExcludedSlot(excluded_.load(std::memory_order_relaxed));

        // Nouveaux reglages : copie si le verrou est libre, sinon au cycle suivant (jamais d'attente).
        const uint64_t cv = cfgVersion_.load(std::memory_order_acquire);
        if (cv != cfgSeen && cfgM_.try_lock()) {
            cfg = pendingCfg_;
            cfgSeen = cfgVersion_.load(std::memory_order_relaxed);
            cfgM_.unlock();
            local.output.engineEnabled = cfg.enabled;
            local.output.engineVersion = cfgSeen;
            // Renvoyer tout de suite l'etat courant avec les nouveaux reglages (stick immobile inclus).
            // Le filtre garde son etat (pas de saut) sauf changement de mode ou d'etape, gere par le moteur.
            if (haveDevice) processAndSubmit(lastRaw, sink, t, false);
        }

        if (!haveDevice) {
            if (t - lastScan >= 1.0) {
                lastScan = t;
                if (source_->Open()) {
                    haveDevice = true;
                    firstPacket = true;
                    rate_.Reset();
                    resetFilter(t);
                    local.connected = true;
                    local.device = source_->Info();
                    physSlot_.store(local.device.slot, std::memory_order_relaxed);
                    ++local.connectGeneration;
                    Log::Get().Info("Manette connectee : " + DescribeDevice(local.device) + " ; filtre RC reinitialise.");
                    if (local.device.vidPidKnown && local.device.vid == kVidMicrosoft &&
                        local.device.pid == kPidXboxGipGeneric)
                        Log::Get().Info("Identifiant XInput generique 045E:02FF (pilote Xbox de Windows) : modele "
                                        "deduit de la liste PnP.");
                    else if (!local.device.desc || !local.device.desc->isElite2)
                        Log::Get().Warn("La manette active n'est pas une Elite Series 2 : mode generique.");
                }
            }
        } else {
            RawState s;
            const double r0 = nowS();
            const bool ok = source_->Read(s);
            readTimeAcc += nowS() - r0;
            ++reads;
            if (!ok) {
                haveDevice = false;
                lastRaw = RawState{};
                resetFilter(t);
                lastOut = RawState{};
                outSticks_.store(0, std::memory_order_relaxed);
                local.connected = false;
                physSlot_.store(-1, std::memory_order_relaxed);
                Log::Get().Warn("Manette deconnectee (" + DescribeDevice(local.device) + ") ; filtre RC reinitialise.");
                // Securite : jamais de stick "colle" dans le jeu apres une deconnexion.
                if (sink) sink->Submit(RawState{});
            } else if (firstPacket || s.packet != lastPacket) {
                firstPacket = false;
                lastPacket = s.packet;
                lastRaw = s;
                // Moteur desactive => ProcessFiltered() renvoie l'etat brut tel quel.
                if (processAndSubmit(s, sink, t, false)) latency_.Add((nowS() - r0) * 1e6);
                if (!ring_.Push(s)) ++dropped;
                rate_.OnPacket(static_cast<double>(s.qpc) * invF);
            } else if (settling) {
                // Stick immobile mais filtre RC pas encore arrive : on continue a converger a 1 kHz,
                // sinon la sortie resterait figee en retrait de la position reelle.
                processAndSubmit(lastRaw, sink, t, true);
            }
        }

        const double since = t - lastPublish;
        if (since >= 0.25) {
            local.rate = haveDevice ? rate_.Compute(t) : ReportStats{};
            local.poll.loopHz = loops / since;
            local.poll.maxGapMs = maxGap * 1000.0;
            local.poll.avgReadUs = reads ? (readTimeAcc / reads) * 1e6 : 0.0;
            local.poll.dropped = dropped;
            local.output.latencyUs = latency_.Compute();
            Publish(local);
            lastPublish = t;
            loops = 0;
            maxGap = 0.0;
            readTimeAcc = 0.0;
            reads = 0;
        }

        epoch_.fetch_add(1, std::memory_order_release);

        // Echeances absolues (1 ms) : un reveil en retard raccourcit l'attente suivante,
        // la frequence moyenne reste ~1000 Hz au lieu de 1 ms + latence de reveil.
        nextDeadline += kPeriodS;
        const double after = nowS();
        if (after > nextDeadline + 0.005) nextDeadline = after;  // gros retard : on resynchronise
        const double remaining = nextDeadline - after;
        if (remaining > 0.0) {
            due.QuadPart = -static_cast<LONGLONG>(remaining * 1e7);  // relatif, unites de 100 ns
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, 10);
            else
                Sleep(1);
        }
    }

    // Laisser la manette virtuelle au neutre si elle survit a ce thread.
    if (IOutputSink* sink = sink_.load(std::memory_order_acquire)) sink->Submit(RawState{});
    epoch_.fetch_add(2, std::memory_order_release);

    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (timer) CloseHandle(timer);
    timeEndPeriod(1);
    Log::Get().Info("Boucle temps reel arretee.");
}

}  // namespace et
