#pragma once
// Niveau de batterie rapporte par XInput (utile surtout en Bluetooth / sans fil).
// XInput ne donne que 4 paliers (vide, faible, moyen, plein), pas de pourcentage.
// Cable USB : XInput annonce "filaire" et ne donne pas la charge.
// Ne pas appeler depuis le thread temps reel (appel systeme, quelques dizaines de µs).

namespace et {

enum class BatteryKind { Unknown, Disconnected, Wired, Alkaline, NiMH };

struct BatteryInfo {
    bool ok = false;
    BatteryKind kind = BatteryKind::Unknown;
    int level = -1;  // 0 vide, 1 faible, 2 moyen, 3 plein ; -1 si sans objet
};

BatteryInfo QueryBattery(int xinputSlot);
const char* BatteryLevelName(int level);
const char* BatteryKindName(BatteryKind k);

}  // namespace et
