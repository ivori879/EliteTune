#include "core/diagnostics.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace et::diag {

namespace {
constexpr float kPi = 3.14159265358979f;
float Dist(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
bool Finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
}  // namespace

float SuggestInner(float maxDeviation) {
    // Marge de 25 % au-dessus du pire ecart observe, plus 0,5 point ; bornee a [1 %, 30 %].
    return std::clamp(maxDeviation * 1.25f + 0.005f, 0.01f, 0.30f);
}

// --- Repos ----------------------------------------------------------------------

void RestAnalyzer::Add(Vec2 v) {
    if (!Finite(v)) return;
    ++n_;
    sx_ += v.x;
    sy_ += v.y;
    sxx_ += static_cast<double>(v.x) * v.x;
    syy_ += static_cast<double>(v.y) * v.y;
    if (pts_.size() < 50000) pts_.push_back(v);
}

RestStats RestAnalyzer::Compute() const {
    RestStats s;
    s.n = n_;
    if (n_ == 0) return s;
    const double mx = sx_ / n_, my = sy_ / n_;
    s.mean = {static_cast<float>(mx), static_cast<float>(my)};
    const double var = std::max(0.0, sxx_ / n_ - mx * mx) + std::max(0.0, syy_ / n_ - my * my);
    s.sigma = static_cast<float>(std::sqrt(var));
    for (const Vec2& p : pts_) {
        s.maxDev = std::max(s.maxDev, Dist(p, s.mean));
        s.maxAbs = std::max(s.maxAbs, Magnitude(p));
    }
    s.suggestedInnerCentered = SuggestInner(s.maxDev);
    s.suggestedInnerRaw = SuggestInner(s.maxAbs);
    return s;
}

// --- Retour au centre --------------------------------------------------------------

void ReturnAnalyzer::Add(double t, Vec2 v) {
    if (!Finite(v)) return;
    const float m = Magnitude(v);
    switch (phase_) {
        case Phase::Idle:
            if (m > 0.85f) {
                phase_ = Phase::Armed;
                armAngle_ = AngleDeg(v);
            }
            break;
        case Phase::Armed:
            if (m > 0.85f) armAngle_ = AngleDeg(v);  // derniere direction avant le lacher
            if (m < 0.25f) {
                phase_ = Phase::Settling;
                releaseT_ = stableSince_ = t;
                anchor_ = v;
            }
            break;
        case Phase::Settling:
            if (m > 0.5f) {  // repris en main avant stabilisation : on abandonne ce lacher
                phase_ = m > 0.85f ? Phase::Armed : Phase::Idle;
                break;
            }
            if (Dist(v, anchor_) > 0.004f) {
                anchor_ = v;
                stableSince_ = t;
            }
            if (t - stableSince_ >= 0.15 || t - releaseT_ >= 1.0) {
                points_.push_back({v, armAngle_});
                phase_ = Phase::Idle;
            }
            break;
    }
}

ReturnStats ReturnAnalyzer::Compute() const {
    ReturnStats s;
    s.n = static_cast<int>(points_.size());
    if (s.n == 0) return s;
    for (const auto& p : points_) {
        s.mean.x += p.rest.x / s.n;
        s.mean.y += p.rest.y / s.n;
        s.maxAbs = std::max(s.maxAbs, Magnitude(p.rest));
    }
    for (const auto& p : points_) s.spread = std::max(s.spread, Dist(p.rest, s.mean));
    s.suggestedInnerCentered = SuggestInner(s.spread);
    s.suggestedInnerRaw = SuggestInner(s.maxAbs);
    return s;
}

// --- Circularite -----------------------------------------------------------------

float CircularityAnalyzer::BinAngleRad(int bin) { return (bin + 0.5f) * 2.f * kPi / kBins; }

void CircularityAnalyzer::Add(Vec2 v) {
    if (!Finite(v)) return;
    const float m = Magnitude(v);
    if (m < 0.5f) return;
    float a = std::atan2(v.y, v.x);
    if (a < 0.f) a += 2.f * kPi;
    const int bin = std::min(kBins - 1, static_cast<int>(a / (2.f * kPi) * kBins));
    radius_[bin] = std::max(radius_[bin], m);
}

CircularityStats CircularityAnalyzer::Compute() const {
    CircularityStats s;
    float sumErr = 0.f, sumR = 0.f;
    s.minRadius = 0.f;
    for (float r : radius_) {
        if (r <= 0.f) continue;
        if (s.filled == 0 || r < s.minRadius) s.minRadius = r;
        s.maxRadius = std::max(s.maxRadius, r);
        sumErr += std::fabs(r - 1.f);
        sumR += r;
        ++s.filled;
    }
    s.coverage = static_cast<float>(s.filled) / kBins;
    if (s.filled) {
        s.meanError = sumErr / s.filled;
        s.meanRadius = sumR / s.filled;
    }
    return s;
}

// --- Resolution -------------------------------------------------------------------

void ResolutionAnalyzer::Reset() {
    seenX_.reset();
    seenY_.reset();
}

void ResolutionAnalyzer::Add(int16_t x, int16_t y) {
    seenX_.set(static_cast<size_t>(static_cast<int>(x) + 32768));
    seenY_.set(static_cast<size_t>(static_cast<int>(y) + 32768));
}

AxisResolution ResolutionAnalyzer::Axis(const std::bitset<65536>& seen) {
    AxisResolution r;
    r.distinct = static_cast<int>(seen.count());
    // Pas effectif = PGCD des ecarts entre valeurs observees voisines. Les butees
    // (-32768, +32767) sont exclues : une valeur bornee n'est pas un multiple du pas.
    int prev = -1, g = 0, used = 0;
    for (int i = 1; i < 65535; ++i) {
        if (!seen.test(static_cast<size_t>(i))) continue;
        if (prev >= 0) g = std::gcd(g, i - prev);
        prev = i;
        ++used;
    }
    if (used >= 32 && g > 0) {  // trop peu de valeurs : pas d'estimation
        r.step = g;
        r.bits = static_cast<float>(std::log2(65536.0 / g));
    }
    return r;
}

}  // namespace et::diag
