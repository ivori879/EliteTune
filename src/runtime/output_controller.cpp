#include "runtime/output_controller.h"

#include <windows.h>
#include <xinput.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <sstream>

#include "device/device_descriptor.h"
#include "device/pnp_scan.h"
#include "output/cloak_session.h"
#include "output/hidhide_cli.h"
#include "output/process_util.h"
#include "output/vigem_x360_sink.h"
#include "runtime/log.h"

namespace et {

namespace {
constexpr uint16_t kVirtualX360Pid = 0x028E;

std::filesystem::path GuardPath() { return ExeDir() / L"EliteTuneGuard.exe"; }

void StopVibration(int slot) {
    if (slot < 0) return;
    XINPUT_VIBRATION v{0, 0};
    XInputSetState(static_cast<DWORD>(slot), &v);
}

// Trouve le slot XInput de notre manette virtuelle en lui faisant emettre deux signatures
// successives (valeurs de stick exactes, petites : sous les deadzones habituelles des jeux,
// aucun bouton ni gachette) et en cherchant le slot qui les reproduit toutes les deux.
// Renvoie -1 si aucun slot (ou plusieurs) ne correspond.
int IdentifyVirtualSlot(IOutputSink& sink) {
    struct Sig {
        int16_t lx, ly, rx, ry;
    };
    constexpr Sig sigs[2] = {{1237, -2351, 3463, -1361}, {-1117, 2229, -3331, 1447}};
    int found = -1;
    for (const Sig& sg : sigs) {
        RawState s{};
        s.lx = sg.lx;
        s.ly = sg.ly;
        s.rx = sg.rx;
        s.ry = sg.ry;
        int match = -1;
        for (int attempt = 0; attempt < 60 && match < 0; ++attempt) {  // jusqu'a ~600 ms
            sink.Submit(s);
            Sleep(10);
            int count = 0, slot = -1;
            for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
                XINPUT_STATE st{};
                if (XInputGetState(i, &st) != ERROR_SUCCESS) continue;
                const XINPUT_GAMEPAD& g = st.Gamepad;
                if (g.sThumbLX == sg.lx && g.sThumbLY == sg.ly && g.sThumbRX == sg.rx && g.sThumbRY == sg.ry) {
                    ++count;
                    slot = static_cast<int>(i);
                }
            }
            if (count == 1) match = slot;
        }
        if (match < 0 || (found >= 0 && match != found)) {
            found = -1;
            break;
        }
        found = match;
    }
    sink.Submit(RawState{});  // retour au neutre
    return found;
}

void LaunchWatchGuard() {
    const auto guard = GuardPath();
    std::error_code ec;
    if (!std::filesystem::exists(guard, ec)) {
        Log::Get().Warn("EliteTuneGuard.exe introuvable : pas de restauration automatique en cas de plantage.");
        return;
    }
    std::wstring cmd = L"\"" + guard.wstring() + L"\" --watch " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        Log::Get().Info("Garde-fou demarre (restauration HidHide automatique si EliteTune s'arrete).");
    } else {
        Log::Get().Warn("Impossible de demarrer le garde-fou.");
    }
}
}  // namespace

const char* OutputStateName(OutputState s) {
    switch (s) {
        case OutputState::Starting: return "démarrage…";
        case OutputState::Active: return "active";
        case OutputState::Stopping: return "arrêt…";
        case OutputState::Error: return "erreur";
        default: return "inactive";
    }
}

OutputController::OutputController(Poller& poller)
    : poller_(poller), thread_([this](std::stop_token st) { Run(st); }) {}

OutputController::~OutputController() {
    thread_.request_stop();
    if (thread_.joinable()) thread_.join();
    DoDisable();  // synchrone : HidHide restaure, manette virtuelle retiree
}

void OutputController::RequestEnable(bool cloak) {
    {
        std::lock_guard lk(m_);
        queue_.push_back({Cmd::Enable, cloak});
    }
    cv_.notify_all();
}

void OutputController::RequestDisable() {
    {
        std::lock_guard lk(m_);
        queue_.push_back({Cmd::Disable, false});
    }
    cv_.notify_all();
}

void OutputController::RequestRestoreHidHide() {
    {
        std::lock_guard lk(m_);
        queue_.push_back({Cmd::Restore, false});
    }
    cv_.notify_all();
}

OutputStatus OutputController::Status() const {
    std::lock_guard lk(m_);
    return status_;
}

bool OutputController::IsActiveOrStarting() const {
    std::lock_guard lk(m_);
    return status_.state == OutputState::Active || status_.state == OutputState::Starting;
}

void OutputController::Update(const std::function<void(OutputStatus&)>& fn) {
    std::lock_guard lk(m_);
    fn(status_);
}

void OutputController::Message(const std::string& m, bool error) {
    Update([&](OutputStatus& s) {
        s.message = m;
        s.messageIsError = error;
    });
    if (error)
        Log::Get().Error(m);
    else
        Log::Get().Info(m);
}

void OutputController::Run(std::stop_token st) {
    DoDetect();
    LaunchWatchGuard();
    DoRestoreResidual("Etat HidHide residuel (arret anormal precedent) restaure");

    using namespace std::chrono_literals;
    std::unique_lock lk(m_);
    while (!st.stop_requested()) {
        cv_.wait_for(lk, st, 3s, [this] { return !queue_.empty(); });
        if (st.stop_requested()) break;
        if (!queue_.empty()) {
            const auto [cmd, arg] = queue_.front();
            queue_.pop_front();
            lk.unlock();
            switch (cmd) {
                case Cmd::Enable: DoEnable(arg); break;
                case Cmd::Disable: DoDisable(); break;
                case Cmd::Restore: DoRestoreResidual("Restauration HidHide demandee"); break;
            }
            lk.lock();
        } else if (status_.state == OutputState::Active) {
            lk.unlock();
            DoProbe();
            lk.lock();
        }
    }
}

void OutputController::DoDetect() {
    const bool vigem = IsServiceInstalled(L"ViGEmBus");
    const auto hh = HidHideCli::Locate();
    const bool elevated = IsProcessElevated();
    Update([&](OutputStatus& s) {
        s.vigemInstalled = vigem;
        s.hidhideInstalled = hh.has_value();
        s.hidhidePath = hh ? ToUtf8(hh->wstring()) : std::string();
        s.elevated = elevated;
    });
    Log::Get().Info(std::string("Pilotes : ViGEmBus ") + (vigem ? "present" : "absent") + ", HidHide " +
                    (hh ? "present" : "absent") + (elevated ? ", processus administrateur" : ""));
}

void OutputController::DoEnable(bool cloak) {
    if (sink_) return;
    DoDetect();
    Update([&](OutputStatus& s) {
        s.state = OutputState::Starting;
        s.cloakRequested = cloak;
        s.needsElevation = false;
        s.message.clear();
    });

    std::string err;
    Poller* poller = &poller_;
    auto rumble = [poller](uint8_t large, uint8_t small) {
        const int slot = poller->PhysicalSlot();
        if (slot < 0) return;
        XINPUT_VIBRATION v{static_cast<WORD>(large * 257), static_cast<WORD>(small * 257)};
        XInputSetState(static_cast<DWORD>(slot), &v);
    };
    sink_ = ViGEmX360Sink::Create(rumble, err);
    if (!sink_) {
        Update([](OutputStatus& s) { s.state = OutputState::Error; });
        Message(err + (err.find("installé") != std::string::npos
                           ? ". Installez ViGEmBus (pilote signé) puis réessayez."
                           : ""),
                true);
        return;
    }
    // L'index renvoye par ViGEm s'est revele faux (0 au lieu de 1 avec une autre manette deja
    // presente) : on identifie le slot par observation. Une erreur ici ferait relire notre
    // propre sortie (boucle de retour) a la place de la manette physique.
    const int reported = sink_->UserIndex();
    const int vslot = IdentifyVirtualSlot(*sink_);
    if (vslot < 0) {
        sink_.reset();
        Update([](OutputStatus& s) { s.state = OutputState::Error; });
        Message("Slot XInput de la manette virtuelle introuvable : sortie annulée pour éviter de relire notre "
                "propre sortie. Réessayez.",
                true);
        Log::Get().Error("Identification du slot virtuel impossible (index ViGEm annonce : " + std::to_string(reported) +
                         ") : sortie annulee.");
        return;
    }
    if (vslot != reported)
        Log::Get().Warn("Index ViGEm annonce " + std::to_string(reported) + ", slot reel observe " +
                        std::to_string(vslot) + " : on utilise le slot observe.");
    poller_.SetExcludedSlot(vslot);
    poller_.SetSink(sink_.get());
    Update([&](OutputStatus& s) { s.virtualSlot = vslot; });
    Log::Get().Info("Manette virtuelle Xbox 360 creee, slot XInput " + std::to_string(vslot) + " (verifie)");

    if (cloak) {
        const auto exe = HidHideCli::Locate();
        if (!exe) {
            Message("Sortie active, mais HidHide est absent : les jeux voient deux manettes.", false);
        } else {
            HidHideCli cli(*exe);
            std::string log;
            const auto devs = cloak::EliteDevicePaths(cli, log);
            if (devs.empty()) {
                Message("Sortie active. Aucune Elite Series 2 à masquer. " + log, false);
            } else {
                const auto r = cloak::Apply(cli, ToUtf8(ExePath().wstring()), devs);
                if (r.ok) {
                    cloakApplied_ = true;
                    Update([&](OutputStatus& s) {
                        s.cloakActive = true;
                        s.hiddenByUs = r.state.addedDevices;
                    });
                    Message("Sortie active, Elite masquée aux jeux. Si elle reste visible, débranchez-la puis "
                            "rebranchez-la une fois.",
                            false);
                } else {
                    const bool admin = r.error.find("administrateur") != std::string::npos;
                    Update([&](OutputStatus& s) { s.needsElevation = admin; });
                    Message("Sortie active, mais masquage impossible : " + r.error, true);
                }
            }
        }
    } else {
        Message("Sortie active sans masquage : les jeux voient deux manettes.", false);
    }
    Update([](OutputStatus& s) { s.state = OutputState::Active; });
    DoProbe();
}

void OutputController::DoDisable() {
    if (!sink_ && !cloakApplied_) {
        Update([](OutputStatus& s) {
            if (s.state != OutputState::Error) s.state = OutputState::Off;
        });
        return;
    }
    Update([](OutputStatus& s) { s.state = OutputState::Stopping; });

    if (cloakApplied_) {
        cloakApplied_ = false;
        const auto st = cloak::Load();
        const auto exe = HidHideCli::Locate();
        std::string log;
        if (st && exe && cloak::Restore(HidHideCli(*exe), *st, log)) {
            cloak::Clear();
            Log::Get().Info("HidHide restaure dans son etat d'origine.");
        } else {
            Log::Get().Error("Restauration HidHide incomplete : " + log + " (le garde-fou reessaiera a la fermeture)");
        }
    }
    poller_.SetSink(nullptr);
    StopVibration(poller_.PhysicalSlot());
    sink_.reset();  // supprime la manette virtuelle
    poller_.SetExcludedSlot(-1);
    Update([](OutputStatus& s) {
        s.state = OutputState::Off;
        s.cloakActive = false;
        s.virtualSlot = -1;
        s.hiddenByUs.clear();
        s.probeValid = false;
    });
    Message("Sortie désactivée : les jeux reçoivent la manette native.", false);
}

void OutputController::DoRestoreResidual(const char* reason) {
    if (cloakApplied_) return;  // session en cours : DoDisable s'en charge
    const auto st = cloak::Load();
    if (!st) return;
    const auto exe = HidHideCli::Locate();
    if (!exe) {
        Log::Get().Warn("Etat HidHide residuel trouve mais HidHideCLI introuvable.");
        return;
    }
    std::string log;
    if (cloak::Restore(HidHideCli(*exe), *st, log)) {
        cloak::Clear();
        Log::Get().Warn(reason);
    } else {
        Log::Get().Error(std::string("Restauration HidHide incomplete : ") + log);
    }
}

void OutputController::DoProbe() {
    const auto guard = GuardPath();
    std::error_code ec;
    if (!std::filesystem::exists(guard, ec)) return;
    const ProcResult r = RunCapture(guard, L"--probe", 3000);
    if (!r.started || r.out.find("end") == std::string::npos) {
        Update([](OutputStatus& s) { s.probeValid = false; });
        return;
    }
    std::vector<SlotProbe> slots;
    std::istringstream in(r.out);
    std::string line;
    while (std::getline(in, line)) {
        SlotProbe p;
        unsigned vid = 0, pid = 0;
        if (sscanf_s(line.c_str(), "slot=%d vid=%x pid=%x", &p.slot, &vid, &pid) == 3) {
            p.vidPidKnown = true;
            p.vid = static_cast<uint16_t>(vid);
            p.pid = static_cast<uint16_t>(pid);
            slots.push_back(p);
        } else if (sscanf_s(line.c_str(), "slot=%d", &p.slot) == 1) {
            slots.push_back(p);
        }
    }
    // Identifiant generique (045E:02FF) : le modele est lu dans les noeuds PnP (scan hors temps reel).
    std::vector<PnpDevice> pnp;
    for (const auto& p : slots)
        if (p.vidPidKnown && p.vid == kVidMicrosoft && p.pid == kPidXboxGipGeneric) {
            pnp = ScanXboxPnpDevices();
            break;
        }
    Update([&](OutputStatus& s) {
        s.probeValid = true;
        s.probe = slots;
        s.eliteVisibleToGames = false;
        s.virtualVisibleToGames = false;
        s.otherVisibleToGames = 0;
        for (const auto& p : slots) {
            const DeviceDescriptor* d = p.vidPidKnown ? ResolveModel(p.vid, p.pid, pnp) : nullptr;
            if (p.slot == s.virtualSlot)
                s.virtualVisibleToGames = true;  // par slot verifie : une vraie manette 360 a le meme PID
            else if (d && d->isElite2)
                s.eliteVisibleToGames = true;
            else
                ++s.otherVisibleToGames;
        }
    });
}

}  // namespace et
