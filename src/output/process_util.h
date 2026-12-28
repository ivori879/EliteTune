#pragma once
// Lancement d'un processus avec capture de sa sortie (sans fenetre), et
// petits utilitaires systeme. Jamais depuis le thread temps reel.

#include <cstdint>
#include <filesystem>
#include <string>

namespace et {

struct ProcResult {
    bool started = false;
    bool timedOut = false;
    bool elevationRequired = false;  // ERROR_ELEVATION_REQUIRED (740)
    uint32_t exitCode = 0;
    std::string out;                 // stdout + stderr, converti en UTF-8
};

ProcResult RunCapture(const std::filesystem::path& exe, const std::wstring& args, uint32_t timeoutMs = 8000);

std::string ToUtf8(const std::wstring& w);
std::wstring FromUtf8(const std::string& s);

std::filesystem::path ExeDir();
std::filesystem::path ExePath();
std::filesystem::path AppDataDir();  // %LOCALAPPDATA%\EliteTune (cree si besoin)
bool IsProcessElevated();
bool IsServiceInstalled(const wchar_t* name);

}  // namespace et
