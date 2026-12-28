#pragma once
// Session de masquage HidHide reversible.
//
// Regle : on ne touche qu'a ce qu'on ajoute. Avant toute modification,
// l'intention (etat d'origine + ajouts prevus) est ecrite sur disque ; la
// restauration ne retire que nos ajouts et remet le cloak dans son etat
// d'origine. Une configuration HidHide preexistante (DS4Windows...) est
// donc preservee, meme apres un plantage (processus garde-fou).

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "output/hidhide_cli.h"

namespace et::cloak {

struct State {
    bool cloakWasOn = false;
    std::string appPath;
    bool appAdded = false;
    std::vector<std::string> addedDevices;
};

std::filesystem::path StateFile();
bool Save(const State& s);
std::optional<State> Load();
void Clear();

struct ApplyResult {
    bool ok = false;
    std::string error;
    State state;
};

// Chemins a masquer pour les Elite Series 2 presentes : noeud HID, conteneur
// USB et noeud XUSB (necessaire pour les manettes XInput selon la doc HidHide).
std::vector<std::string> EliteDevicePaths(const HidHideCli& cli, std::string& log);

ApplyResult Apply(const HidHideCli& cli, const std::string& appPath, const std::vector<std::string>& devices);
bool Restore(const HidHideCli& cli, const State& s, std::string& log);

}  // namespace et::cloak
