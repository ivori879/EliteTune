//! Mesure du taux de rapport EFFECTIF de la manette.
//!
//! La source fournit un compteur de paquets qui n'avance que quand l'etat change
//! (dwPacketNumber pour XInput). On horodate chaque changement et on etudie les intervalles.
//! Limites (affichees dans l'UI) : stick immobile => mesure non fiable ; delai manette -> PC,
//! pas la latence de bout en bout ; resolution bornee par la frequence d'interrogation (~1 kHz).

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct ReportStats {
    /// Changements d'etat recus sur la derniere seconde.
    pub updates_last_second: i32,
    /// Intervalles utilises pour les statistiques.
    pub interval_samples: i32,
    pub median_interval_ms: f64,
    pub min_interval_ms: f64,
    pub p95_interval_ms: f64,
    /// Ecart-type des intervalles.
    pub jitter_ms: f64,
    /// Moyenne des intervalles retenus (au plus 3 x la mediane).
    pub mean_interval_ms: f64,
    /// 1000 / moyenne (la mediane est biaisee par la lecture a 1 kHz).
    pub estimated_hz: f64,
    /// Taux proche de la frequence de lecture : valeur plancher, pas exacte.
    pub at_poll_limit: bool,
    /// Assez d'echantillons (stick en mouvement).
    pub reliable: bool,
}

pub struct ReportRateMeter {
    ts: Box<[f64; ReportRateMeter::CAPACITY]>,
    head: usize,
    count: usize,
}

impl Default for ReportRateMeter {
    fn default() -> Self {
        Self { ts: Box::new([0.0; Self::CAPACITY]), head: 0, count: 0 }
    }
}

impl ReportRateMeter {
    pub const CAPACITY: usize = 2048;
    /// Fenetre d'analyse des intervalles.
    pub const WINDOW_S: f64 = 2.0;
    /// Au-dela : stick immobile, ignore.
    pub const MAX_GAP_S: f64 = 0.05;
    pub const MIN_SAMPLES: i32 = 60;
    /// Periode de lecture du thread temps reel.
    pub const POLL_PERIOD_MS: f64 = 1.0;

    pub fn on_packet(&mut self, t: f64) {
        self.ts[self.head] = t;
        self.head = (self.head + 1) % Self::CAPACITY;
        if self.count < Self::CAPACITY {
            self.count += 1;
        }
    }

    pub fn reset(&mut self) {
        self.count = 0;
        self.head = 0;
    }

    pub fn compute(&self, now: f64) -> ReportStats {
        let mut r = ReportStats::default();
        let mut iv: Vec<f64> = Vec::with_capacity(self.count);
        let mut prev = -1.0;
        for i in 0..self.count {
            let t = self.ts[(self.head + Self::CAPACITY - self.count + i) % Self::CAPACITY];
            if t >= now - 1.0 && t <= now {
                r.updates_last_second += 1;
            }
            if prev >= 0.0 && prev >= now - Self::WINDOW_S {
                let d = t - prev;
                if d > 0.0 && d < Self::MAX_GAP_S {
                    iv.push(d * 1000.0);
                }
            }
            prev = t;
        }
        r.interval_samples = iv.len() as i32;
        if iv.is_empty() {
            return r;
        }
        iv.sort_by(|a, b| a.total_cmp(b));
        let n = iv.len();
        r.min_interval_ms = iv[0];
        r.median_interval_ms = if n % 2 == 1 { iv[n / 2] } else { 0.5 * (iv[n / 2 - 1] + iv[n / 2]) };
        let p95 = ((0.95 * n as f64).ceil() as usize).saturating_sub(1);
        r.p95_interval_ms = iv[(n - 1).min(p95)];

        let mean = iv.iter().sum::<f64>() / n as f64;
        let var = iv.iter().map(|d| (d - mean) * (d - mean)).sum::<f64>();
        r.jitter_ms = (var / n as f64).sqrt();

        // Les instants sont arrondis a la lecture (1 ms) : une manette a 800 Hz donne surtout des
        // intervalles de 1 ms et quelques-uns de 2 ms. La mediane vaut alors 1 ms (« 1000 Hz », faux) ;
        // la moyenne retrouve 1,25 ms. On ecarte les pauses (stick ralenti) : intervalles > 3 x mediane.
        let cut = (3.0 * r.median_interval_ms).max(3.0 * Self::POLL_PERIOD_MS);
        let (sum, kept) = iv.iter().filter(|&&d| d <= cut).fold((0.0, 0usize), |(s, k), d| (s + d, k + 1));
        r.mean_interval_ms = if kept > 0 { sum / kept as f64 } else { r.median_interval_ms };
        if r.mean_interval_ms > 0.0 {
            r.estimated_hz = 1000.0 / r.mean_interval_ms;
        }
        r.at_poll_limit = r.mean_interval_ms < Self::POLL_PERIOD_MS * 1.15;
        r.reliable = r.interval_samples >= Self::MIN_SAMPLES;
        r
    }
}
