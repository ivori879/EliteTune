#pragma once
// File circulaire sans verrou, un producteur / un consommateur.
// Producteur = thread temps reel (jamais bloque) ; consommateur = UI.

#include <array>
#include <atomic>
#include <cstddef>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)  // padding volontaire (alignas 64 anti faux-partage)
#endif

namespace et {

template <typename T, size_t N>
class SpscRing {
    static_assert(N >= 2 && (N & (N - 1)) == 0, "N doit etre une puissance de 2");

public:
    // Renvoie false si la file est pleine (l'element est perdu, jamais d'attente).
    bool Push(const T& v) {
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t t = tail_.load(std::memory_order_acquire);
        if (h - t == N) return false;
        buf_[h & (N - 1)] = v;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }

    bool Pop(T& out) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        if (t == h) return false;
        out = buf_[t & (N - 1)];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }

    static constexpr size_t Capacity() { return N; }

private:
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
    std::array<T, N> buf_{};
};

}  // namespace et

#ifdef _MSC_VER
#pragma warning(pop)
#endif
