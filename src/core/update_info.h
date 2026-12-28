#pragma once
// Mises a jour : comparaison de versions et lecture de la reponse de l'API GitHub
// « releases/latest ». Pur (aucun acces reseau, aucune dependance Windows) : teste.

#include <cstdint>
#include <optional>
#include <string>

namespace et::update {

struct Version {
    int major = 0, minor = 0, patch = 0;
};

// « 1.2.3 », « v1.2.3 », « 1.2 » (patch = 0). Suffixe apres « - » ou « + » ignore.
// nullopt si le texte n'est pas une version.
std::optional<Version> ParseVersion(const std::string& text);
int Compare(const Version& a, const Version& b);  // <0, 0, >0
std::string ToString(const Version& v);

struct ReleaseInfo {
    Version version;
    std::string tag;          // « v1.0.1 »
    std::string name;         // titre de la release
    std::string notes;        // corps (Markdown brut)
    std::string pageUrl;      // page web de la release
    std::string assetName;    // EliteTune-1.0.1-Setup.exe
    std::string assetUrl;     // https://github.com/<depot>/releases/download/...
    uint64_t assetSize = 0;
    std::string sha256;       // 64 caracteres hexadecimaux minuscules, si GitHub le fournit (« digest »)
    std::string shaAssetUrl;  // sinon : fichier « <assetName>.sha256 » publie a cote
};

struct ParseResult {
    bool ok = false;
    std::string error;  // en francais, affichable
    ReleaseInfo info;
};

// repo = « compte/nom ». Refuse : brouillon, pre-version, tag illisible, pas d'installeur
// « EliteTune-*-Setup.exe », URL de telechargement hors de github.com/<repo>/releases/download/,
// et absence d'empreinte (ni digest, ni fichier .sha256).
ParseResult ParseLatestRelease(const std::string& json, const std::string& repo);

// Premier mot de 64 caracteres hexadecimaux d'un fichier .sha256 (format « sha256sum » accepte).
std::optional<std::string> ParseShaFile(const std::string& text);

// Dépôt « compte/nom » plausible (lettres, chiffres, « - », « _ », « . »).
bool ValidRepo(const std::string& repo);

}  // namespace et::update
