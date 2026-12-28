#pragma once
// Rafraichit la liste PnP en arriere-plan (toutes les 3 s ou a la demande),
// pour ne jamais bloquer ni l'UI ni le thread temps reel.

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "device/pnp_scan.h"

namespace et {

class PnpService {
public:
    PnpService();
    ~PnpService();
    void RequestRescan();
    std::vector<PnpDevice> Devices() const;
    uint64_t Generation() const;

private:
    void Run(std::stop_token st);

    mutable std::mutex m_;
    std::condition_variable_any cv_;
    std::vector<PnpDevice> devices_;
    uint64_t generation_ = 0;
    bool rescan_ = false;
    std::jthread thread_;  // dernier membre
};

}  // namespace et
