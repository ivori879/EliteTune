//! File circulaire sans verrou, un producteur / un consommateur.
//! Producteur = thread temps reel (jamais bloque) ; consommateur = UI.

use std::cell::UnsafeCell;
use std::sync::atomic::{AtomicUsize, Ordering};

#[repr(align(64))]
struct Padded(AtomicUsize);

pub struct SpscRing<T: Copy + Default, const N: usize> {
    head: Padded,
    tail: Padded,
    buf: Box<[UnsafeCell<T>]>,
}

// SAFETY : un seul producteur ecrit buf[h] avant de publier head (Release) ; un seul consommateur
// lit buf[t] apres avoir observe head (Acquire) puis publie tail. Les deux ne touchent jamais la
// meme case en meme temps (la file refuse d'ecrire quand elle est pleine).
unsafe impl<T: Copy + Default + Send, const N: usize> Sync for SpscRing<T, N> {}
unsafe impl<T: Copy + Default + Send, const N: usize> Send for SpscRing<T, N> {}

impl<T: Copy + Default, const N: usize> Default for SpscRing<T, N> {
    fn default() -> Self {
        assert!(N >= 2 && N.is_power_of_two(), "N doit etre une puissance de 2");
        Self {
            head: Padded(AtomicUsize::new(0)),
            tail: Padded(AtomicUsize::new(0)),
            buf: (0..N).map(|_| UnsafeCell::new(T::default())).collect(),
        }
    }
}

impl<T: Copy + Default, const N: usize> SpscRing<T, N> {
    /// Renvoie false si la file est pleine (l'element est perdu, jamais d'attente).
    /// A n'appeler que depuis le thread producteur.
    pub fn push(&self, v: T) -> bool {
        let h = self.head.0.load(Ordering::Relaxed);
        let t = self.tail.0.load(Ordering::Acquire);
        if h.wrapping_sub(t) == N {
            return false;
        }
        // SAFETY : case libre (voir plus haut), ecrite par le seul producteur.
        unsafe { *self.buf[h & (N - 1)].get() = v };
        self.head.0.store(h.wrapping_add(1), Ordering::Release);
        true
    }

    /// A n'appeler que depuis le thread consommateur.
    pub fn pop(&self) -> Option<T> {
        let t = self.tail.0.load(Ordering::Relaxed);
        let h = self.head.0.load(Ordering::Acquire);
        if t == h {
            return None;
        }
        // SAFETY : case publiee par le producteur (Acquire ci-dessus), lue par le seul consommateur.
        let v = unsafe { *self.buf[t & (N - 1)].get() };
        self.tail.0.store(t.wrapping_add(1), Ordering::Release);
        Some(v)
    }

    pub const fn capacity() -> usize {
        N
    }
}
