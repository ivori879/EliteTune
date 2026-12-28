#include "device/device_descriptor.h"

namespace et {

namespace {
// "verified" passe a true uniquement apres test sur materiel reel (phase P0).
constexpr DeviceDescriptor kKnown[] = {
    {"Xbox Elite Series 2", kVidMicrosoft, 0x0B00, Transport::Usb, true, true, false},
    {"Xbox Elite Series 2", kVidMicrosoft, 0x0B05, Transport::Bluetooth, true, true, false},
    {"Xbox Elite Series 2", kVidMicrosoft, 0x0B22, Transport::Bluetooth, true, true, false},
    {"Xbox Elite (Series 1)", kVidMicrosoft, 0x02E3, Transport::Usb, false, true, false},
    {"Xbox One", kVidMicrosoft, 0x02DD, Transport::Usb, false, false, false},
    {"Xbox One S", kVidMicrosoft, 0x02EA, Transport::Usb, false, false, false},
    {"Xbox One S", kVidMicrosoft, 0x02FD, Transport::Bluetooth, false, false, false},
    {"Xbox One S", kVidMicrosoft, 0x0B20, Transport::Bluetooth, false, false, false},
    {"Xbox Series X|S", kVidMicrosoft, 0x0B12, Transport::Usb, false, false, false},
    {"Xbox Series X|S", kVidMicrosoft, 0x0B13, Transport::Bluetooth, false, false, false},
    {"Xbox 360", kVidMicrosoft, kPidXbox360, Transport::Usb, false, false, false},
    {"Manette Xbox (pilote Windows générique)", kVidMicrosoft, kPidXboxGipGeneric, Transport::Usb, false, false, false},
};
}  // namespace

const DeviceDescriptor* FindDescriptor(uint16_t vid, uint16_t pid) {
    for (const auto& d : kKnown)
        if (d.vid == vid && d.pid == pid) return &d;
    return nullptr;
}

const char* TransportName(Transport t) {
    switch (t) {
        case Transport::Usb: return "USB";
        case Transport::Bluetooth: return "Bluetooth";
        default: return "?";
    }
}

}  // namespace et
