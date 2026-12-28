#include "device/xinput_source.h"

#include <windows.h>
#include <xinput.h>

namespace et {

namespace {
// Structure renvoyee par XInputGetCapabilitiesEx (ordinal 108 de xinput1_4.dll).
// Fonction non documentee mais en LECTURE SEULE, utilisee notamment par SDL
// pour obtenir VID/PID par slot. Si absente, on se rabat sur SetupAPI.
struct XInputCapsEx {
    XINPUT_CAPABILITIES caps;
    WORD vendorId;
    WORD productId;
    WORD productVersion;
    WORD unk1;
    DWORD unk2;
};
using GetCapsExFn = DWORD(WINAPI*)(DWORD, DWORD, DWORD, XInputCapsEx*);
}  // namespace

XInputSource::XInputSource() {
    HMODULE h = GetModuleHandleW(L"xinput1_4.dll");
    if (!h) h = LoadLibraryW(L"xinput1_4.dll");
    if (h) getCapsEx_ = reinterpret_cast<void*>(GetProcAddress(h, MAKEINTRESOURCEA(108)));
}

DeviceInfo XInputSource::Query(int slot) const {
    DeviceInfo inf;
    inf.backend = Name();
    inf.slot = slot;
    if (getCapsEx_) {
        XInputCapsEx c{};
        auto fn = reinterpret_cast<GetCapsExFn>(getCapsEx_);
        if (fn(1, static_cast<DWORD>(slot), 0, &c) == ERROR_SUCCESS) {
            inf.vidPidKnown = true;
            inf.vid = c.vendorId;
            inf.pid = c.productId;
            inf.productVersion = c.productVersion;
            inf.idMethod = "XInputGetCapabilitiesEx (lecture seule)";
        }
    }
    if (!inf.vidPidKnown) inf.idMethod = "indisponible (voir liste PnP)";
    inf.desc = inf.vidPidKnown ? FindDescriptor(inf.vid, inf.pid) : nullptr;
    return inf;
}

bool XInputSource::Open() {
    int best = -1;
    DeviceInfo bestInfo;
    for (int slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        if (slot == excluded_) continue;
        XINPUT_STATE s{};
        if (XInputGetState(static_cast<DWORD>(slot), &s) != ERROR_SUCCESS) continue;
        DeviceInfo inf = Query(slot);
        const bool isElite = inf.desc && inf.desc->isElite2;
        const bool bestIsElite = bestInfo.desc && bestInfo.desc->isElite2;
        if (best < 0 || (isElite && !bestIsElite)) {
            best = slot;
            bestInfo = inf;
        }
    }
    if (best < 0) return false;
    slot_ = best;
    info_ = bestInfo;
    return true;
}

bool XInputSource::Read(RawState& out) {
    if (slot_ < 0 || slot_ == excluded_) {
        slot_ = -1;
        return false;
    }
    XINPUT_STATE s{};
    if (XInputGetState(static_cast<DWORD>(slot_), &s) != ERROR_SUCCESS) {
        slot_ = -1;
        return false;
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    out.lx = s.Gamepad.sThumbLX;
    out.ly = s.Gamepad.sThumbLY;
    out.rx = s.Gamepad.sThumbRX;
    out.ry = s.Gamepad.sThumbRY;
    out.lt = s.Gamepad.bLeftTrigger;
    out.rt = s.Gamepad.bRightTrigger;
    out.buttons = s.Gamepad.wButtons;
    out.packet = s.dwPacketNumber;
    out.qpc = c.QuadPart;
    return true;
}

std::vector<SlotProbe> ProbeXInputSlots() {
    XInputSource src;
    std::vector<SlotProbe> r;
    for (int slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        XINPUT_STATE s{};
        if (XInputGetState(static_cast<DWORD>(slot), &s) != ERROR_SUCCESS) continue;
        const DeviceInfo inf = src.Query(slot);
        r.push_back({slot, inf.vidPidKnown, inf.vid, inf.pid});
    }
    return r;
}

}  // namespace et
