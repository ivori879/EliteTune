#pragma once
// Mesure du taux de rapport EFFECTIF de la manette.
//
// Principe : la source fournit un compteur de paquets qui n'avance que quand
// l'etat change (dwPacketNumber pour XInput). On horodate chaque changement et
// on etudie les intervalles. Quand un stick bouge en continu, l'intervalle
// median ~ periode de rapport de la manette.
//
// Limites (affichees dans l'UI) :
//  - stick immobile => peu de changements => mesure non fiable ;
//  - mesure du delai manette -> PC, pas de la latence de bout en bout ;
//  - la resolution est bornee par la frequence d'interrogation (~1 kHz).

#include <array>
#include <cstddef>

namespace et {

struct ReportStats {
    int updatesLastSecond = 0;   // changements d'etat recus sur la derniere seconde
    int intervalSamples = 0;     // intervalles utilises pour les statistiques
    double medianIntervalMs = 0;
    double minIntervalMs = 0;
    double p95IntervalMs = 0;
    double jitterMs = 0;         // ecart-type des intervalles
    double meanIntervalMs = 0;   // moyenne des intervalles retenus (au plus 3 x la mediane)
    double estimatedHz = 0;      // 1000 / moyenne (la mediane est biaisee par la lecture a 1 kHz)
    bool atPollLimit = false;    // taux proche de la frequence de lecture : valeur plancher, pas exacte
    bool reliable = false;       // assez d'echantillons (stick en mouvement)
};

class ReportRateMeter {
public:
    static constexpr size_t kCapacity = 2048;
    static constexpr double kWindowS = 2.0;     // fenetre d'analyse des intervalles
    static constexpr double kMaxGapS = 0.05;    // au-dela : stick immobile, ignore
    static constexpr int kMinSamples = 60;
    static constexpr double kPollPeriodMs = 1.0;  // periode de lecture du thread temps reel

    void OnPacket(double tSeconds);
    ReportStats Compute(double nowSeconds) const;
    void Reset() { count_ = 0; head_ = 0; }

private:
    std::array<double, kCapacity> ts_{};
    size_t head_ = 0;   // prochaine ecriture
    size_t count_ = 0;
};

}  // namespace et
