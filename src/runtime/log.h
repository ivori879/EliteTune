#pragma once
// Journal en memoire (thread-safe), exportable en fichier texte.
// Ne jamais appeler en boucle depuis le thread temps reel : seulement sur
// evenements (connexion, deconnexion, erreur).

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace et {

enum class LogLevel { Info, Warn, Error };

struct LogEntry {
    double t;  // secondes depuis le lancement
    LogLevel level;
    std::string msg;
};

class Log {
public:
    static Log& Get();
    void Add(LogLevel lvl, std::string msg);
    void Info(std::string m) { Add(LogLevel::Info, std::move(m)); }
    void Warn(std::string m) { Add(LogLevel::Warn, std::move(m)); }
    void Error(std::string m) { Add(LogLevel::Error, std::move(m)); }

    std::vector<LogEntry> Snapshot() const;
    size_t Generation() const;
    // Ecrit le journal ; renvoie le chemin ecrit (vide si echec).
    std::filesystem::path ExportToDir(const std::filesystem::path& dir) const;

private:
    Log();
    static constexpr size_t kMax = 2000;
    mutable std::mutex m_;
    std::vector<LogEntry> entries_;
    size_t generation_ = 0;
    double t0_ = 0;
};

const char* LogLevelName(LogLevel l);

}  // namespace et
