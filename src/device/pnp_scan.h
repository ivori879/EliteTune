#pragma once
// Enumeration Plug-and-Play (SetupAPI, lecture seule) des noeuds de
// peripheriques Xbox presents. Sert au diagnostic USB/HID : on voit quel
// pilote (service) gere chaque noeud (xboxgip, dc1-controller, HidUsb,
// xinputhid, et plus tard HidHide/ViGEm).

#include <cstdint>
#include <string>
#include <vector>

#include "device/device_descriptor.h"

namespace et {

struct PnpDevice {
    std::string name;        // nom convivial ou description
    std::string hardwareId;  // premier identifiant materiel
    std::string instanceId;
    std::string service;     // pilote charge
    uint16_t vid = 0, pid = 0;
    const DeviceDescriptor* desc = nullptr;
};

// Peut prendre plusieurs dizaines de ms : ne jamais appeler depuis le thread
// temps reel ni depuis l'UI.
std::vector<PnpDevice> ScanXboxPnpDevices();

// Modele d'une manette dont XInput donne un identifiant generique (045E:02FF) ou inconnu.
// Le modele est deduit des noeuds PnP presents, seulement si une seule famille de manette Xbox
// reelle est branchee (la manette 360 virtuelle et les noeuds generiques sont ignores).
// Plusieurs modeles differents : ambigu, nullptr. Identifiant XInput deja connu : son descripteur.
// fromPnp (facultatif) : true si le resultat vient des noeuds PnP. Pur : teste.
const DeviceDescriptor* ResolveModel(uint16_t vid, uint16_t pid, const std::vector<PnpDevice>& pnp,
                                     bool* fromPnp = nullptr);

}  // namespace et
