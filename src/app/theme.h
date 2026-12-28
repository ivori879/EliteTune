#pragma once
// Themes (sombre, clair, noir profond, systeme), polices et style.
// Les couleurs pal:: sont des variables : SetTheme() les remplit, puis ApplyStyle() les pousse dans
// ImGui / ImPlot. Tout le code de dessin lit pal:: a chaque image : un changement de theme est
// visible a l'image suivante, sans redemarrage.

#include <cstdint>

#include "imgui.h"

namespace et::ui {

constexpr ImU32 Hex(uint32_t rgb, uint8_t a = 255) {
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, a);
}
inline ImVec4 HexV4(uint32_t rgb, float a = 1.f) {
    return ImVec4(((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a);
}

enum class ThemeId : int { Dark = 0, Light = 1, Black = 2, System = 3 };
const char* ThemeName(ThemeId t);
const char* ThemeKey(ThemeId t);          // cle de session : "dark", "light", "black", "system"
ThemeId ThemeFromKey(const char* key);    // inconnu : Dark
bool SystemPrefersLight();                // reglage Windows « mode des applications »

namespace pal {
// Surfaces
inline uint32_t Bg = 0x0E0E10;         // fond principal
inline uint32_t Side = 0x131316;       // barre laterale et en-tete
inline uint32_t Panel = 0x17171B;      // cartes
inline uint32_t PanelHi = 0x1D1D22;    // carte survolee, en-tete de tableau
inline uint32_t Deep = 0x101013;       // fond des graphiques et radars
inline uint32_t Control = 0x222228;    // boutons, champs
inline uint32_t ControlHover = 0x2A2A31;
inline uint32_t ControlActive = 0x33333B;
inline uint32_t Border = 0x26262C;
inline uint32_t BorderStrong = 0x34343C;
inline uint32_t Grid = 0x303037;
inline uint32_t RadarRing = 0x4A4A52;  // anneaux du petit radar decoratif
inline uint32_t RadarAxis = 0x3A3A42;
// Texte
inline uint32_t Text = 0xF4F4F5;
inline uint32_t TextStrong = 0xE4E4E7;  // valeurs secondaires lisibles
inline uint32_t TextDim = 0xA1A1AA;
inline uint32_t TextFaint = 0x71717A;
// Accents (ajustes par theme pour garder le contraste)
inline uint32_t Green = 0xA3E635;      // sortie traitee, connecte, validation (accent)
inline uint32_t GreenHover = 0xB8F25C;
inline uint32_t GreenActive = 0x8CCB2A;
inline uint32_t OnAccent = 0x101012;   // texte sur fond accent
inline uint32_t Cyan = 0x38BDF8;       // entree brute, stick gauche
inline uint32_t Indigo = 0xA5B4FC;     // stick droit (courbes temporelles)
inline uint32_t Amber = 0xFBBF24;      // drift, avertissement, mode logiciel
inline uint32_t Red = 0xF87171;        // saturation, erreur
inline uint32_t RedActive = 0xDC2626;
inline uint32_t BtnA = 0x4ADE80, BtnB = 0xF87171, BtnX = 0x60A5FA, BtnY = 0xFACC15;  // boutons de face
inline bool IsLight = false;
}  // namespace pal

// Remplit pal:: pour le theme (System : selon Windows). Appeler ApplyStyle() ensuite.
void SetTheme(ThemeId t);
ThemeId CurrentTheme();          // theme choisi (System inclus)
bool CurrentIsLight();           // theme effectivement affiche

struct Fonts {
    ImFont* ui = nullptr;
    ImFont* uiBold = nullptr;
    ImFont* mono = nullptr;     // TOUTES les valeurs numeriques en direct
    ImFont* monoBig = nullptr;
    ImFont* title = nullptr;      // titre de page
    ImFont* cardTitle = nullptr;  // titre de carte
    ImFont* caps = nullptr;       // surtitres en capitales
};
extern Fonts g_fonts;

// Construit l'atlas (FreeType, hinting leger). Peut etre rappele : l'atlas est vide d'abord ;
// le moteur de rendu doit alors recreer sa texture (ImGui_ImplDX11_InvalidateDeviceObjects).
void LoadFonts(float scale);
// Metriques (a l'echelle) + couleurs du theme courant. Repart du style par defaut a chaque appel.
void ApplyStyle(float scale);
// Echelle appliquee par le dernier ApplyStyle (DPI x taille choisie). Pour les dessins a la main.
float UiScale();

}  // namespace et::ui
