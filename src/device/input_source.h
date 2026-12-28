#pragma once
// Interface d'une source d'entree (XInput aujourd'hui ; WGI, GameInput,
// HID Bluetooth plus tard). Appelee uniquement depuis le thread temps reel.

#include <cstdint>
#include <string>

#include "core/types.h"
#include "device/device_descriptor.h"

namespace et {

struct DeviceInfo {
    std::string backend;        // ex. "XInput 1.4"
    int slot = -1;              // index utilisateur XInput (0..3)
    bool vidPidKnown = false;
    uint16_t vid = 0, pid = 0, productVersion = 0;
    std::string idMethod;       // comment VID/PID ont ete obtenus
    const DeviceDescriptor* desc = nullptr;  // nullptr = manette non repertoriee
};

class IInputSource {
public:
    virtual ~IInputSource() = default;
    virtual const char* Name() const = 0;
    // Cherche une manette ; prefere une Elite Series 2. Peut etre lent (ms).
    virtual bool Open() = 0;
    // Lit l'etat courant ; false = manette perdue (il faudra rappeler Open).
    virtual bool Read(RawState& out) = 0;
    virtual DeviceInfo Info() const = 0;
    // Slot a ne jamais lire (celui de notre propre manette virtuelle).
    virtual void SetExcludedSlot(int slot) = 0;
};

}  // namespace et
