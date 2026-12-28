#pragma once

#include <vector>

#include "device/input_source.h"

namespace et {

// Source XInput 1.4 (pilote Microsoft, aucune installation requise).
// En USB, l'Elite Series 2 passe par xboxgip.sys ; XInput est la voie
// documentee pour la lire. Lecture seule : aucune ecriture vers la manette.
class XInputSource final : public IInputSource {
public:
    XInputSource();
    const char* Name() const override { return "XInput 1.4"; }
    bool Open() override;
    bool Read(RawState& out) override;
    DeviceInfo Info() const override { return info_; }
    void SetExcludedSlot(int slot) override { excluded_ = slot; }

    bool HasCapabilitiesEx() const { return getCapsEx_ != nullptr; }
    DeviceInfo Query(int slot) const;

private:
    void* getCapsEx_ = nullptr;  // XInputGetCapabilitiesEx (ordinal 108), optionnel
    int slot_ = -1;
    int excluded_ = -1;
    DeviceInfo info_;
};

// Ce que voit le processus appelant sur les 4 slots XInput. Execute par le
// garde-fou (non autorise dans HidHide) = ce que voit un jeu.
struct SlotProbe {
    int slot = -1;
    bool vidPidKnown = false;
    uint16_t vid = 0, pid = 0;
};
std::vector<SlotProbe> ProbeXInputSlots();

}  // namespace et
