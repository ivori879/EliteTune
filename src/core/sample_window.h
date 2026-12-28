#pragma once
// Fenetre glissante de mesures (latence...). Ecrite par un seul thread ;
// Compute() est appele par ce meme thread (publication periodique).

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace et {

struct SampleStats {
    int n = 0;
    double mean = 0, p50 = 0, p99 = 0, max = 0;
};

template <size_t N>
class SampleWindow {
public:
    void Add(double v) {
        buf_[head_] = v;
        head_ = (head_ + 1) % N;
        if (count_ < N) ++count_;
    }
    void Reset() { head_ = count_ = 0; }

    SampleStats Compute() const {
        SampleStats s;
        if (count_ == 0) return s;
        std::vector<double> v(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(count_));
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (double x : v) sum += x;
        s.n = static_cast<int>(count_);
        s.mean = sum / static_cast<double>(count_);
        s.p50 = v[count_ / 2];
        s.p99 = v[std::min(count_ - 1, (count_ * 99) / 100)];
        s.max = v.back();
        return s;
    }

private:
    std::array<double, N> buf_{};
    size_t head_ = 0, count_ = 0;
};

}  // namespace et
