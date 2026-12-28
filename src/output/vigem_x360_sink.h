#pragma once
// Sortie ViGEmBus : manette Xbox 360 virtuelle (VID 045E / PID 028E).
// ViGEmBus est un pilote signe mais archive (plus de mises a jour) :
// la sortie reste interchangeable via IOutputSink.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "output/output_sink.h"

namespace et {

class ViGEmX360Sink final : public IOutputSink {
public:
    using RumbleFn = std::function<void(uint8_t large, uint8_t small)>;

    // nullptr + err rempli si le bus est absent ou en erreur.
    static std::unique_ptr<ViGEmX360Sink> Create(RumbleFn onRumble, std::string& err);
    ~ViGEmX360Sink() override;
    ViGEmX360Sink(const ViGEmX360Sink&) = delete;
    ViGEmX360Sink& operator=(const ViGEmX360Sink&) = delete;

    const char* Name() const override { return "ViGEmBus · Xbox 360 virtuelle"; }
    bool Submit(const RawState& s) override;
    int UserIndex() const override { return userIndex_; }

    // Appele par le thread de notification ViGEm (vibrations demandees par le jeu).
    void OnRumble(uint8_t large, uint8_t small) {
        if (onRumble_) onRumble_(large, small);
    }

private:
    ViGEmX360Sink() = default;

    void* client_ = nullptr;  // PVIGEM_CLIENT (types ViGEm caches hors du .cpp)
    void* target_ = nullptr;  // PVIGEM_TARGET
    bool connected_ = false, added_ = false, notify_ = false;
    int userIndex_ = -1;
    RumbleFn onRumble_;
};

}  // namespace et
