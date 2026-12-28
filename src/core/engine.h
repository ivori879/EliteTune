#pragma once
// Moteur de traitement des sticks (P2). Sans allocation, sans Windows.
// ProcessStick / Process : purs, sans etat (la meme entree donne toujours la meme sortie).
// ProcessFiltered (1.0.2) : ajoute le filtre RC, dont l'etat vit dans EngineState (un seul
// proprietaire : le thread temps reel, ou une copie locale pour l'apercu).
//
// Ordre du pipeline d'un stick (1.0.2) :
//   brut -> Pure Raw ? (sortie = brut, bit pour bit, rien d'autre)
//        -> Raw + Courbe + RC ? brut -> [RC si rawStage avant] -> courbe exposant -> [RC si apres]
//           (ni centre, ni deadzone, ni gate, ni courbe a points)
//        -> centre -> deadzone interieure / exterieure (remise a l'echelle)
//        -> [filtre RC si « avant courbe »]
//        -> courbe -> anti-deadzone -> gate (Round Diagonal : disque -> carre)
//        -> [filtre RC si « apres courbe », defaut] -> bornes [-1,1] -> int16
// Anti-deadzone et gate restent APRES la courbe, comme en 1.0.0 / 1.0.1 : un profil ancien
// donne exactement la meme sortie.
// Aucune macro, aucun anti-recul, aucune aide a la visee : seulement une
// transformation geometrique de la position instantanee de chaque stick.
// Specification : docs/gates.md.

#include <array>
#include <cstdint>

#include "core/types.h"

namespace et {

enum class Gate : uint8_t { Radial = 0, Square = 1, RoundDiagonal = 2 };
const char* GateName(Gate g);

// Courbe de reponse C : [0,1] -> [0,1], interpolation cubique monotone (Fritsch-Carlson)
// entre des points de controle. Monotone par construction : pas d'oscillation entre les points.
struct Curve {
    static constexpr int kMaxPoints = 12;
    int count = 2;
    std::array<Vec2, kMaxPoints> pts{{{0.f, 0.f}, {1.f, 1.f}}};
    std::array<float, kMaxPoints> tangents{{1.f, 1.f}};  // calculees par Prepare()

    // Trie, borne et nettoie les points (C(0) = 0, x strictement croissants, y croissants),
    // puis calcule les tangentes. A appeler apres toute modification des points.
    void Prepare();
    float Eval(float x) const;
    bool IsIdentity() const;

    static Curve Linear();
    // Preset a 3 points : (0,0), (0.5, mid), (1,1). mid < 0.5 = plus fin au centre.
    static Curve ThreePoint(float mid);
};

// Filtre passe-bas RC du premier ordre : y += a * (x - y), a = 1 - exp(-dt / tau),
// tau = 1 / (2 pi fc). Lisse le micro-jitter ; ajoute un retard (voir RcInfo).
enum class RcStage : uint8_t { PreCurve = 0, PostCurve = 1 };
const char* RcStageName(RcStage s);

struct RcFilterParams {
    static constexpr float kMinHz = 10.f, kMaxHz = 250.f, kDefaultHz = 60.f;
    bool enabled = false;
    float cutoffHz = kDefaultHz;
    RcStage stage = RcStage::PostCurve;
    void Sanitize();
};

// Grandeurs theoriques du filtre, pour l'affichage.
struct RcInfo {
    double tauMs;         // constante de temps : retard d'un mouvement lent (63 % d'un echelon)
    double settle95Ms;    // 3 tau : 95 % d'un echelon
    double delayAtFcMs;   // retard a la frequence de coupure (dephasage -45 deg) = 1 / (8 fc)
};
RcInfo ComputeRcInfo(float cutoffHz);

struct StickParams {
    bool pureRaw = false;      // sortie = entree brute, aucun autre reglage applique
    // Avec pureRaw : mode « Raw + Traitement » (1.0.3 : « Pure Raw + RC ») : brut -> courbe exposant
    // -> [filtre RC] -> sortie. Ni centre, ni deadzone, ni anti-deadzone, ni gate, ni courbe a points :
    // le jeu garde ses propres reglages. (Nom JSON historique : pure_raw_rc.)
    bool rawRc = false;
    RcFilterParams rc;
    // 1.0.4 : courbe exposant c dans [-1, 1], 0 = lineaire (voir ApplyExpo). Appliquee apres la courbe
    // a points (mode Traitement) ou seule sur le brut (mode Raw + Traitement).
    float expo = 0.f;
    // 1.0.5 : place du filtre RC en mode Raw + Courbe + RC (separee de rc.stage du mode Traitement).
    // Avant courbe par defaut : le bruit est lisse AVANT que la courbe concave ne l'amplifie.
    RcStage rawStage = RcStage::PreCurve;

    // Raw + Traitement reellement en service (courbe exposant non nulle ou filtre coche).
    bool RawModeActive() const { return pureRaw && rawRc && (rc.enabled || expo != 0.f); }
    bool PureRawRcActive() const { return RawModeActive(); }  // nom 1.0.3
    // Bypass complet : sortie = entree, bit pour bit.
    bool Bypassed() const { return pureRaw && !RawModeActive(); }
    Gate gate = Gate::Radial;
    float inner = 0.f;         // deadzone interieure, fraction du rayon [0, 0.9]
    float outer = 0.f;         // deadzone exterieure (zone de saturation au bord) [0, 0.5]
    float antiDeadzone = 0.f;  // sortie minimale hors deadzone [0, 0.9]
    Vec2 center{};             // correction de centre (calibration P5), soustraite en premier
    Curve curve = Curve::Linear();

    // Ramene tous les champs dans des plages valides (appele avant chaque utilisation).
    void Sanitize();
    bool IsNeutral() const;  // ne modifie rien (identite) ?
};

// Gachette : course 0..255 -> 0..255. Memes notions que pour les sticks, sur un seul axe.
// Ne modifie que la course rapportee a Windows : les crans materiels (trigger locks) de
// l'Elite agissent avant, dans la manette, et restent prioritaires.
struct TriggerParams {
    float inner = 0.f;         // debut de course ignore [0, 0.9]
    float outer = 0.f;         // fin de course deja a 100 % [0, 0.5]
    float antiDeadzone = 0.f;  // sortie minimale des la deadzone franchie [0, 0.9]
    Curve curve = Curve::Linear();

    void Sanitize();
    bool IsNeutral() const;
};

struct EngineConfig {
    bool enabled = false;  // false : sortie = brut, bit pour bit
    StickParams left, right;
    TriggerParams lt, rt;
    void Sanitize();
};

// Stick seul, en coordonnees normalisees [-1,1]^2. Sortie toujours finie et bornee.
Vec2 ProcessStick(Vec2 in, const StickParams& p);

// Gachette seule. Reglages neutres => valeur inchangee (exact pour les 256 valeurs).
uint8_t ProcessTrigger(uint8_t v, const TriggerParams& p);
// Meme calcul en [0,1] (affichage, courbe).
float ProcessTriggerNorm(float x, const TriggerParams& p);

// Etat complet : sticks et gachettes transformes ; boutons, compteur et horodatage passent
// tels quels. cfg doit avoir ete Sanitize().
RawState Process(const RawState& in, const EngineConfig& cfg);

// Courbe exposant (1.0.4), sur une amplitude x dans [0, 1] : y = x^p.
//   c == 0 : p = 1 (lineaire, y = x exactement).
//   c < 0  : concave, p = 1 / (1 + 2|c|) dans [1/3, 1[ : amplifie le centre (x = 0,1 -> y > 0,1).
//   c > 0  : convexe, p = 1 + 2c dans ]1, 3] : adoucit le centre (x = 0,1 -> y < 0,1).
// Toujours y(0) = 0, y(1) = 1, croissante.
inline constexpr float kExpoMin = -1.f, kExpoMax = 1.f;
double ExpoPower(float c);
float ApplyExpo(float x, float c);
// Mode Raw + Traitement, sans filtre : courbe exposant sur la norme du brut, angle conserve.
// Au-dela du cercle unite (coins du carre brut), sortie = brut (pas de compression des coins).
Vec2 RawShaped(Vec2 in, const StickParams& p);

// Etapes separees du pipeline (utilisees par le filtre « avant courbe ») :
// StickDeadzoned : centre + deadzone, resultat dans le disque (ou le carre pour Square) unite ;
// StickShaped : courbe + anti-deadzone + gate. Une composante exactement nulle = dans la deadzone.
// Pour tout v : StickShaped(StickDeadzoned(v)) == ProcessStick(v) a ~1e-6 pres.
Vec2 StickDeadzoned(Vec2 in, const StickParams& p);
Vec2 StickShaped(Vec2 u, const StickParams& p);

// Etat du filtre RC d'un stick : derniere sortie filtree, dans l'espace de l'etape choisie.
struct RcState {
    Vec2 y{};
    bool primed = false;   // false : la prochaine entree est recopiee telle quelle (pas de rampe)
    RcStage stage = RcStage::PostCurve;
    bool rawSpace = false;  // etat amorce en mode Pure Raw + RC (espace du brut)
    void Reset() { primed = false; y = {}; }
};

struct EngineState {
    RcState left, right;
    void Reset() {
        left.Reset();
        right.Reset();
    }
};

inline constexpr double kRcMaxDt = 0.05;     // dt borne a 50 ms (gel, pause, debogueur)
inline constexpr float kRcSettleEps = 1e-5f;  // ecart sous lequel le filtre rejoint la cible
inline constexpr float kRcSnapEps = 1e-3f;    // « avant courbe » : retour franc en deadzone

// Un pas du filtre : dt en secondes (mesure par la boucle). dt <= 0 : pas d'avance.
// settled (facultatif) : true si y a rejoint la cible.
Vec2 RcStep(RcState& s, Vec2 target, float cutoffHz, double dt, bool* settled = nullptr);

// Stick avec Pure Raw et filtre RC. settling : mis a true si le filtre n'a pas fini de
// converger (la boucle doit continuer a appeler, meme sans nouveau paquet).
Vec2 ProcessStickFiltered(Vec2 in, const StickParams& p, RcState& s, double dt, bool* settling = nullptr);

// Etat complet, avec Pure Raw et filtre RC. cfg.enabled == false : brut bit pour bit, etat remis
// a zero. Sticks en Pure Raw : int16 recopies tels quels.
RawState ProcessFiltered(const RawState& in, const EngineConfig& cfg, EngineState& st, double dt,
                         bool* settling = nullptr);

// [-1,1] -> int16, inverse exact de NormalizeAxis pour toute valeur int16.
int16_t DenormalizeAxis(float v);

// Disque unite -> carre unite (mapping elliptique de Fong), utilise par Round Diagonal.
Vec2 DiscToSquare(Vec2 u);

}  // namespace et
