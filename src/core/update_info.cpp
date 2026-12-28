#include "core/update_info.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include <nlohmann/json.hpp>

namespace et::update {

namespace {
bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}
std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool StartsWith(const std::string& s, const std::string& p) { return s.rfind(p, 0) == 0; }
bool EndsWith(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
std::string Str(const nlohmann::json& j, const char* key) {
    return j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string();
}
}  // namespace

std::optional<Version> ParseVersion(const std::string& text) {
    std::string s = text;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    const size_t cut = s.find_first_of("-+ ");
    if (cut != std::string::npos) s.resize(cut);
    int part[3] = {0, 0, 0};
    int n = 0;
    size_t i = 0;
    while (n < 3) {
        if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return std::nullopt;
        long v = 0;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
            v = v * 10 + (s[i] - '0');
            if (v > 99999) return std::nullopt;
            ++i;
        }
        part[n++] = static_cast<int>(v);
        if (i == s.size()) break;
        if (s[i] != '.') return std::nullopt;
        ++i;
    }
    if (i != s.size() || n < 2) return std::nullopt;
    return Version{part[0], part[1], part[2]};
}

int Compare(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

std::string ToString(const Version& v) {
    char b[48];
    std::snprintf(b, sizeof(b), "%d.%d.%d", v.major, v.minor, v.patch);
    return b;
}

bool ValidRepo(const std::string& repo) {
    const size_t slash = repo.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= repo.size()) return false;
    if (repo.find('/', slash + 1) != std::string::npos || repo.size() > 140) return false;
    for (char c : repo) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (!(std::isalnum(u) || c == '-' || c == '_' || c == '.' || c == '/')) return false;
    }
    return repo.find("..") == std::string::npos;
}

std::optional<std::string> ParseShaFile(const std::string& text) {
    size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (text.size() >= i + 3 && static_cast<unsigned char>(text[i]) == 0xEF) i += 3;  // BOM UTF-8
    size_t j = i;
    while (j < text.size() && std::isxdigit(static_cast<unsigned char>(text[j]))) ++j;
    const std::string h = text.substr(i, j - i);
    if (!IsHex64(h)) return std::nullopt;
    if (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j]))) return std::nullopt;
    return Lower(h);
}

ParseResult ParseLatestRelease(const std::string& json, const std::string& repo) {
    ParseResult r;
    if (!ValidRepo(repo)) {
        r.error = "Dépôt de mise à jour invalide.";
        return r;
    }
    const nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        r.error = "Réponse de GitHub illisible.";
        return r;
    }
    if ((j.contains("draft") && j["draft"].is_boolean() && j["draft"].get<bool>()) ||
        (j.contains("prerelease") && j["prerelease"].is_boolean() && j["prerelease"].get<bool>())) {
        r.error = "La dernière publication est un brouillon ou une pré-version : ignorée.";
        return r;
    }
    ReleaseInfo& in = r.info;
    in.tag = Str(j, "tag_name");
    const auto v = ParseVersion(in.tag);
    if (!v) {
        r.error = "Numéro de version illisible dans la publication (« " + in.tag.substr(0, 40) + " »).";
        return r;
    }
    in.version = *v;
    in.name = Str(j, "name");
    in.notes = Str(j, "body");
    if (in.notes.size() > 8000) in.notes = in.notes.substr(0, 8000) + "\n…";
    in.pageUrl = Str(j, "html_url");
    if (!StartsWith(in.pageUrl, "https://github.com/")) in.pageUrl.clear();

    if (!j.contains("assets") || !j["assets"].is_array()) {
        r.error = "La publication ne contient aucun fichier.";
        return r;
    }
    const std::string prefix = "https://github.com/" + Lower(repo) + "/releases/download/";
    const nlohmann::json* setup = nullptr;
    for (const auto& a : j["assets"]) {
        if (!a.is_object()) continue;
        const std::string n = Lower(Str(a, "name"));
        if (StartsWith(n, "elitetune-") && EndsWith(n, "-setup.exe")) {
            setup = &a;
            break;
        }
    }
    if (!setup) {
        r.error = "La publication ne contient pas d'installeur EliteTune-…-Setup.exe.";
        return r;
    }
    in.assetName = Str(*setup, "name");
    in.assetUrl = Str(*setup, "browser_download_url");
    if (!StartsWith(Lower(in.assetUrl), prefix)) {
        r.error = "Lien de téléchargement inattendu (hors du dépôt configuré) : refusé.";
        return r;
    }
    if ((*setup).contains("size") && (*setup)["size"].is_number_unsigned())
        in.assetSize = (*setup)["size"].get<uint64_t>();
    if (in.assetSize == 0 || in.assetSize > 200ull * 1024 * 1024) {
        r.error = "Taille de l'installeur absente ou anormale.";
        return r;
    }
    // Empreinte : champ « digest » de GitHub, sinon fichier .sha256 publie a cote.
    const std::string digest = Lower(Str(*setup, "digest"));
    if (StartsWith(digest, "sha256:") && IsHex64(digest.substr(7))) in.sha256 = digest.substr(7);
    if (in.sha256.empty()) {
        const std::string want = Lower(in.assetName) + ".sha256";
        for (const auto& a : j["assets"]) {
            if (!a.is_object() || Lower(Str(a, "name")) != want) continue;
            const std::string u = Str(a, "browser_download_url");
            if (StartsWith(Lower(u), prefix)) in.shaAssetUrl = u;
        }
    }
    if (in.sha256.empty() && in.shaAssetUrl.empty()) {
        r.error = "Aucune empreinte SHA-256 publiée pour l'installeur : installation refusée.";
        return r;
    }
    r.ok = true;
    return r;
}

}  // namespace et::update
