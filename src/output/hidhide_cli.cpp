#include "output/hidhide_cli.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>

namespace et {

bool EqualsNoCase(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

std::vector<std::string> ParseCliList(const std::string& out, const std::string& key) {
    std::vector<std::string> r;
    const std::string tag = "--" + key;
    size_t pos = 0;
    while ((pos = out.find(tag, pos)) != std::string::npos) {
        size_t p = pos + tag.size();
        size_t eol = out.find_first_of("\r\n", p);
        if (eol == std::string::npos) eol = out.size();
        std::string v = out.substr(p, eol - p);
        // retire espaces et guillemets
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '"')) s.erase(s.begin());
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '"')) s.pop_back();
        };
        trim(v);
        if (!v.empty()) r.push_back(v);
        pos = eol;
    }
    return r;
}

std::vector<HidHideDevice> ParseGamingJson(const std::string& out, std::string* err) {
    std::vector<HidHideDevice> r;
    const size_t start = out.find('[');
    if (start == std::string::npos) {
        if (err) *err = "pas de JSON dans la sortie";
        return r;
    }
    auto j = nlohmann::json::parse(out.begin() + static_cast<std::ptrdiff_t>(start), out.end(), nullptr, false);
    if (j.is_discarded() || !j.is_array()) {
        if (err) *err = "JSON invalide";
        return r;
    }
    auto str = [](const nlohmann::json& o, const char* k) {
        return o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string();
    };
    auto boolean = [](const nlohmann::json& o, const char* k) {
        return o.contains(k) && o[k].is_boolean() && o[k].get<bool>();
    };
    for (const auto& container : j) {
        if (!container.is_object()) continue;
        const std::string name = str(container, "friendlyName");
        if (!container.contains("devices") || !container["devices"].is_array()) continue;
        for (const auto& d : container["devices"]) {
            if (!d.is_object()) continue;
            HidHideDevice h;
            h.friendlyName = name;
            h.instancePath = str(d, "deviceInstancePath");
            h.baseContainerPath = str(d, "baseContainerDeviceInstancePath");
            h.xusbPath = str(d, "xusbDeviceInstancePath");
            h.present = boolean(d, "present");
            h.gaming = boolean(d, "gamingDevice");
            if (!h.instancePath.empty()) r.push_back(std::move(h));
        }
    }
    return r;
}

std::optional<std::filesystem::path> HidHideCli::Locate() {
    wchar_t pf[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    std::filesystem::path base = n ? std::filesystem::path(pf) : std::filesystem::path(L"C:\\Program Files");
    base /= L"Nefarius Software Solutions";
    base /= L"HidHide";
    std::error_code ec;
    for (const auto& p : {base / L"HidHideCLI.exe", base / L"x64" / L"HidHideCLI.exe"})
        if (std::filesystem::exists(p, ec)) return p;
    return std::nullopt;
}

std::optional<bool> HidHideCli::CloakState(ProcResult* raw) const {
    ProcResult r = Run(L"--cloak-state");
    if (raw) *raw = r;
    if (!r.started) return std::nullopt;
    if (r.out.find("--cloak-on") != std::string::npos) return true;
    if (r.out.find("--cloak-off") != std::string::npos) return false;
    return std::nullopt;
}

std::vector<std::string> HidHideCli::HiddenDevices() const { return ParseCliList(Run(L"--dev-list").out, "dev-hide"); }

std::vector<std::string> HidHideCli::RegisteredApps() const { return ParseCliList(Run(L"--app-list").out, "app-reg"); }

std::vector<HidHideDevice> HidHideCli::GamingDevices(std::string* err) const {
    ProcResult r = Run(L"--dev-gaming");
    if (!r.started) {
        if (err) *err = "HidHideCLI ne démarre pas";
        return {};
    }
    return ParseGamingJson(r.out, err);
}

bool HidHideCli::Simple(const std::wstring& args, std::string* out) const {
    ProcResult r = Run(args);
    if (out) *out = r.out;
    return r.started && !r.timedOut && r.exitCode == 0;
}

static std::wstring Quoted(const std::string& s) { return L"\"" + FromUtf8(s) + L"\""; }

bool HidHideCli::Hide(const std::string& p, std::string* o) const { return Simple(L"--dev-hide " + Quoted(p), o); }
bool HidHideCli::Unhide(const std::string& p, std::string* o) const { return Simple(L"--dev-unhide " + Quoted(p), o); }
bool HidHideCli::AppReg(const std::string& p, std::string* o) const { return Simple(L"--app-reg " + Quoted(p), o); }
bool HidHideCli::AppUnreg(const std::string& p, std::string* o) const { return Simple(L"--app-unreg " + Quoted(p), o); }
bool HidHideCli::Cloak(bool on, std::string* o) const { return Simple(on ? L"--cloak-on" : L"--cloak-off", o); }

}  // namespace et
