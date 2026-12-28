#include "output/cloak_session.h"

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

#include "device/device_descriptor.h"
#include "device/hwid_parse.h"
#include "device/pnp_scan.h"
#include "output/process_util.h"

namespace et::cloak {

namespace {
bool ContainsNoCase(const std::vector<std::string>& v, const std::string& x) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return EqualsNoCase(s, x); });
}

bool IsElitePath(const std::string& path) {
    const VidPid vp = ParseVidPid(FromUtf8(path));
    if (!vp.ok) return false;
    const DeviceDescriptor* d = FindDescriptor(vp.vid, vp.pid);
    return d && d->isElite2;
}

void AddUnique(std::vector<std::string>& v, const std::string& x) {
    if (!x.empty() && !ContainsNoCase(v, x)) v.push_back(x);
}
}  // namespace

std::filesystem::path StateFile() { return AppDataDir() / L"cloak_state.json"; }

bool Save(const State& s) {
    nlohmann::json j;
    j["version"] = 1;
    j["cloakWasOn"] = s.cloakWasOn;
    j["appPath"] = s.appPath;
    j["appAdded"] = s.appAdded;
    j["addedDevices"] = s.addedDevices;
    const auto tmp = StateFile().wstring() + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << j.dump(2);
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, StateFile(), ec);  // remplacement atomique
    return !ec;
}

std::optional<State> Load() {
    std::ifstream f(StateFile(), std::ios::binary);
    if (!f) return std::nullopt;
    auto j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    State s;
    s.cloakWasOn = j.value("cloakWasOn", false);
    s.appPath = j.value("appPath", std::string());
    s.appAdded = j.value("appAdded", false);
    if (j.contains("addedDevices") && j["addedDevices"].is_array())
        for (const auto& d : j["addedDevices"])
            if (d.is_string()) s.addedDevices.push_back(d.get<std::string>());
    return s;
}

void Clear() {
    std::error_code ec;
    std::filesystem::remove(StateFile(), ec);
}

std::vector<std::string> EliteDevicePaths(const HidHideCli& cli, std::string& log) {
    std::vector<std::string> paths;
    std::string err;
    for (const auto& d : cli.GamingDevices(&err)) {
        if (!(IsElitePath(d.instancePath) || IsElitePath(d.baseContainerPath) || IsElitePath(d.xusbPath))) continue;
        AddUnique(paths, d.instancePath);
        AddUnique(paths, d.baseContainerPath);
        AddUnique(paths, d.xusbPath);
    }
    if (!err.empty()) log += "--dev-gaming : " + err + ". ";
    // Complement / repli : noeuds PnP de l'Elite vus par SetupAPI.
    for (const auto& p : ScanXboxPnpDevices())
        if (p.desc && p.desc->isElite2) AddUnique(paths, p.instanceId);
    return paths;
}

ApplyResult Apply(const HidHideCli& cli, const std::string& appPath, const std::vector<std::string>& devices) {
    ApplyResult r;
    ProcResult raw;
    const auto cloakOn = cli.CloakState(&raw);
    if (!cloakOn) {
        r.error = raw.elevationRequired ? "HidHide exige les droits administrateur"
                  : !raw.started        ? "HidHideCLI ne démarre pas"
                                        : "État HidHide illisible : " + raw.out.substr(0, 200);
        return r;
    }
    const auto hidden = cli.HiddenDevices();
    const auto apps = cli.RegisteredApps();

    State& s = r.state;
    s.cloakWasOn = *cloakOn;
    s.appPath = appPath;
    s.appAdded = !ContainsNoCase(apps, appPath);
    for (const auto& d : devices)
        if (!ContainsNoCase(hidden, d)) s.addedDevices.push_back(d);

    // Intention ecrite AVANT de modifier quoi que ce soit.
    if (!Save(s)) {
        r.error = "Impossible d'écrire l'état de restauration (" + ToUtf8(StateFile().wstring()) + ")";
        return r;
    }

    std::string out, log;
    bool ok = true;
    if (s.appAdded && !cli.AppReg(appPath, &out)) {
        r.error = "--app-reg a échoué : " + out.substr(0, 200);
        ok = false;
    }
    for (const auto& d : s.addedDevices) {
        if (!ok) break;
        if (!cli.Hide(d, &out)) {
            r.error = "--dev-hide a échoué pour " + d + " : " + out.substr(0, 200);
            ok = false;
        }
    }
    if (ok && !s.cloakWasOn && !cli.Cloak(true, &out)) {
        r.error = "--cloak-on a échoué : " + out.substr(0, 200);
        ok = false;
    }
    if (ok && cli.CloakState() != std::optional<bool>(true)) {
        r.error = "Le masquage n'est pas actif après --cloak-on";
        ok = false;
    }
    if (!ok) {
        Restore(cli, s, log);
        Clear();
        return r;
    }
    r.ok = true;
    return r;
}

bool Restore(const HidHideCli& cli, const State& s, std::string& log) {
    bool ok = true;
    std::string out;
    // Ordre inverse : d'abord rendre la manette visible.
    if (!s.cloakWasOn && !cli.Cloak(false, &out)) {
        ok = false;
        log += "--cloak-off a échoué. ";
    }
    for (const auto& d : s.addedDevices)
        if (!cli.Unhide(d, &out)) {
            ok = false;
            log += "--dev-unhide a échoué : " + d + ". ";
        }
    if (s.appAdded && !s.appPath.empty() && !cli.AppUnreg(s.appPath, &out)) {
        ok = false;
        log += "--app-unreg a échoué. ";
    }
    return ok;
}

}  // namespace et::cloak
