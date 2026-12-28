//! Moteur de traitement des sticks. Sans allocation, sans Windows.
//!
//! `process_stick` / `process` : purs, sans etat (la meme entree donne toujours la meme sortie).
//! `process_filtered` : ajoute le filtre RC, dont l'etat vit dans [`EngineState`] (un seul
//! proprietaire : le thread temps reel, ou une copie locale pour l'apercu).
//!
//! Ordre du pipeline d'un stick :
//! ```text
//! brut -> Pure Raw ? (sortie = brut, bit pour bit, rien d'autre)
//!      -> Raw + Courbe + RC ? brut -> [RC si raw_stage avant] -> courbe exposant -> [RC si apres]
//!         (ni centre, ni deadzone, ni gate, ni courbe a points)
//!      -> centre -> deadzone interieure / exterieure (remise a l'echelle)
//!      -> [filtre RC si « avant courbe »]
//!      -> courbe -> exposant -> anti-deadzone -> gate (Round Diagonal : disque -> carre)
//!      -> [filtre RC si « apres courbe », defaut] -> bornes [-1,1] -> int16
//! ```
//! Aucune macro, aucun anti-recul, aucune aide a la visee : seulement une transformation
//! geometrique de la position instantanee de chaque stick (et un lissage RC facultatif).

use crate::types::{normalize_stick, RawState, Vec2};

#[inline]
fn clamp(v: f32, lo: f32, hi: f32) -> f32 {
    if v < lo {
        lo
    } else if v > hi {
        hi
    } else {
        v
    }
}

#[inline]
fn finite(v: f32) -> f32 {
    finite_or(v, 0.0)
}

#[inline]
fn finite_or(v: f32, fallback: f32) -> f32 {
    if v.is_finite() {
        v
    } else {
        fallback
    }
}

const PI_F64: f64 = std::f64::consts::PI;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Gate {
    #[default]
    Radial = 0,
    Square = 1,
    RoundDiagonal = 2,
}

impl Gate {
    pub fn name(self) -> &'static str {
        match self {
            Gate::Radial => "Radial",
            Gate::Square => "Square Gate",
            Gate::RoundDiagonal => "Round Diagonal",
        }
    }
}

// --- Courbe ------------------------------------------------------------------

/// Courbe de reponse C : [0,1] -> [0,1], interpolation cubique monotone (Fritsch-Carlson)
/// entre des points de controle. Monotone par construction : pas d'oscillation entre les points.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Curve {
    pub count: usize,
    pub pts: [Vec2; Curve::MAX_POINTS],
    /// Calculees par `prepare()`.
    pub tangents: [f32; Curve::MAX_POINTS],
}

impl Default for Curve {
    fn default() -> Self {
        let mut pts = [Vec2::default(); Curve::MAX_POINTS];
        pts[1] = Vec2::new(1.0, 1.0);
        let mut tangents = [0.0; Curve::MAX_POINTS];
        tangents[0] = 1.0;
        tangents[1] = 1.0;
        Curve { count: 2, pts, tangents }
    }
}

impl Curve {
    pub const MAX_POINTS: usize = 12;

    pub fn linear() -> Curve {
        let mut c = Curve::default();
        c.prepare();
        c
    }

    /// Preset a 3 points : (0,0), (0.5, mid), (1,1). mid < 0.5 = plus fin au centre.
    pub fn three_point(mid: f32) -> Curve {
        let mut c = Curve::default();
        c.count = 3;
        c.pts[0] = Vec2::new(0.0, 0.0);
        c.pts[1] = Vec2::new(0.5, mid);
        c.pts[2] = Vec2::new(1.0, 1.0);
        c.prepare();
        c
    }

    /// Trie, borne et nettoie les points (C(0) = 0, x strictement croissants, y croissants),
    /// puis calcule les tangentes. A appeler apres toute modification des points.
    pub fn prepare(&mut self) {
        let n = self.count.min(Curve::MAX_POINTS);
        for p in self.pts.iter_mut().take(n) {
            *p = Vec2::new(clamp(finite(p.x), 0.0, 1.0), clamp(finite(p.y), 0.0, 1.0));
        }
        // Tri stable par x (std::sort n'est pas stable, mais les doublons sont ensuite elimines).
        self.pts[..n].sort_by(|a, b| a.x.partial_cmp(&b.x).unwrap_or(std::cmp::Ordering::Equal));

        // C(0) = 0 : le premier point est force a l'origine (pas de sortie au repos).
        let mut clean = [Vec2::default(); Curve::MAX_POINTS];
        let mut m = 1usize;
        for i in 0..n {
            if self.pts[i].x - clean[m - 1].x < 1e-3 {
                continue; // doublon ou origine
            }
            if m == Curve::MAX_POINTS {
                break;
            }
            clean[m] = Vec2::new(self.pts[i].x, self.pts[i].y.max(clean[m - 1].y)); // croissante
            m += 1;
        }
        if m < 2 {
            clean[m] = Vec2::new(1.0, 1.0);
            m += 1;
        }
        self.pts = clean;
        self.count = m;

        // Tangentes Fritsch-Carlson : interpolation cubique d'Hermite monotone.
        let pts = &self.pts;
        let mut d = [0.0f32; Curve::MAX_POINTS];
        for k in 0..m - 1 {
            d[k] = (pts[k + 1].y - pts[k].y) / (pts[k + 1].x - pts[k].x);
        }
        let t = &mut self.tangents;
        t.fill(0.0);
        t[0] = d[0];
        t[m - 1] = d[m - 2];
        for k in 1..m - 1 {
            t[k] = if d[k - 1] * d[k] <= 0.0 { 0.0 } else { 0.5 * (d[k - 1] + d[k]) };
        }
        for k in 0..m - 1 {
            if d[k] == 0.0 {
                t[k] = 0.0;
                t[k + 1] = 0.0;
                continue;
            }
            let a = t[k] / d[k];
            let b = t[k + 1] / d[k];
            let s = a * a + b * b;
            if s > 9.0 {
                let tt = 3.0 / s.sqrt();
                t[k] = tt * a * d[k];
                t[k + 1] = tt * b * d[k];
            }
        }
    }

    pub fn eval(&self, x: f32) -> f32 {
        let x = clamp(finite(x), 0.0, 1.0);
        let n = self.count;
        let p = &self.pts;
        if x <= p[0].x {
            return p[0].y;
        }
        if x >= p[n - 1].x {
            return p[n - 1].y; // au-dela du dernier point : palier
        }
        let mut k = 0;
        while k + 2 < n && x > p[k + 1].x {
            k += 1;
        }
        let h = p[k + 1].x - p[k].x;
        let t = (x - p[k].x) / h;
        let t2 = t * t;
        let t3 = t2 * t;
        let y = (2.0 * t3 - 3.0 * t2 + 1.0) * p[k].y
            + (t3 - 2.0 * t2 + t) * h * self.tangents[k]
            + (-2.0 * t3 + 3.0 * t2) * p[k + 1].y
            + (t3 - t2) * h * self.tangents[k + 1];
        clamp(y, p[k].y, p[k + 1].y)
    }

    pub fn is_identity(&self) -> bool {
        if self.pts[self.count - 1].x < 1.0 - 1e-4 {
            return false;
        }
        self.pts[..self.count].iter().all(|p| (p.x - p.y).abs() <= 1e-4)
    }
}

// --- Filtre RC ----------------------------------------------------------------

/// Filtre passe-bas RC du premier ordre : y += a * (x - y), a = 1 - exp(-dt / tau),
/// tau = 1 / (2 pi fc). Lisse le micro-jitter ; ajoute un retard (voir [`RcInfo`]).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum RcStage {
    PreCurve = 0,
    #[default]
    PostCurve = 1,
}

impl RcStage {
    pub fn name(self) -> &'static str {
        match self {
            RcStage::PreCurve => "avant courbe",
            RcStage::PostCurve => "après courbe",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RcFilterParams {
    pub enabled: bool,
    pub cutoff_hz: f32,
    pub stage: RcStage,
}

impl Default for RcFilterParams {
    fn default() -> Self {
        Self { enabled: false, cutoff_hz: RcFilterParams::DEFAULT_HZ, stage: RcStage::PostCurve }
    }
}

impl RcFilterParams {
    pub const MIN_HZ: f32 = 10.0;
    pub const MAX_HZ: f32 = 250.0;
    pub const DEFAULT_HZ: f32 = 60.0;

    pub fn sanitize(&mut self) {
        self.cutoff_hz = clamp(finite_or(self.cutoff_hz, Self::DEFAULT_HZ), Self::MIN_HZ, Self::MAX_HZ);
    }
}

/// Grandeurs theoriques du filtre, pour l'affichage.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RcInfo {
    /// Constante de temps : retard d'un mouvement lent (63 % d'un echelon).
    pub tau_ms: f64,
    /// 3 tau : 95 % d'un echelon.
    pub settle95_ms: f64,
    /// Retard a la frequence de coupure (dephasage -45 deg) = 1 / (8 fc).
    pub delay_at_fc_ms: f64,
}

fn cutoff_f64(cutoff_hz: f32) -> f64 {
    clamp(finite_or(cutoff_hz, RcFilterParams::DEFAULT_HZ), RcFilterParams::MIN_HZ, RcFilterParams::MAX_HZ) as f64
}

pub fn compute_rc_info(cutoff_hz: f32) -> RcInfo {
    let fc = cutoff_f64(cutoff_hz);
    let tau = 1.0 / (2.0 * PI_F64 * fc);
    RcInfo { tau_ms: tau * 1000.0, settle95_ms: 3.0 * tau * 1000.0, delay_at_fc_ms: 1000.0 / (8.0 * fc) }
}

// --- Courbe exposant -------------------------------------------------------------

/// Courbe exposant, sur une amplitude x dans [0, 1] : y = x^p.
///  - c == 0 : p = 1 (lineaire, y = x exactement) ;
///  - c < 0  : concave, p = 1 / (1 + 2|c|) dans [1/3, 1[ : amplifie le centre ;
///  - c > 0  : convexe, p = 1 + 2c dans ]1, 3] : adoucit le centre.
///
/// Toujours y(0) = 0, y(1) = 1, croissante.
pub const EXPO_MIN: f32 = -1.0;
pub const EXPO_MAX: f32 = 1.0;

pub fn expo_power(c: f32) -> f64 {
    let c = clamp(finite(c), EXPO_MIN, EXPO_MAX);
    if c < 0.0 {
        1.0 / (1.0 + 2.0 * (c.abs() as f64))
    } else {
        1.0 + 2.0 * c as f64
    }
}

pub fn apply_expo(x: f32, c: f32) -> f32 {
    let x = clamp(finite(x), 0.0, 1.0);
    if c == 0.0 || !c.is_finite() {
        return x; // lineaire : identite exacte
    }
    if x <= 0.0 || x >= 1.0 {
        return x;
    }
    clamp((x as f64).powf(expo_power(c)) as f32, 0.0, 1.0)
}

// --- Parametres --------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct StickParams {
    /// Sortie = entree brute, aucun autre reglage applique.
    pub pure_raw: bool,
    /// Avec `pure_raw` : mode « Raw + Courbe + RC » : brut -> courbe exposant -> [filtre RC] -> sortie.
    /// (Nom JSON historique : pure_raw_rc.)
    pub raw_rc: bool,
    pub rc: RcFilterParams,
    /// Courbe exposant c dans [-1, 1], 0 = lineaire.
    pub expo: f32,
    /// Place du filtre RC en mode Raw + Courbe + RC (separee de `rc.stage` du mode Traitement).
    pub raw_stage: RcStage,
    pub gate: Gate,
    /// Deadzone interieure, fraction du rayon [0, 0.9].
    pub inner: f32,
    /// Deadzone exterieure (zone de saturation au bord) [0, 0.5].
    pub outer: f32,
    /// Sortie minimale hors deadzone [0, 0.9].
    pub anti_deadzone: f32,
    /// Correction de centre (calibration), soustraite en premier.
    pub center: Vec2,
    pub curve: Curve,
}

impl Default for StickParams {
    fn default() -> Self {
        Self {
            pure_raw: false,
            raw_rc: false,
            rc: RcFilterParams::default(),
            expo: 0.0,
            raw_stage: RcStage::PreCurve,
            gate: Gate::Radial,
            inner: 0.0,
            outer: 0.0,
            anti_deadzone: 0.0,
            center: Vec2::default(),
            curve: Curve::linear(),
        }
    }
}

impl StickParams {
    /// Raw + Courbe + RC reellement en service (courbe exposant non nulle ou filtre coche).
    pub fn raw_mode_active(&self) -> bool {
        self.pure_raw && self.raw_rc && (self.rc.enabled || self.expo != 0.0)
    }

    /// Bypass complet : sortie = entree, bit pour bit.
    pub fn bypassed(&self) -> bool {
        self.pure_raw && !self.raw_mode_active()
    }

    /// Ramene tous les champs dans des plages valides (appele avant chaque utilisation).
    pub fn sanitize(&mut self) {
        self.inner = clamp(finite(self.inner), 0.0, 0.9);
        self.outer = clamp(finite(self.outer), 0.0, 0.5);
        if self.inner + self.outer > 0.95 {
            self.outer = (0.95 - self.inner).max(0.0); // garder une plage utile >= 5 %
        }
        self.anti_deadzone = clamp(finite(self.anti_deadzone), 0.0, 0.9);
        self.center = Vec2::new(clamp(finite(self.center.x), -0.5, 0.5), clamp(finite(self.center.y), -0.5, 0.5));
        self.curve.prepare();
        self.rc.sanitize();
        self.expo = clamp(finite(self.expo), EXPO_MIN, EXPO_MAX);
    }

    /// Ne modifie rien (identite) ?
    pub fn is_neutral(&self) -> bool {
        if self.bypassed() {
            return true;
        }
        if self.pure_raw {
            return false; // Raw + Courbe + RC : la courbe ou le filtre modifient la sortie
        }
        !self.rc.enabled
            && self.expo == 0.0
            && self.gate == Gate::Square
            && self.inner == 0.0
            && self.outer == 0.0
            && self.anti_deadzone == 0.0
            && self.center.x == 0.0
            && self.center.y == 0.0
            && self.curve.is_identity()
    }
}

/// Gachette : course 0..255 -> 0..255. Memes notions que pour les sticks, sur un seul axe.
/// Les crans materiels (trigger locks) de l'Elite agissent avant, dans la manette.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TriggerParams {
    pub inner: f32,
    pub outer: f32,
    pub anti_deadzone: f32,
    pub curve: Curve,
}

impl Default for TriggerParams {
    fn default() -> Self {
        Self { inner: 0.0, outer: 0.0, anti_deadzone: 0.0, curve: Curve::linear() }
    }
}

impl TriggerParams {
    pub fn sanitize(&mut self) {
        self.inner = clamp(finite(self.inner), 0.0, 0.9);
        self.outer = clamp(finite(self.outer), 0.0, 0.5);
        if self.inner + self.outer > 0.95 {
            self.outer = (0.95 - self.inner).max(0.0);
        }
        self.anti_deadzone = clamp(finite(self.anti_deadzone), 0.0, 0.9);
        self.curve.prepare();
    }

    pub fn is_neutral(&self) -> bool {
        self.inner == 0.0 && self.outer == 0.0 && self.anti_deadzone == 0.0 && self.curve.is_identity()
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct EngineConfig {
    /// false : sortie = brut, bit pour bit.
    pub enabled: bool,
    pub left: StickParams,
    pub right: StickParams,
    pub lt: TriggerParams,
    pub rt: TriggerParams,
}

impl EngineConfig {
    pub fn sanitize(&mut self) {
        self.left.sanitize();
        self.right.sanitize();
        self.lt.sanitize();
        self.rt.sanitize();
    }
}

// --- Traitement --------------------------------------------------------------

/// Disque unite -> carre unite (mapping elliptique de Fong), utilise par Round Diagonal.
pub fn disc_to_square(v: Vec2) -> Vec2 {
    // En double : pres des coins, sqrt(2 - 2*sqrt(2)*u) part d'une difference quasi nulle
    // (pente infinie au coin) et l'erreur d'arrondi float y serait amplifiee.
    let mut ux = v.x as f64;
    let mut uy = v.y as f64;
    let r2 = ux * ux + uy * uy;
    if r2 > 1.0 {
        let r = r2.sqrt();
        ux /= r;
        uy /= r;
    }
    const K: f64 = 2.828_427_124_746_190_3; // 2*sqrt(2)
    let dx = ux * ux - uy * uy;
    let x = 0.5 * (2.0 + dx + K * ux).max(0.0).sqrt() - 0.5 * (2.0 + dx - K * ux).max(0.0).sqrt();
    let y = 0.5 * (2.0 - dx + K * uy).max(0.0).sqrt() - 0.5 * (2.0 - dx - K * uy).max(0.0).sqrt();
    Vec2::new(clamp(x as f32, -1.0, 1.0), clamp(y as f32, -1.0, 1.0))
}

#[inline]
fn copysign(m: f32, a: f32) -> f32 {
    m.copysign(a)
}

/// Mode Raw + Courbe + RC, sans filtre : courbe exposant sur la norme du brut, angle conserve.
/// Au-dela du cercle unite (coins du carre brut), sortie = brut.
pub fn raw_shaped(input: Vec2, p: &StickParams) -> Vec2 {
    let v = Vec2::new(clamp(finite(input.x), -1.0, 1.0), clamp(finite(input.y), -1.0, 1.0));
    if p.expo == 0.0 {
        return v;
    }
    let r = (v.x * v.x + v.y * v.y).sqrt();
    if r < 1e-7 || r >= 1.0 {
        return v;
    }
    let k = apply_expo(r, p.expo) / r;
    Vec2::new(clamp(v.x * k, -1.0, 1.0), clamp(v.y * k, -1.0, 1.0))
}

/// Stick seul, en coordonnees normalisees [-1,1]^2. Sortie toujours finie et bornee.
pub fn process_stick(input: Vec2, p: &StickParams) -> Vec2 {
    if p.pure_raw {
        // Sans etat : filtre RC non applique.
        return if p.bypassed() { input } else { raw_shaped(input, p) };
    }
    let v = Vec2::new(
        clamp(finite(input.x) - p.center.x, -1.0, 1.0),
        clamp(finite(input.y) - p.center.y, -1.0, 1.0),
    );
    let span = 1.0 - p.outer - p.inner; // >= 0.05 apres sanitize()

    // Norme (ou valeur d'axe) au-dela de la deadzone -> amplitude de sortie dans [0,1].
    let shape = |r: f32| {
        let mut m = apply_expo(p.curve.eval(clamp((r - p.inner) / span, 0.0, 1.0)), p.expo);
        if p.anti_deadzone > 0.0 {
            m = p.anti_deadzone + (1.0 - p.anti_deadzone) * m;
        }
        m
    };

    if p.gate == Gate::Square {
        let axis = |a: f32| {
            let aa = a.abs();
            if aa <= p.inner || aa == 0.0 {
                0.0
            } else {
                copysign(shape(aa), a)
            }
        };
        return Vec2::new(axis(v.x), axis(v.y));
    }

    let r = (v.x * v.x + v.y * v.y).sqrt();
    if r <= p.inner || r < 1e-7 {
        return Vec2::default();
    }
    let k = shape(r) / r;
    let u = Vec2::new(v.x * k, v.y * k); // angle conserve, norme <= 1
    if p.gate == Gate::RoundDiagonal {
        disc_to_square(u)
    } else {
        u
    }
}

/// Centre + deadzone, resultat dans le disque (ou le carre pour Square) unite.
/// Une composante exactement nulle = dans la deadzone.
pub fn stick_deadzoned(input: Vec2, p: &StickParams) -> Vec2 {
    let v = Vec2::new(
        clamp(finite(input.x) - p.center.x, -1.0, 1.0),
        clamp(finite(input.y) - p.center.y, -1.0, 1.0),
    );
    let span = 1.0 - p.outer - p.inner;
    if p.gate == Gate::Square {
        let axis = |a: f32| {
            let aa = a.abs();
            if aa <= p.inner || aa == 0.0 {
                0.0
            } else {
                copysign(clamp((aa - p.inner) / span, 0.0, 1.0), a)
            }
        };
        return Vec2::new(axis(v.x), axis(v.y));
    }
    let r = (v.x * v.x + v.y * v.y).sqrt();
    if r <= p.inner || r < 1e-7 {
        return Vec2::default();
    }
    let k = clamp((r - p.inner) / span, 0.0, 1.0) / r;
    Vec2::new(v.x * k, v.y * k)
}

/// Courbe + exposant + anti-deadzone + gate.
/// Pour tout v : `stick_shaped(stick_deadzoned(v))` == `process_stick(v)` a ~1e-6 pres.
pub fn stick_shaped(u: Vec2, p: &StickParams) -> Vec2 {
    let shape = |m: f32| {
        let mut m = apply_expo(p.curve.eval(clamp(m, 0.0, 1.0)), p.expo);
        if p.anti_deadzone > 0.0 {
            m = p.anti_deadzone + (1.0 - p.anti_deadzone) * m;
        }
        m
    };
    let u = Vec2::new(clamp(finite(u.x), -1.0, 1.0), clamp(finite(u.y), -1.0, 1.0));
    if p.gate == Gate::Square {
        let axis = |a: f32| if a == 0.0 { 0.0 } else { copysign(shape(a.abs()), a) };
        return Vec2::new(axis(u.x), axis(u.y));
    }
    let r = (u.x * u.x + u.y * u.y).sqrt();
    if r < 1e-7 {
        return Vec2::default();
    }
    let rr = r.min(1.0);
    let k = shape(rr) / r;
    let o = Vec2::new(u.x * k, u.y * k);
    if p.gate == Gate::RoundDiagonal {
        disc_to_square(o)
    } else {
        o
    }
}

/// Etat du filtre RC d'un stick : derniere sortie filtree, dans l'espace de l'etape choisie.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct RcState {
    pub y: Vec2,
    /// false : la prochaine entree est recopiee telle quelle (pas de rampe).
    pub primed: bool,
    pub stage: RcStage,
    /// Etat amorce en mode Raw + Courbe + RC (espace du brut).
    pub raw_space: bool,
}

impl RcState {
    pub fn reset(&mut self) {
        self.primed = false;
        self.y = Vec2::default();
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct EngineState {
    pub left: RcState,
    pub right: RcState,
}

impl EngineState {
    pub fn reset(&mut self) {
        self.left.reset();
        self.right.reset();
    }
}

/// dt borne a 50 ms (gel, pause, debogueur).
pub const RC_MAX_DT: f64 = 0.05;
/// Ecart sous lequel le filtre rejoint la cible.
pub const RC_SETTLE_EPS: f32 = 1e-5;
/// « Avant courbe » : retour franc en deadzone.
pub const RC_SNAP_EPS: f32 = 1e-3;

/// Un pas du filtre : dt en secondes (mesure par la boucle). dt <= 0 : pas d'avance.
/// Renvoie (sortie, settled) : settled vaut true si y a rejoint la cible.
pub fn rc_step(s: &mut RcState, target: Vec2, cutoff_hz: f32, dt: f64) -> (Vec2, bool) {
    if !s.primed {
        s.y = target; // amorcage : pas de rampe depuis 0 (ce serait un faux mouvement)
        s.primed = true;
        return (s.y, true);
    }
    let mut dt = if dt > 0.0 { dt } else { 0.0 }; // NaN ou negatif : pas d'avance
    if dt > RC_MAX_DT {
        dt = RC_MAX_DT;
    }
    let tau = 1.0 / (2.0 * PI_F64 * cutoff_f64(cutoff_hz));
    let a = (1.0 - (-dt / tau).exp()) as f32;
    s.y.x += a * (target.x - s.y.x);
    s.y.y += a * (target.y - s.y.y);
    if !s.y.x.is_finite() || !s.y.y.is_finite() {
        s.y = target;
    }
    let done = (target.x - s.y.x).abs() <= RC_SETTLE_EPS && (target.y - s.y.y).abs() <= RC_SETTLE_EPS;
    if done {
        s.y = target; // pas de reste infinitesimal (ni de drift) au repos
    }
    (s.y, done)
}

/// Stick avec Pure Raw et filtre RC. Renvoie (sortie, settling) : settling vaut true si le filtre
/// n'a pas fini de converger (la boucle doit continuer a appeler, meme sans nouveau paquet).
pub fn process_stick_filtered(input: Vec2, p: &StickParams, s: &mut RcState, dt: f64) -> (Vec2, bool) {
    if p.bypassed() {
        s.reset(); // en sortant de Pure Raw, le filtre repart de la position du moment
        return (input, false);
    }
    if p.pure_raw {
        // Raw + Courbe + RC : filtre RC facultatif, avant (defaut) ou apres la courbe exposant.
        if !p.rc.enabled {
            s.reset();
            return (raw_shaped(input, p), false);
        }
        // Etat dans un autre espace (mode Traitement, ou autre place du filtre) : reprise a la position.
        if s.primed && (!s.raw_space || s.stage != p.raw_stage) {
            s.reset();
        }
        s.raw_space = true;
        s.stage = p.raw_stage;
        let (y, done) = if p.raw_stage == RcStage::PreCurve {
            let v = Vec2::new(clamp(finite(input.x), -1.0, 1.0), clamp(finite(input.y), -1.0, 1.0));
            let (f, d) = rc_step(s, v, p.rc.cutoff_hz, dt);
            (raw_shaped(f, p), d)
        } else {
            rc_step(s, raw_shaped(input, p), p.rc.cutoff_hz, dt)
        };
        return (y, !done); // au repos : exactement la sortie sans filtre (brut + courbe exposant)
    }
    if !p.rc.enabled {
        s.reset();
        return (process_stick(input, p), false);
    }
    // L'etat est dans l'espace d'une autre etape (ou du brut) : on repart de la position du moment.
    if s.primed && (s.stage != p.rc.stage || s.raw_space) {
        s.reset();
    }
    s.stage = p.rc.stage;
    s.raw_space = false;
    let (out, done) = if p.rc.stage == RcStage::PreCurve {
        let u = stick_deadzoned(input, p);
        let (mut y, _) = rc_step(s, u, p.rc.cutoff_hz, dt);
        // Retour en deadzone : la composante filtree tend vers 0 sans jamais l'atteindre, et
        // l'anti-deadzone la ferait sortir a son minimum. Sous 0,1 % on la remet a 0 exactement.
        if u.x == 0.0 && y.x.abs() < RC_SNAP_EPS {
            y.x = 0.0;
            s.y.x = 0.0;
        }
        if u.y == 0.0 && y.y.abs() < RC_SNAP_EPS {
            y.y = 0.0;
            s.y.y = 0.0;
        }
        let done = (u.x - y.x).abs() <= RC_SETTLE_EPS && (u.y - y.y).abs() <= RC_SETTLE_EPS;
        (stick_shaped(y, p), done)
    } else {
        rc_step(s, process_stick(input, p), p.rc.cutoff_hz, dt)
    };
    (Vec2::new(clamp(out.x, -1.0, 1.0), clamp(out.y, -1.0, 1.0)), !done)
}

/// [-1,1] -> int16, inverse exact de `normalize_axis` pour toute valeur int16.
pub fn denormalize_axis(v: f32) -> i16 {
    let v = clamp(finite(v), -1.0, 1.0);
    // f32::round arrondit a l'oppose de zero pour .5, comme std::lround.
    let q = if v >= 0.0 { (v * 32767.0).round() } else { (v * 32768.0).round() } as i64;
    q.clamp(-32768, 32767) as i16
}

/// Meme calcul que `process_trigger` en [0,1] (affichage, courbe).
pub fn process_trigger_norm(x: f32, p: &TriggerParams) -> f32 {
    let x = clamp(finite(x), 0.0, 1.0);
    if x <= p.inner || x == 0.0 {
        return 0.0;
    }
    let mut m = p.curve.eval(clamp((x - p.inner) / (1.0 - p.inner - p.outer), 0.0, 1.0));
    if p.anti_deadzone > 0.0 {
        m = p.anti_deadzone + (1.0 - p.anti_deadzone) * m;
    }
    clamp(m, 0.0, 1.0)
}

/// Gachette seule. Reglages neutres => valeur inchangee (exact pour les 256 valeurs).
pub fn process_trigger(v: u8, p: &TriggerParams) -> u8 {
    let q = (process_trigger_norm(v as f32 / 255.0, p) * 255.0).round() as i64;
    q.clamp(0, 255) as u8
}

/// Etat complet, sans etat de filtre : le filtre RC n'est pas applique (voir `process_filtered`).
/// Boutons, compteur et horodatage passent tels quels. `cfg` doit avoir ete `sanitize()`.
pub fn process(input: &RawState, cfg: &EngineConfig) -> RawState {
    if !cfg.enabled {
        return *input;
    }
    let mut out = *input;
    out.lt = process_trigger(input.lt, &cfg.lt);
    out.rt = process_trigger(input.rt, &cfg.rt);
    if !cfg.left.bypassed() {
        let l = process_stick(normalize_stick(input.lx, input.ly), &cfg.left);
        out.lx = denormalize_axis(l.x);
        out.ly = denormalize_axis(l.y);
    }
    if !cfg.right.bypassed() {
        let r = process_stick(normalize_stick(input.rx, input.ry), &cfg.right);
        out.rx = denormalize_axis(r.x);
        out.ry = denormalize_axis(r.y);
    }
    out
}

/// Etat complet, avec Pure Raw et filtre RC. `cfg.enabled == false` : brut bit pour bit, etat remis
/// a zero. Sticks en Pure Raw : int16 recopies tels quels. Renvoie (sortie, settling).
pub fn process_filtered(input: &RawState, cfg: &EngineConfig, st: &mut EngineState, dt: f64) -> (RawState, bool) {
    if !cfg.enabled {
        st.reset();
        return (*input, false);
    }
    let mut out = *input;
    let mut settling = false;
    out.lt = process_trigger(input.lt, &cfg.lt);
    out.rt = process_trigger(input.rt, &cfg.rt);
    if cfg.left.bypassed() {
        st.left.reset(); // lx / ly recopies tels quels
    } else {
        let (l, s) = process_stick_filtered(normalize_stick(input.lx, input.ly), &cfg.left, &mut st.left, dt);
        settling |= s;
        out.lx = denormalize_axis(l.x);
        out.ly = denormalize_axis(l.y);
    }
    if cfg.right.bypassed() {
        st.right.reset();
    } else {
        let (r, s) = process_stick_filtered(normalize_stick(input.rx, input.ry), &cfg.right, &mut st.right, dt);
        settling |= s;
        out.rx = denormalize_axis(r.x);
        out.ry = denormalize_axis(r.y);
    }
    (out, settling)
}
