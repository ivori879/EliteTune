#pragma once
// Analyseurs de diagnostic (P5). Purs, sans Windows, testes : ils ne font que mesurer.
// Rien n'est applique automatiquement : l'interface propose, l'utilisateur decide.
//
//  - RestAnalyzer       : stick au repos (drift) ou tenu immobile (stabilite).
//  - ReturnAnalyzer     : ou le stick revient apres avoir ete lache depuis le bord.
//  - CircularityAnalyzer: rayon maximal atteint par direction, en faisant tourner le stick au bord.
//  - ResolutionAnalyzer : nombre de valeurs distinctes et pas effectif de chaque axe.

#include <array>
#include <bitset>
#include <cstdint>
#include <vector>

#include "core/types.h"

namespace et::diag {

// --- Repos / stabilite --------------------------------------------------------

struct RestStats {
    int n = 0;
    Vec2 mean{};          // decalage moyen (drift)
    float sigma = 0.f;    // ecart-type radial autour de la moyenne (bruit)
    float maxDev = 0.f;   // ecart maximal a la moyenne
    float maxAbs = 0.f;   // ecart maximal au zero
    // Deadzone interieure suggeree : avec correction du centre (sur maxDev),
    // et sans correction (sur maxAbs). Marge de 25 % + 0,5 point.
    float suggestedInnerCentered = 0.f;
    float suggestedInnerRaw = 0.f;
};

class RestAnalyzer {
public:
    void Reset() { *this = RestAnalyzer{}; }
    void Add(Vec2 v);
    RestStats Compute() const;
    int Count() const { return n_; }

private:
    int n_ = 0;
    double sx_ = 0, sy_ = 0, sxx_ = 0, syy_ = 0;
    std::vector<Vec2> pts_;  // conserves pour l'ecart maximal a la moyenne finale
};

float SuggestInner(float maxDeviation);

// --- Retour au centre -----------------------------------------------------------

struct ReturnPoint {
    Vec2 rest;            // position de repos atteinte
    float fromAngleDeg;   // direction d'ou le stick a ete lache
};

struct ReturnStats {
    int n = 0;
    Vec2 mean{};
    float maxAbs = 0.f;   // pire retour (distance au zero)
    float spread = 0.f;   // ecart maximal entre un retour et la moyenne
    float suggestedInnerCentered = 0.f;
    float suggestedInnerRaw = 0.f;
};

// Machine a etats alimentee a cadence fixe (t en secondes) :
// arme quand |v| > 0.85, lache quand |v| < 0.25, puis enregistre la position une fois
// stable (deplacement < 0,4 % sur 150 ms) ou au bout de 1 s.
class ReturnAnalyzer {
public:
    void Reset() { *this = ReturnAnalyzer{}; }
    void Add(double t, Vec2 v);
    ReturnStats Compute() const;
    const std::vector<ReturnPoint>& Points() const { return points_; }
    bool Armed() const { return phase_ != Phase::Idle; }

private:
    enum class Phase { Idle, Armed, Settling };
    Phase phase_ = Phase::Idle;
    float armAngle_ = 0.f;
    double releaseT_ = 0.0, stableSince_ = 0.0;
    Vec2 anchor_{};
    std::vector<ReturnPoint> points_;
};

// --- Circularite ----------------------------------------------------------------

struct CircularityStats {
    int filled = 0;          // directions couvertes sur kBins
    float coverage = 0.f;    // filled / kBins
    float meanError = 0.f;   // moyenne de |r - 1| sur les directions couvertes
    float meanRadius = 0.f;
    float minRadius = 0.f, maxRadius = 0.f;
};

class CircularityAnalyzer {
public:
    static constexpr int kBins = 72;  // 5 degres
    void Reset() { radius_.fill(0.f); }
    void Add(Vec2 v);  // ignore |v| < 0.5 (seul le bord compte)
    CircularityStats Compute() const;
    const std::array<float, kBins>& Radii() const { return radius_; }
    static float BinAngleRad(int bin);  // centre du secteur

private:
    std::array<float, kBins> radius_{};
};

// --- Resolution -----------------------------------------------------------------

struct AxisResolution {
    int distinct = 0;     // valeurs int16 differentes observees
    int step = 0;         // pas le plus frequent entre valeurs voisines observees
    float bits = 0.f;     // log2(65536 / step) : resolution effective estimee
};

class ResolutionAnalyzer {
public:
    void Reset();
    void Add(int16_t x, int16_t y);
    AxisResolution X() const { return Axis(seenX_); }
    AxisResolution Y() const { return Axis(seenY_); }

private:
    static AxisResolution Axis(const std::bitset<65536>& seen);
    std::bitset<65536> seenX_, seenY_;
};

}  // namespace et::diag
