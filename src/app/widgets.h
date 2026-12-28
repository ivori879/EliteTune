#pragma once
// Widgets maison : badges, cartes, radar de joystick.

#include <deque>
#include <vector>

#include "core/engine.h"
#include "core/types.h"
#include "imgui.h"

namespace et::ui {

struct BadgeStyle {
    ImU32 fg, bg, border;
    bool dot = false;
    ImU32 dotColor = 0;
};

// Badge arrondi ; renvoie son rectangle (pour les infobulles via IsItemHovered).
void Badge(const char* text, const BadgeStyle& st, ImFont* font = nullptr);
ImVec2 BadgeSize(const char* text, ImFont* font = nullptr);

// Carte : toujours appeler EndCard(), meme si BeginCard renvoie false.
// title : « Titre » ou « Titre|ETIQUETTE » (etiquette alignee a droite).
bool BeginCard(const char* id, const char* title, ImVec2 size, ImGuiChildFlags extraFlags = 0);
void EndCard();

// Surtitre en petites capitales (« ELITETUNE / 01 », « BRUT · INT16 »).
void Overline(const char* text, uint32_t color);
// Bouton de selection (onglet, choix exclusif) : vert citron quand selectionne.
bool Chip(const char* label, bool selected, ImVec2 size = ImVec2(0, 0));
// Case a cocher en forme de bouton ; renvoie true si basculee.
bool ChipCheck(const char* label, bool* v);
// Curseur fin : libelle a gauche (largeur labelW), rail vert citron, valeur a droite.
// Glisser ou cliquer sur le rail ; Maj enfoncee : reglage fin. width = 0 : toute la largeur disponible.
bool ThinSlider(const char* label, float* v, float vmin, float vmax, const char* fmt, float labelW, float width = 0.f);
// Action principale (fond vert citron).
bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0));
// Calques affichables, commutables depuis la legende des cartes.
struct RadarLayers {
    bool raw = true;    // curseur et trainee bruts (cyan)
    bool out = true;    // curseur et trainee traites (vert)
    bool zones = true;  // deadzone et limite de saturation (ambre, espace d'entree)
    bool grid = false;  // grille deformee : image des cercles et rayons d'entree par le moteur
};

struct RadarInput {
    Vec2 raw;                          // position brute normalisee
    Vec2 out;                          // position traitee (si showOut)
    bool showOut = false;
    const std::deque<Vec2>* trail = nullptr;     // historique brut recent
    const std::deque<Vec2>* outTrail = nullptr;  // historique traite recent
    bool connected = false;
    const StickParams* params = nullptr;  // si non nul : zones et grille disponibles
    RadarLayers layers;

    // Diagnostic (P5)
    float zoom = 1.f;                          // agrandissement du centre (x1 a x20)
    const std::vector<Vec2>* marks = nullptr;  // points releves (croix ambre)
    bool hasMean = false;
    Vec2 mean{};                               // centre mesure (croix rouge)
    float suggestRadius = 0.f;                 // deadzone suggeree, cercle vert pointille autour de suggestCenter
    Vec2 suggestCenter{};
    const float* radii = nullptr;              // circularite : rayon maximal par secteur (0 = non couvert)
    int radiiCount = 0;
};

// Radar 2D : grille polaire 0/25/50/75/100 %, plage XInput carree en pointilles,
// curseur brut (cercle fin cyan) et sortie traitee (point plein vert).
// Avec params : deadzone interieure ombree (disque, ou croix pour Square Gate) et
// limite de saturation (cercle, ou carre pour Square Gate) en ambre.
void Radar(const char* id, float size, const RadarInput& in);

}  // namespace et::ui
