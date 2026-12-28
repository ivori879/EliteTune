#pragma once
// Types de base du coeur. Aucune dependance Windows : ce dossier doit rester
// compilable et testable seul (portabilite du moteur, autres manettes plus tard).

#include <cmath>
#include <cstdint>

namespace et {

// Masques de boutons. Volontairement identiques a la disposition XInput
// (XINPUT_GAMEPAD_*) pour une conversion sans cout ; d'autres sources
// (HID Bluetooth, GameInput) devront s'y convertir.
namespace btn {
inline constexpr uint16_t DpadUp = 0x0001;
inline constexpr uint16_t DpadDown = 0x0002;
inline constexpr uint16_t DpadLeft = 0x0004;
inline constexpr uint16_t DpadRight = 0x0008;
inline constexpr uint16_t Menu = 0x0010;  // "Start"
inline constexpr uint16_t View = 0x0020;  // "Back"
inline constexpr uint16_t LS = 0x0040;
inline constexpr uint16_t RS = 0x0080;
inline constexpr uint16_t LB = 0x0100;
inline constexpr uint16_t RB = 0x0200;
inline constexpr uint16_t A = 0x1000;
inline constexpr uint16_t B = 0x2000;
inline constexpr uint16_t X = 0x4000;
inline constexpr uint16_t Y = 0x8000;
}  // namespace btn

// Etat brut tel que lu sur la source, avant tout traitement.
// Convention : Y positif = haut (convention XInput).
struct RawState {
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    uint8_t lt = 0, rt = 0;
    uint16_t buttons = 0;
    uint32_t packet = 0;  // compteur de changement d'etat fourni par la source
    int64_t qpc = 0;      // horodatage (ticks QueryPerformanceCounter)
};

struct Vec2 {
    float x = 0.f, y = 0.f;
};

// int16 -> [-1, 1] sans asymetrie : -32768 -> -1, +32767 -> +1.
inline float NormalizeAxis(int16_t v) {
    return v >= 0 ? static_cast<float>(v) / 32767.0f : static_cast<float>(v) / 32768.0f;
}

inline Vec2 NormalizeStick(int16_t x, int16_t y) { return {NormalizeAxis(x), NormalizeAxis(y)}; }

inline float Magnitude(Vec2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

// Angle en degres dans [0, 360), 0 = droite, sens trigonometrique.
inline float AngleDeg(Vec2 v) {
    if (v.x == 0.f && v.y == 0.f) return 0.f;
    float a = std::atan2(v.y, v.x) * 57.29577951308232f;
    return a < 0.f ? a + 360.f : a;
}

}  // namespace et
