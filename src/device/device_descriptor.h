#pragma once
// Table des manettes connues. Ajouter une manette = ajouter une ligne ici
// (et, si besoin, une source d'entree dediee). Le reste du code ne connait
// que DeviceDescriptor.

#include <cstdint>

namespace et {

enum class Transport { Unknown, Usb, Bluetooth };

struct DeviceDescriptor {
    const char* name;
    uint16_t vid;
    uint16_t pid;
    Transport transport;
    bool isElite2;      // cible principale, profils et UI optimises
    bool hasPaddles;    // palettes arriere (non exposees par XInput)
    bool verified;      // PID confirme en conditions reelles par le projet
};

const DeviceDescriptor* FindDescriptor(uint16_t vid, uint16_t pid);
const char* TransportName(Transport t);

inline constexpr uint16_t kVidMicrosoft = 0x045E;
// Identifiant generique que XInput renvoie pour les manettes Xbox One / Series / Elite branchees en USB
// avec le pilote Xbox actuel de Windows (xboxgip) : le modele reel n'est lisible que dans les noeuds PnP.
inline constexpr uint16_t kPidXboxGipGeneric = 0x02FF;
inline constexpr uint16_t kPidXbox360 = 0x028E;  // aussi la manette virtuelle ViGEm

}  // namespace et
