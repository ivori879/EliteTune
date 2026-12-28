#include "device/pnp_scan.h"

#include <windows.h>
#include <setupapi.h>

#include <iterator>

#include "device/hwid_parse.h"

namespace et {

namespace {
std::string ToUtf8(const wchar_t* w) {
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

bool GetProp(HDEVINFO h, SP_DEVINFO_DATA& d, DWORD prop, wchar_t* buf, DWORD bytes) {
    buf[0] = L'\0';
    DWORD type = 0, req = 0;
    return SetupDiGetDeviceRegistryPropertyW(h, &d, prop, &type, reinterpret_cast<PBYTE>(buf), bytes,
                                             &req) != FALSE;
}
}  // namespace

std::vector<PnpDevice> ScanXboxPnpDevices() {
    std::vector<PnpDevice> out;
    HDEVINFO h = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (h == INVALID_HANDLE_VALUE) return out;

    SP_DEVINFO_DATA d{};
    d.cbSize = sizeof(d);
    wchar_t buf[2048];
    constexpr DWORD kBytes = static_cast<DWORD>(sizeof(buf));
    constexpr DWORD kBytesMultiSz = kBytes - static_cast<DWORD>(sizeof(wchar_t) * 2);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(h, i, &d); ++i) {
        // SPDRP_HARDWAREID est une liste MULTI_SZ : la premiere entree suffit.
        if (!GetProp(h, d, SPDRP_HARDWAREID, buf, kBytesMultiSz)) continue;
        const VidPid vp = ParseVidPid(buf);
        if (!vp.ok || vp.vid != kVidMicrosoft) continue;
        const DeviceDescriptor* desc = FindDescriptor(vp.vid, vp.pid);
        if (!desc) continue;  // autres peripheriques Microsoft (souris, clavier...)

        PnpDevice p;
        p.vid = vp.vid;
        p.pid = vp.pid;
        p.desc = desc;
        p.hardwareId = ToUtf8(buf);

        if (GetProp(h, d, SPDRP_FRIENDLYNAME, buf, kBytes) && buf[0])
            p.name = ToUtf8(buf);
        else if (GetProp(h, d, SPDRP_DEVICEDESC, buf, kBytes))
            p.name = ToUtf8(buf);
        if (GetProp(h, d, SPDRP_SERVICE, buf, kBytes)) p.service = ToUtf8(buf);

        DWORD req = 0;
        if (SetupDiGetDeviceInstanceIdW(h, &d, buf, static_cast<DWORD>(std::size(buf)), &req))
            p.instanceId = ToUtf8(buf);

        out.push_back(std::move(p));
    }
    SetupDiDestroyDeviceInfoList(h);
    return out;
}

const DeviceDescriptor* ResolveModel(uint16_t vid, uint16_t pid, const std::vector<PnpDevice>& pnp, bool* fromPnp) {
    if (fromPnp) *fromPnp = false;
    const DeviceDescriptor* direct = FindDescriptor(vid, pid);
    const bool generic = vid == kVidMicrosoft && (pid == kPidXboxGipGeneric || !direct);
    if (!generic) return direct;
    const DeviceDescriptor* found = nullptr;
    for (const PnpDevice& d : pnp) {
        if (!d.desc || d.pid == kPidXboxGipGeneric || d.pid == kPidXbox360) continue;
        if (!found) {
            found = d.desc;
        } else if (std::string(found->name) != d.desc->name) {
            return direct;  // deux modeles differents branches : impossible de savoir lequel est ce slot
        } else if (found->transport == Transport::Unknown && d.desc->transport != Transport::Unknown) {
            found = d.desc;
        }
    }
    if (!found) return direct;
    if (fromPnp) *fromPnp = true;
    return found;
}
}  // namespace et
