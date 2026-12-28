#include "runtime/profile_store.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "output/process_util.h"
#include "runtime/log.h"

namespace et {

namespace fs = std::filesystem;

fs::path ProfileStore::Dir() {
    const fs::path d = AppDataDir() / L"profiles";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

fs::path ProfileStore::PathFor(const std::string& name) {
    return Dir() / FromUtf8(profile::SafeFileName(name) + ".json");
}

bool ProfileStore::ReadText(const fs::path& file, std::string& out) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF && static_cast<unsigned char>(out[1]) == 0xBB &&
        static_cast<unsigned char>(out[2]) == 0xBF)
        out.erase(0, 3);  // BOM UTF-8 (fichier edite a la main)
    return true;
}

bool ProfileStore::WriteTextAtomic(const fs::path& file, const std::string& text) {
    const fs::path tmp = file.wstring() + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << text;
        f.flush();
        if (!f) return false;
    }
    // MoveFileEx : remplacement atomique sur le meme volume.
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

ProfileEntry ProfileStore::Load(const fs::path& file) {
    ProfileEntry e;
    e.path = file;
    std::string text;
    if (!ReadText(file, text)) {
        e.error = "fichier illisible";
        return e;
    }
    if (text.size() > 1 << 20) {
        e.error = "fichier trop grand pour un profil";
        return e;
    }
    const auto r = profile::FromJson(text, e.p);
    e.ok = r.ok;
    e.error = r.error;
    e.warnings = r.warnings;
    if (e.ok && e.p.name.empty()) e.p.name = ToUtf8(file.stem().wstring());
    // Migration automatique (format 1 de 1.0.0 / 1.0.1 -> format courant), seulement si la lecture
    // n'a rien corrige. L'original est garde une fois a cote (.v1.bak) : retour arriere possible.
    if (e.ok && r.sourceVersion < profile::kFormatVersion && r.warnings.empty()) {
        std::error_code ec;
        const fs::path bak = file.wstring() + L".v" + std::to_wstring(r.sourceVersion) + L".bak";
        if (!fs::exists(bak, ec)) fs::copy_file(file, bak, ec);
        if (!ec && WriteTextAtomic(file, profile::ToJson(e.p))) {
            e.migratedFrom = r.sourceVersion;
            Log::Get().Info("Profil « " + e.p.name + " » migre du format " + std::to_string(r.sourceVersion) +
                            " vers " + std::to_string(profile::kFormatVersion) + " (schema " + profile::kSchemaName +
                            ") ; original garde : " + ToUtf8(bak.filename().wstring()));
        }
    }
    return e;
}

std::vector<ProfileEntry> ProfileStore::List() {
    std::vector<ProfileEntry> v;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(Dir(), ec)) {
        if (!de.is_regular_file(ec) || de.path().extension() != L".json") continue;
        v.push_back(Load(de.path()));
    }
    std::sort(v.begin(), v.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
        const std::string& x = a.ok ? a.p.name : ToUtf8(a.path.filename().wstring());
        const std::string& y = b.ok ? b.p.name : ToUtf8(b.path.filename().wstring());
        return _stricmp(x.c_str(), y.c_str()) < 0;
    });
    return v;
}

bool ProfileStore::Save(const fs::path& file, const profile::Profile& p, std::string& err) {
    if (!WriteTextAtomic(file, profile::ToJson(p))) {
        err = "écriture impossible : " + ToUtf8(file.wstring());
        return false;
    }
    return true;
}

bool ProfileStore::MoveToRecycleBin(const fs::path& file, std::string& err) {
    std::wstring from = file.wstring();
    from.push_back(L'\0');  // double zero final exige par SHFileOperation
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    const int rc = SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        err = "mise à la corbeille impossible (code " + std::to_string(rc) + ")";
        return false;
    }
    return true;
}

namespace {
fs::path SessionFile() { return AppDataDir() / L"session.json"; }
}  // namespace

bool ProfileStore::LoadSession(Session& s, std::string& err) {
    std::string text;
    if (!ReadText(SessionFile(), text)) return false;  // premiere utilisation : pas d'erreur
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("working") || !j["working"].is_object()) {
        err = "session.json illisible : réglages par défaut";
        return false;
    }
    profile::Profile w;
    const auto r = profile::FromJson(j["working"].dump(), w);
    if (!r.ok) {
        err = "session.json : " + r.error;
        return false;
    }
    s.working = w;
    s.engineEnabled = j.contains("engineEnabled") && j["engineEnabled"].is_boolean() && j["engineEnabled"].get<bool>();
    if (j.contains("activeFile") && j["activeFile"].is_string()) s.activeFile = j["activeFile"].get<std::string>();
    s.checkUpdates = j.contains("checkUpdates") && j["checkUpdates"].is_boolean() && j["checkUpdates"].get<bool>();
    if (j.contains("theme") && j["theme"].is_string()) s.theme = j["theme"].get<std::string>();
    if (j.contains("uiScalePct") && j["uiScalePct"].is_number_integer())
        s.uiScalePct = std::clamp(j["uiScalePct"].get<int>(), 80, 175);
    return true;
}

bool ProfileStore::SaveSession(const Session& s) {
    nlohmann::json j;
    j["version"] = 1;
    j["engineEnabled"] = s.engineEnabled;
    j["activeFile"] = s.activeFile;
    j["checkUpdates"] = s.checkUpdates;
    j["theme"] = s.theme;
    j["uiScalePct"] = s.uiScalePct;
    j["working"] = nlohmann::json::parse(profile::ToJson(s.working));
    return WriteTextAtomic(SessionFile(), j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
}

}  // namespace et
