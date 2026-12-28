// Outil de developpement : manette Xbox 360 virtuelle (ViGEmBus) qui joue des mouvements
// de sticks reproductibles, pour tester EliteTune sans manette physique.
// EliteTune la detecte comme une manette generique (VID 045E / PID 028E), pas comme une Elite.
//
//   EliteTuneFakePad.exe [secondes] [motif]
//   motifs : circle (defaut) - cercle complet au bord, puis spirale lente
//            sweep           - balayage lent de la deadzone vers le bord, sur 8 angles
//            still           - repos avec un leger drift simule (bruit +-1 %)
//            hold            - positions fixes : gauche (0.5, 0.5), droit (0.3, -0.8)
//            flick           - pousse au bord puis lache, repos legerement different a chaque fois

#include <windows.h>
#include <timeapi.h>

#include <ViGEm/Client.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
SHORT Axis(double v) {
    v = v < -1 ? -1 : (v > 1 ? 1 : v);
    return static_cast<SHORT>(v >= 0 ? std::lround(v * 32767) : std::lround(v * 32768));
}
}  // namespace

int main(int argc, char** argv) {
    const double duration = argc > 1 ? std::atof(argv[1]) : 60.0;
    const char* pattern = argc > 2 ? argv[2] : "circle";

    PVIGEM_CLIENT client = vigem_alloc();
    if (!client || !VIGEM_SUCCESS(vigem_connect(client))) {
        std::printf("ViGEmBus indisponible.\n");
        return 1;
    }
    PVIGEM_TARGET pad = vigem_target_x360_alloc();
    if (!VIGEM_SUCCESS(vigem_target_add(client, pad))) {
        std::printf("Impossible de creer la manette virtuelle.\n");
        return 1;
    }
    std::printf("Fausse manette active (%s, %.0f s).\n", pattern, duration);

    constexpr double kPi = 3.14159265358979;
    const ULONGLONG t0 = GetTickCount64();
    timeBeginPeriod(1);
    for (;;) {
        const double t = (GetTickCount64() - t0) / 1000.0;
        if (t >= duration) break;
        XUSB_REPORT r{};
        double lx = 0, ly = 0, rx = 0, ry = 0;
        if (std::strcmp(pattern, "sweep") == 0) {
            const double a = std::floor(t / 2.0) * kPi / 4;  // 8 angles, 2 s chacun
            const double m = std::fmod(t, 2.0) / 2.0;        // 0 -> 100 %
            lx = m * std::cos(a);
            ly = m * std::sin(a);
            rx = m * std::cos(-a);
            ry = m * std::sin(-a);
        } else if (std::strcmp(pattern, "hold") == 0) {
            lx = 0.5;  // positions fixes, pour comparer la sortie traitee au calcul attendu
            ly = 0.5;
            rx = 0.3;
            ry = -0.8;
        } else if (std::strcmp(pattern, "still") == 0) {
            lx = 0.03 + 0.01 * std::sin(t * 37);
            ly = -0.02 + 0.01 * std::cos(t * 23);
            rx = 0.01 * std::sin(t * 11);
            ry = 0.015;
        } else if (std::strcmp(pattern, "flick") == 0) {
            // Lachers : 0,5 s au bord dans une direction qui change, puis 1 s au repos
            // sur une position legerement differente a chaque fois (frottement simule).
            const int k = static_cast<int>(t / 1.5);
            const bool pushed = std::fmod(t, 1.5) < 0.5;
            const double a = k * 2.4;
            if (pushed) {
                lx = std::cos(a);
                ly = std::sin(a);
            } else {
                lx = 0.01 + 0.02 * std::cos(k * 1.7) + 0.002 * std::sin(t * 41);
                ly = -0.01 + 0.02 * std::sin(k * 2.9);
            }
            rx = lx;
            ry = ly;
        } else {
            const double a = t * 1.6;
            const double m = std::fmod(t, 12.0) < 6.0 ? 1.0 : std::fmod(t, 6.0) / 6.0;  // bord, puis spirale
            lx = m * std::cos(a);
            ly = m * std::sin(a);
            rx = 0.8 * std::sin(a * 0.7);
            ry = 0.8 * std::sin(a * 1.4);  // huit
        }
        r.sThumbLX = Axis(lx);
        r.sThumbLY = Axis(ly);
        r.sThumbRX = Axis(rx);
        r.sThumbRY = Axis(ry);
        r.bRightTrigger = static_cast<BYTE>(127 + 127 * std::sin(t));
        vigem_target_x360_update(client, pad, r);
        Sleep(4);  // ~250 Hz
    }
    timeEndPeriod(1);
    vigem_target_remove(client, pad);
    vigem_target_free(pad);
    vigem_disconnect(client);
    vigem_free(client);
    std::printf("Fausse manette retiree.\n");
    return 0;
}
