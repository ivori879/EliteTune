#include "runtime/pnp_service.h"

#include <chrono>
#include <string>

#include "runtime/log.h"

namespace et {

PnpService::PnpService() : thread_([this](std::stop_token st) { Run(st); }) {}

PnpService::~PnpService() {
    thread_.request_stop();
    // jthread joint dans son destructeur ; cv_ est reveille par le stop_token.
}

void PnpService::RequestRescan() {
    {
        std::lock_guard lk(m_);
        rescan_ = true;
    }
    cv_.notify_all();
}

std::vector<PnpDevice> PnpService::Devices() const {
    std::lock_guard lk(m_);
    return devices_;
}

uint64_t PnpService::Generation() const {
    std::lock_guard lk(m_);
    return generation_;
}

void PnpService::Run(std::stop_token st) {
    using namespace std::chrono_literals;
    size_t lastCount = static_cast<size_t>(-1);
    std::unique_lock lk(m_);
    while (!st.stop_requested()) {
        lk.unlock();
        auto found = ScanXboxPnpDevices();
        if (found.size() != lastCount) {
            lastCount = found.size();
            Log::Get().Info("PnP : " + std::to_string(found.size()) + " noeud(s) Xbox detecte(s)");
        }
        lk.lock();
        devices_ = std::move(found);
        ++generation_;
        cv_.wait_for(lk, st, 3s, [this] { return rescan_; });
        rescan_ = false;
    }
}

}  // namespace et
