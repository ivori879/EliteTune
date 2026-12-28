#pragma once
// Pilotage de HidHide via son outil officiel HidHideCLI.exe (interface
// documentee : https://docs.nefarius.at/projects/HidHide/CLI-Usage/).
// Pas d'IOCTL bricole : uniquement les commandes publiques du CLI.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "output/process_util.h"

namespace et {

struct HidHideDevice {
    std::string friendlyName;
    std::string instancePath;      // deviceInstancePath
    std::string baseContainerPath; // baseContainerDeviceInstancePath (USB\...)
    std::string xusbPath;          // xusbDeviceInstancePath (si present)
    bool present = false;
    bool gaming = false;
};

class HidHideCli {
public:
    static std::optional<std::filesystem::path> Locate();
    explicit HidHideCli(std::filesystem::path exe) : exe_(std::move(exe)) {}

    const std::filesystem::path& Path() const { return exe_; }
    ProcResult Run(const std::wstring& args) const { return RunCapture(exe_, args); }

    std::optional<bool> CloakState(ProcResult* raw = nullptr) const;  // nullopt = echec
    std::vector<std::string> HiddenDevices() const;   // --dev-list
    std::vector<std::string> RegisteredApps() const;  // --app-list
    std::vector<HidHideDevice> GamingDevices(std::string* err = nullptr) const;  // --dev-gaming (JSON)

    bool Hide(const std::string& path, std::string* out = nullptr) const;
    bool Unhide(const std::string& path, std::string* out = nullptr) const;
    bool AppReg(const std::string& path, std::string* out = nullptr) const;
    bool AppUnreg(const std::string& path, std::string* out = nullptr) const;
    bool Cloak(bool on, std::string* out = nullptr) const;

private:
    bool Simple(const std::wstring& args, std::string* out) const;
    std::filesystem::path exe_;
};

// Extrait les valeurs des lignes `--<key> "valeur"` (format de --dev-list / --app-list).
std::vector<std::string> ParseCliList(const std::string& out, const std::string& key);
// Parse la sortie JSON de --dev-gaming / --dev-all (tolerant aux champs manquants).
std::vector<HidHideDevice> ParseGamingJson(const std::string& out, std::string* err = nullptr);
bool EqualsNoCase(const std::string& a, const std::string& b);

}  // namespace et
