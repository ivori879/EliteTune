#pragma once
// Stockage des profils (P6) : un fichier JSON par profil dans %LOCALAPPDATA%\EliteTune\profiles,
// et une session (reglages en cours) dans %LOCALAPPDATA%\EliteTune\session.json, sauvegardee
// automatiquement : rien n'est perdu a la fermeture. Ecritures atomiques (fichier temporaire
// puis remplacement). Suppression = corbeille Windows (recuperable).

#include <filesystem>
#include <string>
#include <vector>

#include "core/profile.h"

namespace et {

struct ProfileEntry {
    std::filesystem::path path;
    profile::Profile p;
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    int migratedFrom = 0;  // format d'origine si le fichier vient d'etre migre (0 : aucune migration)
};

struct Session {
    bool engineEnabled = false;
    bool checkUpdates = false;  // verifier les mises a jour au demarrage (desactive par defaut)
    std::string theme = "dark";  // apparence : dark, light, black, system
    int uiScalePct = 100;        // echelle de l'interface, en % de l'echelle Windows (80 a 175)
    std::string activeFile;  // nom du fichier du profil charge (vide : aucun)
    profile::Profile working;
};

class ProfileStore {
public:
    static std::filesystem::path Dir();  // cree si besoin
    static std::filesystem::path PathFor(const std::string& profileName);

    static std::vector<ProfileEntry> List();  // tries par nom, fichiers illisibles inclus (ok = false)
    static ProfileEntry Load(const std::filesystem::path& file);
    static bool Save(const std::filesystem::path& file, const profile::Profile& p, std::string& err);
    static bool MoveToRecycleBin(const std::filesystem::path& file, std::string& err);

    static bool ReadText(const std::filesystem::path& file, std::string& out);
    static bool WriteTextAtomic(const std::filesystem::path& file, const std::string& text);

    static bool LoadSession(Session& s, std::string& err);
    static bool SaveSession(const Session& s);
};

}  // namespace et
