#include "core/engine.h"

#include <algorithm>
#include <cmath>

namespace et {

namespace {

float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float Finite(float v, float fallback = 0.f) { return std::isfinite(v) ? v : fallback; }

}  // namespace

const char* RcStageName(RcStage s) { return s == RcStage::PreCurve ? "avant courbe" : "après courbe"; }

void RcFilterParams::Sanitize() {
    cutoffHz = Clamp(Finite(cutoffHz, kDefaultHz), kMinHz, kMaxHz);
    if (stage != RcStage::PreCurve && stage != RcStage::PostCurve) stage = RcStage::PostCurve;
}

RcInfo ComputeRcInfo(float cutoffHz) {
    const double fc = Clamp(Finite(cutoffHz, RcFilterParams::kDefaultHz), RcFilterParams::kMinHz, RcFilterParams::kMaxHz);
    const double tau = 1.0 / (2.0 * 3.14159265358979323846 * fc);
    return {tau * 1000.0, 3.0 * tau * 1000.0, 1000.0 / (8.0 * fc)};
}

double ExpoPower(float c) {
    c = Clamp(Finite(c), kExpoMin, kExpoMax);
    if (c < 0.f) return 1.0 / (1.0 + 2.0 * std::fabs(c));
    return 1.0 + 2.0 * c;
}

float ApplyExpo(float x, float c) {
    x = Clamp(Finite(x), 0.f, 1.f);
    if (!(c != 0.f) || !std::isfinite(c)) return x;  // lineaire : identite exacte
    if (x <= 0.f || x >= 1.f) return x;
    return Clamp(static_cast<float>(std::pow(static_cast<double>(x), ExpoPower(c))), 0.f, 1.f);
}

Vec2 RawShaped(Vec2 in, const StickParams& p) {
    const Vec2 v{Clamp(Finite(in.x), -1.f, 1.f), Clamp(Finite(in.y), -1.f, 1.f)};
    if (p.expo == 0.f) return v;
    const float r = std::sqrt(v.x * v.x + v.y * v.y);
    if (r < 1e-7f || r >= 1.f) return v;
    const float k = ApplyExpo(r, p.expo) / r;
    return {Clamp(v.x * k, -1.f, 1.f), Clamp(v.y * k, -1.f, 1.f)};
}

const char* GateName(Gate g) {
    switch (g) {
        case Gate::Radial: return "Radial";
        case Gate::Square: return "Square Gate";
        case Gate::RoundDiagonal: return "Round Diagonal";
    }
    return "?";
}

// --- Courbe ------------------------------------------------------------------

Curve Curve::Linear() {
    Curve c;
    c.Prepare();
    return c;
}

Curve Curve::ThreePoint(float mid) {
    Curve c;
    c.count = 3;
    c.pts[0] = {0.f, 0.f};
    c.pts[1] = {0.5f, mid};
    c.pts[2] = {1.f, 1.f};
    c.Prepare();
    return c;
}

void Curve::Prepare() {
    int n = std::clamp(count, 0, kMaxPoints);
    for (int i = 0; i < n; ++i) pts[i] = {Clamp(Finite(pts[i].x), 0.f, 1.f), Clamp(Finite(pts[i].y), 0.f, 1.f)};
    std::sort(pts.begin(), pts.begin() + n, [](const Vec2& a, const Vec2& b) { return a.x < b.x; });

    // C(0) = 0 : le premier point est force a l'origine (pas de sortie au repos).
    std::array<Vec2, kMaxPoints> clean{};
    int m = 0;
    clean[m++] = {0.f, 0.f};
    for (int i = 0; i < n; ++i) {
        if (pts[i].x - clean[m - 1].x < 1e-3f) continue;  // doublon ou origine
        if (m == kMaxPoints) break;
        clean[m] = {pts[i].x, std::max(pts[i].y, clean[m - 1].y)};  // croissante
        ++m;
    }
    if (m < 2) clean[m++] = {1.f, 1.f};
    pts = clean;
    count = m;

    // Tangentes Fritsch-Carlson : interpolation cubique d'Hermite monotone.
    std::array<float, kMaxPoints> d{};
    for (int k = 0; k + 1 < m; ++k) d[k] = (pts[k + 1].y - pts[k].y) / (pts[k + 1].x - pts[k].x);
    tangents.fill(0.f);
    tangents[0] = d[0];
    tangents[m - 1] = d[m - 2];
    for (int k = 1; k + 1 < m; ++k) tangents[k] = (d[k - 1] * d[k] <= 0.f) ? 0.f : 0.5f * (d[k - 1] + d[k]);
    for (int k = 0; k + 1 < m; ++k) {
        if (d[k] == 0.f) {
            tangents[k] = tangents[k + 1] = 0.f;
            continue;
        }
        const float a = tangents[k] / d[k], b = tangents[k + 1] / d[k];
        const float s = a * a + b * b;
        if (s > 9.f) {
            const float t = 3.f / std::sqrt(s);
            tangents[k] = t * a * d[k];
            tangents[k + 1] = t * b * d[k];
        }
    }
}

float Curve::Eval(float x) const {
    x = Clamp(Finite(x), 0.f, 1.f);
    const int n = count;
    if (x <= pts[0].x) return pts[0].y;
    if (x >= pts[n - 1].x) return pts[n - 1].y;  // au-dela du dernier point : palier
    int k = 0;
    while (k + 2 < n && x > pts[k + 1].x) ++k;
    const float h = pts[k + 1].x - pts[k].x;
    const float t = (x - pts[k].x) / h, t2 = t * t, t3 = t2 * t;
    const float y = (2 * t3 - 3 * t2 + 1) * pts[k].y + (t3 - 2 * t2 + t) * h * tangents[k] +
                    (-2 * t3 + 3 * t2) * pts[k + 1].y + (t3 - t2) * h * tangents[k + 1];
    return Clamp(y, pts[k].y, pts[k + 1].y);
}

bool Curve::IsIdentity() const {
    if (pts[count - 1].x < 1.f - 1e-4f) return false;
    for (int i = 0; i < count; ++i)
        if (std::fabs(pts[i].x - pts[i].y) > 1e-4f) return false;
    return true;
}

// --- Parametres --------------------------------------------------------------

void StickParams::Sanitize() {
    if (gate != Gate::Radial && gate != Gate::Square && gate != Gate::RoundDiagonal) gate = Gate::Radial;
    inner = Clamp(Finite(inner), 0.f, 0.9f);
    outer = Clamp(Finite(outer), 0.f, 0.5f);
    if (inner + outer > 0.95f) outer = std::max(0.f, 0.95f - inner);  // garder une plage utile >= 5 %
    antiDeadzone = Clamp(Finite(antiDeadzone), 0.f, 0.9f);
    center = {Clamp(Finite(center.x), -0.5f, 0.5f), Clamp(Finite(center.y), -0.5f, 0.5f)};
    curve.Prepare();
    rc.Sanitize();
    expo = Clamp(Finite(expo), kExpoMin, kExpoMax);
    if (rawStage != RcStage::PreCurve && rawStage != RcStage::PostCurve) rawStage = RcStage::PreCurve;
}

bool StickParams::IsNeutral() const {
    if (Bypassed()) return true;
    if (pureRaw) return false;  // Pure Raw + RC : le filtre modifie la sortie
    return !rc.enabled && expo == 0.f && gate == Gate::Square && inner == 0.f && outer == 0.f && antiDeadzone == 0.f && center.x == 0.f &&
           center.y == 0.f && curve.IsIdentity();
}

void TriggerParams::Sanitize() {
    inner = Clamp(Finite(inner), 0.f, 0.9f);
    outer = Clamp(Finite(outer), 0.f, 0.5f);
    if (inner + outer > 0.95f) outer = std::max(0.f, 0.95f - inner);
    antiDeadzone = Clamp(Finite(antiDeadzone), 0.f, 0.9f);
    curve.Prepare();
}

bool TriggerParams::IsNeutral() const {
    return inner == 0.f && outer == 0.f && antiDeadzone == 0.f && curve.IsIdentity();
}

void EngineConfig::Sanitize() {
    left.Sanitize();
    right.Sanitize();
    lt.Sanitize();
    rt.Sanitize();
}

// --- Traitement --------------------------------------------------------------

Vec2 DiscToSquare(Vec2 in) {
    // En double : pres des coins, sqrt(2 - 2*sqrt(2)*u) part d'une difference quasi nulle
    // (pente infinie au coin) et l'erreur d'arrondi float y serait amplifiee.
    double ux = in.x, uy = in.y;
    const double r2 = ux * ux + uy * uy;
    if (r2 > 1.0) {
        const double r = std::sqrt(r2);
        ux /= r;
        uy /= r;
    }
    constexpr double k = 2.8284271247461903;  // 2*sqrt(2)
    const double dx = ux * ux - uy * uy;
    const double x = 0.5 * std::sqrt(std::max(0.0, 2.0 + dx + k * ux)) - 0.5 * std::sqrt(std::max(0.0, 2.0 + dx - k * ux));
    const double y = 0.5 * std::sqrt(std::max(0.0, 2.0 - dx + k * uy)) - 0.5 * std::sqrt(std::max(0.0, 2.0 - dx - k * uy));
    return {Clamp(static_cast<float>(x), -1.f, 1.f), Clamp(static_cast<float>(y), -1.f, 1.f)};
}

Vec2 ProcessStick(Vec2 in, const StickParams& p) {
    if (p.pureRaw) return p.Bypassed() ? in : RawShaped(in, p);  // sans etat : filtre RC non applique
    Vec2 v{Clamp(Finite(in.x) - p.center.x, -1.f, 1.f), Clamp(Finite(in.y) - p.center.y, -1.f, 1.f)};
    const float span = 1.f - p.outer - p.inner;  // >= 0.05 apres Sanitize()

    // Norme (ou valeur d'axe) au-dela de la deadzone -> amplitude de sortie dans [0,1].
    auto shape = [&](float r) {
        float m = ApplyExpo(p.curve.Eval(Clamp((r - p.inner) / span, 0.f, 1.f)), p.expo);
        if (p.antiDeadzone > 0.f) m = p.antiDeadzone + (1.f - p.antiDeadzone) * m;
        return m;
    };

    if (p.gate == Gate::Square) {
        auto axis = [&](float a) {
            const float aa = std::fabs(a);
            if (aa <= p.inner || aa == 0.f) return 0.f;
            return std::copysign(shape(aa), a);
        };
        return {axis(v.x), axis(v.y)};
    }

    const float r = std::sqrt(v.x * v.x + v.y * v.y);
    if (r <= p.inner || r < 1e-7f) return {0.f, 0.f};
    const float k = shape(r) / r;
    const Vec2 u{v.x * k, v.y * k};  // angle conserve, norme <= 1
    return p.gate == Gate::RoundDiagonal ? DiscToSquare(u) : u;
}

Vec2 StickDeadzoned(Vec2 in, const StickParams& p) {
    const Vec2 v{Clamp(Finite(in.x) - p.center.x, -1.f, 1.f), Clamp(Finite(in.y) - p.center.y, -1.f, 1.f)};
    const float span = 1.f - p.outer - p.inner;
    if (p.gate == Gate::Square) {
        auto axis = [&](float a) {
            const float aa = std::fabs(a);
            if (aa <= p.inner || aa == 0.f) return 0.f;
            return std::copysign(Clamp((aa - p.inner) / span, 0.f, 1.f), a);
        };
        return {axis(v.x), axis(v.y)};
    }
    const float r = std::sqrt(v.x * v.x + v.y * v.y);
    if (r <= p.inner || r < 1e-7f) return {0.f, 0.f};
    const float k = Clamp((r - p.inner) / span, 0.f, 1.f) / r;
    return {v.x * k, v.y * k};
}

Vec2 StickShaped(Vec2 u, const StickParams& p) {
    auto shape = [&](float m) {
        m = ApplyExpo(p.curve.Eval(Clamp(m, 0.f, 1.f)), p.expo);
        if (p.antiDeadzone > 0.f) m = p.antiDeadzone + (1.f - p.antiDeadzone) * m;
        return m;
    };
    u = {Clamp(Finite(u.x), -1.f, 1.f), Clamp(Finite(u.y), -1.f, 1.f)};
    if (p.gate == Gate::Square) {
        auto axis = [&](float a) { return a == 0.f ? 0.f : std::copysign(shape(std::fabs(a)), a); };
        return {axis(u.x), axis(u.y)};
    }
    const float r = std::sqrt(u.x * u.x + u.y * u.y);
    if (r < 1e-7f) return {0.f, 0.f};
    const float rr = std::min(r, 1.f);
    const float k = shape(rr) / r;
    const Vec2 o{u.x * k, u.y * k};
    return p.gate == Gate::RoundDiagonal ? DiscToSquare(o) : o;
}

Vec2 RcStep(RcState& s, Vec2 target, float cutoffHz, double dt, bool* settled) {
    if (!s.primed) {
        s.y = target;  // amorcage : pas de rampe depuis 0 (ce serait un faux mouvement)
        s.primed = true;
        if (settled) *settled = true;
        return s.y;
    }
    if (!(dt > 0.0)) dt = 0.0;  // NaN ou negatif : pas d'avance
    if (dt > kRcMaxDt) dt = kRcMaxDt;
    const double fc = Clamp(Finite(cutoffHz, RcFilterParams::kDefaultHz), RcFilterParams::kMinHz, RcFilterParams::kMaxHz);
    const double tau = 1.0 / (2.0 * 3.14159265358979323846 * fc);
    const float a = static_cast<float>(1.0 - std::exp(-dt / tau));
    s.y.x += a * (target.x - s.y.x);
    s.y.y += a * (target.y - s.y.y);
    if (!std::isfinite(s.y.x) || !std::isfinite(s.y.y)) s.y = target;
    const bool done = std::fabs(target.x - s.y.x) <= kRcSettleEps && std::fabs(target.y - s.y.y) <= kRcSettleEps;
    if (done) s.y = target;  // pas de reste infinitesimal (ni de drift) au repos
    if (settled) *settled = done;
    return s.y;
}

Vec2 ProcessStickFiltered(Vec2 in, const StickParams& p, RcState& s, double dt, bool* settling) {
    if (p.Bypassed()) {
        s.Reset();  // en sortant de Pure Raw, le filtre repart de la position du moment
        return in;
    }
    if (p.pureRaw) {  // Raw + Courbe + RC : filtre RC facultatif, avant (defaut) ou apres la courbe exposant
        if (!p.rc.enabled) {
            s.Reset();
            return RawShaped(in, p);
        }
        // Etat dans un autre espace (mode Traitement, ou autre place du filtre) : reprise a la position.
        if (s.primed && (!s.rawSpace || s.stage != p.rawStage)) s.Reset();
        s.rawSpace = true;
        s.stage = p.rawStage;
        bool done = true;
        Vec2 y;
        if (p.rawStage == RcStage::PreCurve) {
            const Vec2 v{Clamp(Finite(in.x), -1.f, 1.f), Clamp(Finite(in.y), -1.f, 1.f)};
            y = RawShaped(RcStep(s, v, p.rc.cutoffHz, dt, &done), p);
        } else {
            y = RcStep(s, RawShaped(in, p), p.rc.cutoffHz, dt, &done);
        }
        if (settling && !done) *settling = true;
        return y;  // au repos : exactement la sortie sans filtre (brut + courbe exposant)
    }
    if (!p.rc.enabled) {
        s.Reset();
        return ProcessStick(in, p);
    }
    // L'etat est dans l'espace d'une autre etape (ou du brut) : on repart de la position du moment.
    if (s.primed && (s.stage != p.rc.stage || s.rawSpace)) s.Reset();
    s.stage = p.rc.stage;
    s.rawSpace = false;
    bool done = true;
    Vec2 out;
    if (p.rc.stage == RcStage::PreCurve) {
        const Vec2 u = StickDeadzoned(in, p);
        Vec2 y = RcStep(s, u, p.rc.cutoffHz, dt, &done);
        // Retour en deadzone : la composante filtree tend vers 0 sans jamais l'atteindre, et
        // l'anti-deadzone la ferait sortir a son minimum. Sous 0,1 % on la remet a 0 exactement.
        if (u.x == 0.f && std::fabs(y.x) < kRcSnapEps) s.y.x = y.x = 0.f;
        if (u.y == 0.f && std::fabs(y.y) < kRcSnapEps) s.y.y = y.y = 0.f;
        done = std::fabs(u.x - y.x) <= kRcSettleEps && std::fabs(u.y - y.y) <= kRcSettleEps;
        out = StickShaped(y, p);
    } else {
        out = RcStep(s, ProcessStick(in, p), p.rc.cutoffHz, dt, &done);
    }
    if (settling && !done) *settling = true;
    return {Clamp(out.x, -1.f, 1.f), Clamp(out.y, -1.f, 1.f)};
}

RawState ProcessFiltered(const RawState& in, const EngineConfig& cfg, EngineState& st, double dt, bool* settling) {
    if (!cfg.enabled) {
        st.Reset();
        return in;
    }
    RawState out = in;
    out.lt = ProcessTrigger(in.lt, cfg.lt);
    out.rt = ProcessTrigger(in.rt, cfg.rt);
    if (cfg.left.Bypassed()) {
        st.left.Reset();  // lx / ly recopies tels quels
    } else {
        const Vec2 l = ProcessStickFiltered(NormalizeStick(in.lx, in.ly), cfg.left, st.left, dt, settling);
        out.lx = DenormalizeAxis(l.x);
        out.ly = DenormalizeAxis(l.y);
    }
    if (cfg.right.Bypassed()) {
        st.right.Reset();
    } else {
        const Vec2 r = ProcessStickFiltered(NormalizeStick(in.rx, in.ry), cfg.right, st.right, dt, settling);
        out.rx = DenormalizeAxis(r.x);
        out.ry = DenormalizeAxis(r.y);
    }
    return out;
}

int16_t DenormalizeAxis(float v) {
    v = Clamp(Finite(v), -1.f, 1.f);
    const long q = v >= 0.f ? std::lround(v * 32767.f) : std::lround(v * 32768.f);
    return static_cast<int16_t>(std::clamp(q, -32768L, 32767L));
}

float ProcessTriggerNorm(float x, const TriggerParams& p) {
    x = Clamp(Finite(x), 0.f, 1.f);
    if (x <= p.inner || x == 0.f) return 0.f;
    float m = p.curve.Eval(Clamp((x - p.inner) / (1.f - p.inner - p.outer), 0.f, 1.f));
    if (p.antiDeadzone > 0.f) m = p.antiDeadzone + (1.f - p.antiDeadzone) * m;
    return Clamp(m, 0.f, 1.f);
}

uint8_t ProcessTrigger(uint8_t v, const TriggerParams& p) {
    const long q = std::lround(ProcessTriggerNorm(v / 255.f, p) * 255.f);
    return static_cast<uint8_t>(std::clamp(q, 0L, 255L));
}

RawState Process(const RawState& in, const EngineConfig& cfg) {
    if (!cfg.enabled) return in;
    RawState out = in;
    out.lt = ProcessTrigger(in.lt, cfg.lt);
    out.rt = ProcessTrigger(in.rt, cfg.rt);
    // Sans etat : le filtre RC n'est pas applique ici (voir ProcessFiltered).
    if (!cfg.left.Bypassed()) {
        const Vec2 l = ProcessStick(NormalizeStick(in.lx, in.ly), cfg.left);
        out.lx = DenormalizeAxis(l.x);
        out.ly = DenormalizeAxis(l.y);
    }
    if (!cfg.right.Bypassed()) {
        const Vec2 r = ProcessStick(NormalizeStick(in.rx, in.ry), cfg.right);
        out.rx = DenormalizeAxis(r.x);
        out.ry = DenormalizeAxis(r.y);
    }
    return out;
}

}  // namespace et
