#include "core/report_rate.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace et {

void ReportRateMeter::OnPacket(double t) {
    ts_[head_] = t;
    head_ = (head_ + 1) % kCapacity;
    if (count_ < kCapacity) ++count_;
}

ReportStats ReportRateMeter::Compute(double now) const {
    ReportStats r;
    std::vector<double> iv;
    iv.reserve(count_);

    double prev = -1.0;
    for (size_t i = 0; i < count_; ++i) {
        const double t = ts_[(head_ + kCapacity - count_ + i) % kCapacity];
        if (t >= now - 1.0 && t <= now) ++r.updatesLastSecond;
        if (prev >= 0.0 && prev >= now - kWindowS) {
            const double d = t - prev;
            if (d > 0.0 && d < kMaxGapS) iv.push_back(d * 1000.0);
        }
        prev = t;
    }

    r.intervalSamples = static_cast<int>(iv.size());
    if (iv.empty()) return r;

    std::sort(iv.begin(), iv.end());
    const size_t n = iv.size();
    r.minIntervalMs = iv.front();
    r.medianIntervalMs = (n % 2) ? iv[n / 2] : 0.5 * (iv[n / 2 - 1] + iv[n / 2]);
    r.p95IntervalMs = iv[std::min(n - 1, static_cast<size_t>(std::ceil(0.95 * n)) - 1)];

    double mean = 0.0;
    for (double d : iv) mean += d;
    mean /= static_cast<double>(n);
    double var = 0.0;
    for (double d : iv) var += (d - mean) * (d - mean);
    r.jitterMs = std::sqrt(var / static_cast<double>(n));

    // Les instants sont arrondis a la lecture (1 ms) : une manette a 800 Hz donne surtout des
    // intervalles de 1 ms et quelques-uns de 2 ms. La mediane vaut alors 1 ms (« 1000 Hz », faux) ;
    // la moyenne retrouve 1,25 ms. On ecarte les pauses (stick ralenti) : intervalles > 3 x mediane.
    const double cut = std::max(3.0 * r.medianIntervalMs, 3.0 * kPollPeriodMs);
    double sum = 0.0;
    int kept = 0;
    for (double d : iv)
        if (d <= cut) {
            sum += d;
            ++kept;
        }
    r.meanIntervalMs = kept ? sum / kept : r.medianIntervalMs;
    if (r.meanIntervalMs > 0.0) r.estimatedHz = 1000.0 / r.meanIntervalMs;
    r.atPollLimit = r.meanIntervalMs < kPollPeriodMs * 1.15;
    r.reliable = r.intervalSamples >= kMinSamples;
    return r;
}

}  // namespace et
