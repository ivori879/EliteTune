#include "device/battery.h"

#include <windows.h>
#include <xinput.h>

namespace et {

BatteryInfo QueryBattery(int slot) {
    BatteryInfo b;
    if (slot < 0 || slot > 3) return b;
    XINPUT_BATTERY_INFORMATION bi{};
    if (XInputGetBatteryInformation(static_cast<DWORD>(slot), BATTERY_DEVTYPE_GAMEPAD, &bi) != ERROR_SUCCESS) return b;
    b.ok = true;
    switch (bi.BatteryType) {
        case BATTERY_TYPE_DISCONNECTED: b.kind = BatteryKind::Disconnected; break;
        case BATTERY_TYPE_WIRED: b.kind = BatteryKind::Wired; break;
        case BATTERY_TYPE_ALKALINE: b.kind = BatteryKind::Alkaline; break;
        case BATTERY_TYPE_NIMH: b.kind = BatteryKind::NiMH; break;
        default: b.kind = BatteryKind::Unknown; break;
    }
    if (b.kind == BatteryKind::Alkaline || b.kind == BatteryKind::NiMH || b.kind == BatteryKind::Unknown)
        b.level = static_cast<int>(bi.BatteryLevel);  // BATTERY_LEVEL_EMPTY (0) .. BATTERY_LEVEL_FULL (3)
    return b;
}

const char* BatteryLevelName(int level) {
    switch (level) {
        case 0: return "vide";
        case 1: return "faible";
        case 2: return "moyenne";
        case 3: return "pleine";
        default: return "-";
    }
}

const char* BatteryKindName(BatteryKind k) {
    switch (k) {
        case BatteryKind::Disconnected: return "déconnectée";
        case BatteryKind::Wired: return "filaire (charge non rapportée)";
        case BatteryKind::Alkaline: return "piles";
        case BatteryKind::NiMH: return "accumulateur";
        default: return "inconnu";
    }
}

}  // namespace et
