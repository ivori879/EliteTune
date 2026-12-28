//! Analyseurs de diagnostic. Purs, sans Windows, testes : ils ne font que mesurer.
//! Rien n'est applique automatiquement : l'interface propose, l'utilisateur decide.
//!
//!  - `RestAnalyzer`        : stick au repos (drift) ou tenu immobile (stabilite).
//!  - `ReturnAnalyzer`      : ou le stick revient apres avoir ete lache depuis le bord.
//!  - `CircularityAnalyzer` : rayon maximal atteint par direction, en faisant tourner le stick au bord.
//!  - `ResolutionAnalyzer`  : nombre de valeurs distinctes et pas effectif de chaque axe.

use crate::types::{angle_deg, magnitude, Vec2};

const PI: f32 = std::f32::consts::PI;

fn dist(a: Vec2, b: Vec2) -> f32 {
    (a.x - b.x).hypot(a.y - b.y)
}

fn finite(v: Vec2) -> bool {
    v.x.is_finite() && v.y.is_finite()
}

/// Marge de 25 % au-dessus du pire ecart observe, plus 0,5 point ; bornee a [1 %, 30 %].
pub fn suggest_inner(max_deviation: f32) -> f32 {
    (max_deviation * 1.25 + 0.005).clamp(0.01, 0.30)
}

// --- Repos / stabilite --------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct RestStats {
    pub n: i32,
    /// Decalage moyen (drift).
    pub mean: Vec2,
    /// Ecart-type radial autour de la moyenne (bruit).
    pub sigma: f32,
    /// Ecart maximal a la moyenne.
    pub max_dev: f32,
    /// Ecart maximal au zero.
    pub max_abs: f32,
    /// Deadzone interieure suggeree avec correction du centre (sur max_dev).
    pub suggested_inner_centered: f32,
    /// Deadzone interieure suggeree sans correction (sur max_abs).
    pub suggested_inner_raw: f32,
}

#[derive(Default, Clone)]
pub struct RestAnalyzer {
    n: i32,
    sx: f64,
    sy: f64,
    sxx: f64,
    syy: f64,
    /// Conserves pour l'ecart maximal a la moyenne finale.
    pts: Vec<Vec2>,
}

impl RestAnalyzer {
    pub fn reset(&mut self) {
        *self = Self::default();
    }

    pub fn count(&self) -> i32 {
        self.n
    }

    pub fn add(&mut self, v: Vec2) {
        if !finite(v) {
            return;
        }
        self.n += 1;
        self.sx += v.x as f64;
        self.sy += v.y as f64;
        self.sxx += v.x as f64 * v.x as f64;
        self.syy += v.y as f64 * v.y as f64;
        if self.pts.len() < 50_000 {
            self.pts.push(v);
        }
    }

    pub fn compute(&self) -> RestStats {
        let mut s = RestStats { n: self.n, ..Default::default() };
        if self.n == 0 {
            return s;
        }
        let n = self.n as f64;
        let (mx, my) = (self.sx / n, self.sy / n);
        s.mean = Vec2::new(mx as f32, my as f32);
        let var = (self.sxx / n - mx * mx).max(0.0) + (self.syy / n - my * my).max(0.0);
        s.sigma = var.sqrt() as f32;
        for &p in &self.pts {
            s.max_dev = s.max_dev.max(dist(p, s.mean));
            s.max_abs = s.max_abs.max(magnitude(p));
        }
        s.suggested_inner_centered = suggest_inner(s.max_dev);
        s.suggested_inner_raw = suggest_inner(s.max_abs);
        s
    }
}

// --- Retour au centre -----------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct ReturnPoint {
    /// Position de repos atteinte.
    pub rest: Vec2,
    /// Direction d'ou le stick a ete lache.
    pub from_angle_deg: f32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct ReturnStats {
    pub n: i32,
    pub mean: Vec2,
    /// Pire retour (distance au zero).
    pub max_abs: f32,
    /// Ecart maximal entre un retour et la moyenne.
    pub spread: f32,
    pub suggested_inner_centered: f32,
    pub suggested_inner_raw: f32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
enum Phase {
    #[default]
    Idle,
    Armed,
    Settling,
}

/// Machine a etats alimentee a cadence fixe (t en secondes) : armee quand |v| > 0.85, lachee
/// quand |v| < 0.25, puis enregistre la position une fois stable (deplacement < 0,4 % sur
/// 150 ms) ou au bout de 1 s.
#[derive(Default, Clone)]
pub struct ReturnAnalyzer {
    phase: Phase,
    arm_angle: f32,
    release_t: f64,
    stable_since: f64,
    anchor: Vec2,
    points: Vec<ReturnPoint>,
}

impl ReturnAnalyzer {
    pub fn reset(&mut self) {
        *self = Self::default();
    }

    pub fn points(&self) -> &[ReturnPoint] {
        &self.points
    }

    pub fn armed(&self) -> bool {
        self.phase != Phase::Idle
    }

    pub fn add(&mut self, t: f64, v: Vec2) {
        if !finite(v) {
            return;
        }
        let m = magnitude(v);
        match self.phase {
            Phase::Idle => {
                if m > 0.85 {
                    self.phase = Phase::Armed;
                    self.arm_angle = angle_deg(v);
                }
            }
            Phase::Armed => {
                if m > 0.85 {
                    self.arm_angle = angle_deg(v); // derniere direction avant le lacher
                }
                if m < 0.25 {
                    self.phase = Phase::Settling;
                    self.release_t = t;
                    self.stable_since = t;
                    self.anchor = v;
                }
            }
            Phase::Settling => {
                if m > 0.5 {
                    // Repris en main avant stabilisation : on abandonne ce lacher.
                    self.phase = if m > 0.85 { Phase::Armed } else { Phase::Idle };
                    return;
                }
                if dist(v, self.anchor) > 0.004 {
                    self.anchor = v;
                    self.stable_since = t;
                }
                if t - self.stable_since >= 0.15 || t - self.release_t >= 1.0 {
                    self.points.push(ReturnPoint { rest: v, from_angle_deg: self.arm_angle });
                    self.phase = Phase::Idle;
                }
            }
        }
    }

    pub fn compute(&self) -> ReturnStats {
        let mut s = ReturnStats { n: self.points.len() as i32, ..Default::default() };
        if s.n == 0 {
            return s;
        }
        let n = s.n as f32;
        for p in &self.points {
            s.mean.x += p.rest.x / n;
            s.mean.y += p.rest.y / n;
            s.max_abs = s.max_abs.max(magnitude(p.rest));
        }
        for p in &self.points {
            s.spread = s.spread.max(dist(p.rest, s.mean));
        }
        s.suggested_inner_centered = suggest_inner(s.spread);
        s.suggested_inner_raw = suggest_inner(s.max_abs);
        s
    }
}

// --- Circularite ----------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct CircularityStats {
    /// Directions couvertes sur BINS.
    pub filled: i32,
    /// filled / BINS.
    pub coverage: f32,
    /// Moyenne de |r - 1| sur les directions couvertes.
    pub mean_error: f32,
    pub mean_radius: f32,
    pub min_radius: f32,
    pub max_radius: f32,
}

#[derive(Clone)]
pub struct CircularityAnalyzer {
    radius: [f32; CircularityAnalyzer::BINS],
}

impl Default for CircularityAnalyzer {
    fn default() -> Self {
        Self { radius: [0.0; Self::BINS] }
    }
}

impl CircularityAnalyzer {
    /// 5 degres par secteur.
    pub const BINS: usize = 72;

    pub fn reset(&mut self) {
        self.radius.fill(0.0);
    }

    pub fn radii(&self) -> &[f32; Self::BINS] {
        &self.radius
    }

    /// Centre du secteur.
    pub fn bin_angle_rad(bin: usize) -> f32 {
        (bin as f32 + 0.5) * 2.0 * PI / Self::BINS as f32
    }

    /// Ignore |v| < 0.5 (seul le bord compte).
    pub fn add(&mut self, v: Vec2) {
        if !finite(v) {
            return;
        }
        let m = magnitude(v);
        if m < 0.5 {
            return;
        }
        let mut a = v.y.atan2(v.x);
        if a < 0.0 {
            a += 2.0 * PI;
        }
        let bin = ((a / (2.0 * PI) * Self::BINS as f32) as usize).min(Self::BINS - 1);
        self.radius[bin] = self.radius[bin].max(m);
    }

    pub fn compute(&self) -> CircularityStats {
        let mut s = CircularityStats::default();
        let (mut sum_err, mut sum_r) = (0.0f32, 0.0f32);
        for &r in &self.radius {
            if r <= 0.0 {
                continue;
            }
            if s.filled == 0 || r < s.min_radius {
                s.min_radius = r;
            }
            s.max_radius = s.max_radius.max(r);
            sum_err += (r - 1.0).abs();
            sum_r += r;
            s.filled += 1;
        }
        s.coverage = s.filled as f32 / Self::BINS as f32;
        if s.filled > 0 {
            s.mean_error = sum_err / s.filled as f32;
            s.mean_radius = sum_r / s.filled as f32;
        }
        s
    }
}

// --- Resolution -----------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct AxisResolution {
    /// Valeurs int16 differentes observees.
    pub distinct: i32,
    /// Pas le plus frequent entre valeurs voisines observees (PGCD des ecarts).
    pub step: i32,
    /// log2(65536 / step) : resolution effective estimee.
    pub bits: f32,
}

#[derive(Clone)]
pub struct ResolutionAnalyzer {
    seen_x: Box<[u64; 1024]>,
    seen_y: Box<[u64; 1024]>,
}

impl Default for ResolutionAnalyzer {
    fn default() -> Self {
        Self { seen_x: Box::new([0; 1024]), seen_y: Box::new([0; 1024]) }
    }
}

fn gcd(mut a: i32, mut b: i32) -> i32 {
    while b != 0 {
        let t = a % b;
        a = b;
        b = t;
    }
    a.abs()
}

impl ResolutionAnalyzer {
    pub fn reset(&mut self) {
        self.seen_x.fill(0);
        self.seen_y.fill(0);
    }

    pub fn add(&mut self, x: i16, y: i16) {
        let ix = (x as i32 + 32768) as usize;
        let iy = (y as i32 + 32768) as usize;
        self.seen_x[ix >> 6] |= 1u64 << (ix & 63);
        self.seen_y[iy >> 6] |= 1u64 << (iy & 63);
    }

    pub fn x(&self) -> AxisResolution {
        Self::axis(&self.seen_x)
    }

    pub fn y(&self) -> AxisResolution {
        Self::axis(&self.seen_y)
    }

    fn axis(seen: &[u64; 1024]) -> AxisResolution {
        let test = |i: usize| seen[i >> 6] & (1u64 << (i & 63)) != 0;
        let mut r = AxisResolution {
            distinct: seen.iter().map(|w| w.count_ones() as i32).sum(),
            ..Default::default()
        };
        // Pas effectif = PGCD des ecarts entre valeurs observees voisines. Les butees
        // (-32768, +32767) sont exclues : une valeur bornee n'est pas un multiple du pas.
        let (mut prev, mut g, mut used) = (-1i32, 0i32, 0);
        for i in 1..65535usize {
            if !test(i) {
                continue;
            }
            if prev >= 0 {
                g = gcd(g, i as i32 - prev);
            }
            prev = i as i32;
            used += 1;
        }
        if used >= 32 && g > 0 {
            // Trop peu de valeurs : pas d'estimation.
            r.step = g;
            r.bits = (65536.0 / g as f64).log2() as f32;
        }
        r
    }
}
