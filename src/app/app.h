#pragma once

#include <deque>
#include <string>

#include "app/theme.h"
#include "app/widgets.h"
#include <vector>

#include <filesystem>

#include "core/diagnostics.h"
#include "device/battery.h"
#include "core/profile.h"
#include "runtime/profile_store.h"
#include "core/types.h"
#include "imgui.h"
#include "runtime/output_controller.h"
#include "runtime/pnp_service.h"
#include "runtime/poller.h"
#include "runtime/updater.h"
#include <memory>

namespace et::ui {

enum class Page { Overview, Tuning, Diagnostics, Profiles, Settings };

struct HistPoint {
    double t;  // secondes depuis le lancement
    float lx, ly, rx, ry;      // brut
    float olx, oly, orx, ory;  // traite (= brut si moteur desactive)
};

class App {
public:
    explicit App(float dpiScale);
    ~App();
    void Frame();

    // Arret d'urgence (bouton BYPASS ou Ctrl+Alt+B) : les jeux retrouvent la manette native.
    void EmergencyBypass();
    // Sortie traitee affichee pour un stick : avec filtre RC, la valeur reellement calculee par
    // le thread temps reel (le filtre a un etat) ; sinon le meme calcul pur, fait ici.
    Vec2 LiveOut(bool left, Vec2 raw, const StickParams& p) const;
    void LogEngineChanges(const EngineConfig& before, const EngineConfig& after);
    bool WantsRelaunchElevated() const { return wantRelaunchAdmin_; }
    // Installeur de mise a jour a lancer une fois l'application fermee (vide : aucun).
    const std::filesystem::path& PendingInstaller() const { return pendingInstaller_; }
    void ClearRelaunchRequest() { wantRelaunchAdmin_ = false; }

    // Apparence (theme, echelle). La boucle principale reconstruit polices et style entre deux images
    // quand TakeVisualChange renvoie true, puis appelle SetScale avec l'echelle appliquee.
    bool TakeVisualChange(ThemeId& theme, float& scale);
    void SetScale(float s) { s_ = s; }
    void SetDpi(float dpi) { dpi_ = dpi; visualDirty_ = true; }   // changement d'ecran / de DPI
    void OnSystemThemeChanged() { if (theme_ == ThemeId::System) visualDirty_ = true; }
    float Dpi() const { return dpi_; }

private:
    void DrainSamples();
    double NowS() const;

    static const char* PageName(Page p);
    void PageHeader(int index, const char* subtitle);
    void DrawHeader(const PollerStatus& st);
    void DrawSidebar(const PollerStatus& st);
    void DrawOverview(const PollerStatus& st);
    void DrawDeviceBanner(const PollerStatus& st);
    void DrawStickCard(const char* id, const char* title, bool left, const PollerStatus& st, ImVec2 size);
    void DrawTimeSeries(ImVec2 size, bool connected);
    void DrawInputsCard(ImVec2 size, bool connected);
    void DrawRateCard(ImVec2 size, const PollerStatus& st);
    void DrawOutputCard(ImVec2 size, const PollerStatus& st, const OutputStatus& os);
    void DrawOutputDetails(const OutputStatus& os, float keyW);
    void DrawSettings(const PollerStatus& st);
    void DrawPlaceholder(const char* title, const char* phase, const char* text);
    void DrawTuning(const PollerStatus& st);
    bool DrawStickParams(StickParams& p, Vec2 raw, bool live, float curveH = 0.f);  // renvoie true si modifie
    bool DrawCurveEditor(Curve& c, float marker, ImVec2 size, float expo = 0.f);
    bool DrawCurveSection(Curve& c, float marker, float minH = 0.f, float expo = 0.f);  // presets, +/- point, graphe, saisie numerique
    void DrawTriggerTuning(bool live, ImVec2 avail);
    const StickParams& ParamsFor(bool left) const { return left ? engineCfg_.left : engineCfg_.right; }
    void PushEngine();
    void DrawLayerLegend(bool engineOn);  // legende cliquable, alignee a droite du titre de carte
    static StickParams DefaultStick();

    static constexpr double kHistS = 3.0;
    static constexpr size_t kTrail = 90;

    float s_;
    float dpi_ = 1.f;            // echelle Windows de l'ecran courant
    ThemeId theme_ = ThemeId::Dark;
    int uiScalePct_ = 100;       // reglage utilisateur, en % de dpi_
    bool visualDirty_ = true;
    void DrawAppearanceCard();
    Poller poller_;
    PnpService pnp_;
    OutputController output_;  // apres poller_ : detruit avant (restaure HidHide d'abord)
    bool cloakOption_ = true;
    bool wantRelaunchAdmin_ = false;

    // Mises a jour (GitHub Releases).
    std::unique_ptr<Updater> updater_;
    bool checkUpdates_ = false;
    std::filesystem::path pendingInstaller_;
    void DrawUpdateCard();
    Page page_ = Page::Overview;
    RawState latest_{};
    bool haveSample_ = false;
    uint64_t seenGeneration_ = 0;
    std::deque<HistPoint> history_;
    std::deque<Vec2> trailL_, trailR_;
    long long qpc0_ = 0;
    double invFreq_ = 0;
    std::string lastExport_;
    EngineConfig engineCfg_;     // source de verite des reglages ; copiee vers le thread temps reel
    EngineConfig loggedCfg_;     // derniers reglages journalises (changements de mode)
    uint64_t engineVersion_ = 0;  // derniere version publiee
    bool linkSticks_ = false;
    bool tuneLeft_ = true;
    bool tuneTriggers_ = false;  // page Gachettes au lieu d'un stick
    bool tuneLt_ = true;
    bool linkTriggers_ = false;
    RadarLayers layers_;
    bool tsLeft_ = true;  // signaux : stick affiche
    std::deque<Vec2> outTrailL_, outTrailR_;
    std::deque<Vec2> tuneTrail_;  // apercu Stick Tuning (recalcule a chaque image)

    // Tests & Diagnostic (P5) : mesures du brut, avant traitement.
    enum class DiagTest { Rest, Return, Circularity, Resolution };
    static constexpr size_t kReturnTarget = 8;
    void DrawDiagnostics(const PollerStatus& st);
    void DiagStart();
    void DiagApply(const char* what, float inner, Vec2 center, bool setCenter, float outer = -1.f);
    DiagTest diagTest_ = DiagTest::Rest;
    bool diagLeft_ = true;
    bool diagRunning_ = false;
    double diagStart_ = 0;
    float diagRestSecs_ = 5.f;
    float diagZoom_ = 8.f;
    diag::RestAnalyzer rest_;
    diag::ReturnAnalyzer ret_;
    diag::CircularityAnalyzer circ_;
    diag::ResolutionAnalyzer res_;
    std::vector<Vec2> retMarks_;
    std::string diagMsg_;
    double diagMsgT_ = -10;

    // Profils (P6)
    void DrawProfiles();
    void RefreshProfiles();
    void SaveSessionNow();
    profile::Profile WorkingProfile() const;
    void LoadIntoWorking(const ProfileEntry& e);
    bool SaveWorkingTo(const std::filesystem::path& file);
    void ProfMsg(const std::string& m, uint32_t col);
    bool WorkingModified() const;
    void DrawComparator(ImVec2 size);
    std::vector<ProfileEntry> profiles_;
    bool profilesLoaded_ = false;
    int selIdx_ = -1;
    int cmpIdx_ = -1;
    int cmpChannel_ = 0;     // 0 stick gauche, 1 stick droit, 2 LT, 3 RT
    bool cmpDiag_ = false;   // sticks : direction 45 deg au lieu de 0
    bool hasActive_ = false;
    std::filesystem::path activePath_;
    profile::Profile activeSaved_;  // contenu du profil charge, tel que sur le disque
    char nameBuf_[64] = "";
    char gameBuf_[64] = "";
    char notesBuf_[512] = "";
    std::filesystem::path pendingOverwrite_;
    int pendingLoad_ = -1;
    int pendingDelete_ = -1;
    std::string profMsg_;
    uint32_t profMsgCol_ = 0;
    double profMsgT_ = -10;
    bool sessionDirty_ = false;
    double lastSessionSave_ = 0;

    // V1 : Bluetooth
    const DeviceDescriptor* CurrentDesc(const PollerStatus& st, bool* fromPnp = nullptr) const;
    Transport CurrentTransport(const PollerStatus& st) const;
    std::string DiagnosticReport(const PollerStatus& st) const;
    double diagCopiedT_ = -10.0;  // table des PID, sinon chemin PnP
    BatteryInfo battery_;
    int batterySlot_ = -1;
    double batteryT_ = -10;
};

}  // namespace et::ui
