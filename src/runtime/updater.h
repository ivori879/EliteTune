#pragma once
// Mises a jour depuis GitHub Releases (HTTPS uniquement, WinHTTP).
//  1. Check : GET api.github.com/repos/<depot>/releases/latest, compare a la version courante.
//  2. Download : telecharge l'installeur dans %LOCALAPPDATA%\EliteTune\updates, verifie taille et
//     SHA-256 (empreinte publiee par GitHub ou fichier .sha256). Un fichier non conforme est supprime.
//  3. L'installation est lancee par main.cpp APRES la fermeture complete d'EliteTune (HidHide
//     restaure, sortie retiree) : voir RunInstaller.
// Tout se fait sur un thread a part : l'interface ne bloque jamais. Rien n'est envoye a GitHub
// hormis la requete elle-meme (en-tete User-Agent « EliteTune-Updater/<version> »).

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

#include "core/update_info.h"

namespace et {

enum class UpdateState { NotConfigured, Idle, Checking, UpToDate, Available, Downloading, Ready, Error };

struct UpdateStatus {
    UpdateState state = UpdateState::Idle;
    std::string message;          // erreur ou precision, en francais
    update::ReleaseInfo release;  // valide a partir de Available
    uint64_t received = 0, total = 0;
    std::filesystem::path installer;  // valide en Ready
    bool checkedOnce = false;
};

class Updater {
public:
    Updater(std::string repo, update::Version current);
    ~Updater();  // annule et attend le thread
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    void CheckAsync();     // sans effet si une operation est en cours
    void DownloadAsync();  // depuis Available
    UpdateStatus Status() const;
    const std::string& Repo() const { return repo_; }
    const update::Version& Current() const { return current_; }
    bool Busy() const;

    // Lance l'installeur en mode silencieux (fenetre de progression visible) et demande a
    // l'installeur de relancer EliteTune a la fin. A appeler une fois l'application fermee.
    static bool RunInstaller(const std::filesystem::path& installer, std::string& err);
    static std::filesystem::path DownloadDir();
    static void CleanupOldDownloads();  // supprime les installeurs telecharges restants

private:
    void Start(void (Updater::*job)());
    void DoCheck();
    void DoDownload();
    void Set(UpdateState s, const std::string& msg);

    std::string repo_;
    update::Version current_;
    mutable std::mutex mu_;
    UpdateStatus st_;
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> busy_{false};
};

}  // namespace et
