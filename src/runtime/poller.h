#pragma once
// Thread temps reel : interroge la source a ~1 kHz, horodate chaque
// changement d'etat, le pousse vers l'UI (file sans verrou) et, si une
// sortie est branchee, l'injecte dans la manette virtuelle DANS LE MEME
// cycle (pas de file intermediaire => latence ajoutee minimale).
// Le moteur (core/engine.h) s'applique entre lecture et Submit() ; l'UI recoit le brut.

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "core/engine.h"
#include "core/report_rate.h"
#include "core/sample_window.h"
#include "core/spsc_ring.h"
#include "core/types.h"
#include "device/input_source.h"
#include "output/output_sink.h"

namespace et {

struct PollStats {
    double loopHz = 0;        // frequence reelle de la boucle d'interrogation
    double maxGapMs = 0;      // pire ecart entre deux iterations (fenetre 250 ms)
    double avgReadUs = 0;     // cout moyen d'un appel de lecture
    bool mmcss = false;       // thread enregistre en MMCSS "Games"
    bool highResTimer = false;
    uint64_t dropped = 0;     // echantillons perdus (UI trop lente)
};

struct OutputStats {
    bool attached = false;
    uint64_t submitted = 0;
    uint64_t failures = 0;
    SampleStats latencyUs;    // lecture -> traitement -> injection terminee, par etat transmis
    bool engineEnabled = false;   // reglages reellement appliques par le thread temps reel
    uint64_t engineVersion = 0;
};

struct PollerStatus {
    bool connected = false;
    DeviceInfo device;
    ReportStats rate;
    PollStats poll;
    OutputStats output;
    uint64_t connectGeneration = 0;  // incremente a chaque (re)connexion
};

class Poller {
public:
    explicit Poller(std::unique_ptr<IInputSource> source);
    ~Poller();
    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;

    void Start();
    void Stop();

    bool PopSample(RawState& out) { return ring_.Pop(out); }
    PollerStatus Status() const;

    // Branche / debranche la sortie. Au retour, le thread temps reel n'utilise
    // plus l'ancienne sortie : elle peut etre detruite sans risque.
    void SetSink(IOutputSink* sink);
    void SetExcludedSlot(int slot) { excluded_.store(slot, std::memory_order_relaxed); }
    int PhysicalSlot() const { return physSlot_.load(std::memory_order_relaxed); }

    // Nouveaux reglages du moteur (copies, Sanitize() applique ici). Pris en compte au cycle
    // suivant sans jamais bloquer le thread temps reel (try_lock). Renvoie la version publiee.
    uint64_t SetEngineConfig(const EngineConfig& cfg);

    // Derniere sortie traitee des sticks (filtre RC compris), calculee par le thread temps reel
    // meme sans sortie virtuelle. Lecture sans verrou (un mot atomique de 64 bits).
    struct StickOut {
        int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    };
    StickOut ProcessedSticks() const;
    // Incremente a chaque remise a zero du filtre (connexion, deconnexion).
    uint64_t FilterResets() const { return filterResets_.load(std::memory_order_relaxed); }

private:
    void Run(std::stop_token st);
    void Publish(const PollerStatus& s);

    std::unique_ptr<IInputSource> source_;
    SpscRing<RawState, 8192> ring_;
    ReportRateMeter rate_;
    SampleWindow<2048> latency_;
    std::atomic<IOutputSink*> sink_{nullptr};
    std::atomic<uint64_t> epoch_{0};
    std::atomic<int> excluded_{-1};
    std::atomic<int> physSlot_{-1};
    std::atomic<bool> running_{false};
    std::mutex cfgM_;
    EngineConfig pendingCfg_;
    std::atomic<uint64_t> cfgVersion_{0};
    std::atomic<uint64_t> outSticks_{0};
    std::atomic<uint64_t> filterResets_{0};
    mutable std::mutex m_;
    PollerStatus status_;
    std::jthread thread_;  // dernier membre : detruit (et joint) en premier
};

}  // namespace et
