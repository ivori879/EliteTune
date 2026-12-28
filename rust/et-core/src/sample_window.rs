//! Fenetre glissante de mesures (latence...). Ecrite et lue par un seul thread.

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct SampleStats {
    pub n: i32,
    pub mean: f64,
    pub p50: f64,
    pub p99: f64,
    pub max: f64,
}

pub struct SampleWindow<const N: usize> {
    buf: Box<[f64; N]>,
    head: usize,
    count: usize,
}

impl<const N: usize> Default for SampleWindow<N> {
    fn default() -> Self {
        Self { buf: Box::new([0.0; N]), head: 0, count: 0 }
    }
}

impl<const N: usize> SampleWindow<N> {
    pub fn add(&mut self, v: f64) {
        self.buf[self.head] = v;
        self.head = (self.head + 1) % N;
        if self.count < N {
            self.count += 1;
        }
    }

    pub fn reset(&mut self) {
        self.head = 0;
        self.count = 0;
    }

    pub fn compute(&self) -> SampleStats {
        let c = self.count;
        if c == 0 {
            return SampleStats::default();
        }
        let mut v: Vec<f64> = self.buf[..c].to_vec();
        v.sort_by(|a, b| a.total_cmp(b));
        SampleStats {
            n: c as i32,
            mean: v.iter().sum::<f64>() / c as f64,
            p50: v[c / 2],
            p99: v[(c - 1).min(c * 99 / 100)],
            max: v[c - 1],
        }
    }
}
