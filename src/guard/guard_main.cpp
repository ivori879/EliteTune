// EliteTuneGuard.exe : garde-fou et sonde.
//
//   --watch <pid>   attend la fin du processus EliteTune (normale ou plantage),
//                   puis restaure HidHide si un etat de masquage subsiste.
//   --restore       restaure immediatement (meme logique).
//   --probe         affiche les slots XInput visibles par CE processus. Le
//                   garde-fou n'est pas autorise dans HidHide : il voit donc
//                   exactement ce que voit un jeu.
//
// Ne lit/ecrit rien d'autre que l'etat de restauration d'EliteTune.

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <string>

#include "device/xinput_source.h"
#include "output/cloak_session.h"
#include "output/hidhide_cli.h"
#include "output/process_util.h"

namespace {

void GuardLog(const std::string& msg) {
    std::ofstream f(et::AppDataDir() / L"guard.log", std::ios::app | std::ios::binary);
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &now);
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
    f << ts << "  " << msg << "\n";
}

int RestoreIfNeeded(const char* reason) {
    const auto s = et::cloak::Load();
    if (!s) return 0;  // rien a restaurer (arret propre)
    const auto exe = et::HidHideCli::Locate();
    if (!exe) {
        GuardLog(std::string(reason) + " : état présent mais HidHideCLI introuvable");
        return 2;
    }
    std::string log;
    const bool ok = et::cloak::Restore(et::HidHideCli(*exe), *s, log);
    if (ok) et::cloak::Clear();
    GuardLog(std::string(reason) + (ok ? " : HidHide restauré" : " : restauration partielle - " + log));
    return ok ? 0 : 3;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring cmd = argc >= 2 ? argv[1] : L"";

    if (cmd == L"--probe") {
        for (const auto& p : et::ProbeXInputSlots()) {
            if (p.vidPidKnown)
                std::printf("slot=%d vid=%04X pid=%04X\n", p.slot, p.vid, p.pid);
            else
                std::printf("slot=%d vid=? pid=?\n", p.slot);
        }
        std::printf("end\n");
        return 0;
    }

    if (cmd == L"--watch" && argc >= 3) {
        const DWORD pid = static_cast<DWORD>(wcstoul(argv[2], nullptr, 10));
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (h) {
            WaitForSingleObject(h, INFINITE);
            CloseHandle(h);
        }
        return RestoreIfNeeded("Fin d'EliteTune détectée");
    }

    if (cmd == L"--restore") return RestoreIfNeeded("Restauration manuelle");

    std::printf("Usage : EliteTuneGuard --watch <pid> | --restore | --probe\n");
    return 1;
}
