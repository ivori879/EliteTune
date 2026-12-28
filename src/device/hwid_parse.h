#pragma once
// Extraction VID/PID depuis un identifiant materiel Windows. Pur (testable).
// Formats geres :
//   USB\VID_045E&PID_0B00&...            (USB, HID)
//   HID\VID_045E&PID_0B00&IG_00          (HID)
//   BTHLEDEVICE\{...}_Dev_VID&02045e_PID&0b13_REV&0509  (Bluetooth LE)
//   HID\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05  (Bluetooth classique)
// Le prefixe 02 / 0002 (source du VID = Bluetooth SIG) est ignore : seuls les 16 bits bas comptent.

#include <cstdint>
#include <string_view>

#include "device/device_descriptor.h"

namespace et {

struct VidPid {
    uint16_t vid = 0, pid = 0;
    bool ok = false;
};

namespace detail {
inline int HexVal(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

inline bool StartsWithNoCase(std::wstring_view s, size_t at, std::wstring_view key) {
    if (at + key.size() > s.size()) return false;
    for (size_t i = 0; i < key.size(); ++i) {
        wchar_t a = s[at + i], b = key[i];
        if (a >= L'a' && a <= L'z') a = static_cast<wchar_t>(a - 32);
        if (a != b) return false;
    }
    return true;
}

// Cherche KEY_xxxx ou KEY&[xx]xxxx ; renvoie les 16 bits de poids faible.
inline bool FindHexField(std::wstring_view s, std::wstring_view key, uint16_t& out) {
    for (size_t i = 0; i + key.size() + 1 < s.size(); ++i) {
        if (!StartsWithNoCase(s, i, key)) continue;
        const wchar_t sep = s[i + key.size()];
        if (sep != L'_' && sep != L'&') continue;
        uint32_t v = 0;
        int digits = 0;
        for (size_t j = i + key.size() + 1; j < s.size() && digits < 8; ++j, ++digits) {
            const int h = HexVal(s[j]);
            if (h < 0) break;
            v = (v << 4) | static_cast<uint32_t>(h);
        }
        if (digits >= 4) {
            out = static_cast<uint16_t>(v & 0xFFFF);
            return true;
        }
    }
    return false;
}
}  // namespace detail

inline VidPid ParseVidPid(std::wstring_view hwid) {
    VidPid r;
    r.ok = detail::FindHexField(hwid, L"VID", r.vid) && detail::FindHexField(hwid, L"PID", r.pid);
    return r;
}

// Bus deduit d'un identifiant d'instance ou materiel (sert quand le PID n'est pas dans la table).
inline Transport TransportFromHwid(std::wstring_view id) {
    auto has = [&](std::wstring_view key) {
        for (size_t i = 0; i + key.size() <= id.size(); ++i)
            if (detail::StartsWithNoCase(id, i, key)) return true;
        return false;
    };
    // Profils HID Bluetooth : 1124 = HID classique, 1812 = HID over GATT (Bluetooth LE).
    if (has(L"BTHENUM") || has(L"BTHLEDEVICE") || has(L"{00001124-") || has(L"{00001812-"))
        return Transport::Bluetooth;
    if (has(L"USB\\")) return Transport::Usb;
    return Transport::Unknown;
}

}  // namespace et
