#include "app/app.h"

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "app/theme.h"
#include "app/widgets.h"
#include "device/hwid_parse.h"
#include "device/xinput_source.h"
#include "implot.h"
#include "output/process_util.h"
#include "runtime/log.h"

namespace et::ui {

namespace {

#ifndef ET_VERSION_STR
#define ET_VERSION_STR "dev"
#endif
constexpr const char* kVersion = ET_VERSION_STR;  // CMake : project(VERSION)
#ifndef ET_UPDATE_REPO
#define ET_UPDATE_REPO ""
#endif
constexpr const char* kUpdateRepo = ET_UPDATE_REPO;  // CMake : -DET_UPDATE_REPO=compte/nom

// Boite de dialogue Windows d'ouverture / d'enregistrement d'un profil. Vide si annule.
std::filesystem::path ProfileFileDialog(bool save, const std::wstring& defaultName) {
    wchar_t buf[MAX_PATH] = {};
    wcsncpy_s(buf, defaultName.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"Profils EliteTune (*.json)\0*.json\0Tous les fichiers (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    return ok ? std::filesystem::path(buf) : std::filesystem::path();
}

BadgeStyle StyleFor(uint32_t accent, bool dot = true) {
    return BadgeStyle{Hex(accent), Hex(accent, 30), Hex(accent, 30), dot, Hex(accent)};
}
BadgeStyle NeutralStyle() { return BadgeStyle{Hex(pal::TextStrong), Hex(pal::Control), Hex(pal::Control), false, 0}; }

void SectionLabel(const char* text) { Overline(text, pal::TextDim); }

// Ligne cle / valeur dans une table a 2 colonnes deja ouverte.
void KvRow(const char* key, const char* value, uint32_t color = pal::Text, bool mono = true) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextUnformatted(key);
    ImGui::PopStyleColor();
    ImGui::TableSetColumnIndex(1);
    if (mono) ImGui::PushFont(g_fonts.mono);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(color));
    // Valeur alignee a droite (sauf texte trop long, laisse a gauche).
    const float tw = ImGui::CalcTextSize(value).x, aw = ImGui::GetContentRegionAvail().x;
    if (tw < aw) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + aw - tw);
    ImGui::TextUnformatted(value);
    ImGui::PopStyleColor();
    if (mono) ImGui::PopFont();
}

bool BeginKv(const char* id, float keyWidth) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, keyWidth);
    ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

struct SeriesCtx {
    const std::deque<HistPoint>* h;
    HistPoint latest;
    bool hasLatest;
    double now;
    int field;
};

float FieldOf(const HistPoint& p, int f) {
    switch (f) {
        case 0: return p.lx;
        case 1: return p.ly;
        case 2: return p.rx;
        case 3: return p.ry;
        case 4: return p.olx;
        case 5: return p.oly;
        case 6: return p.orx;
        default: return p.ory;
    }
}

// Getter ImPlot : evite de recopier l'historique dans des tableaux contigus.
// Le dernier point est prolonge jusqu'a "maintenant" (etat inchange = pas de paquet).
ImPlotPoint SeriesGetter(int idx, void* data) {
    const auto* c = static_cast<const SeriesCtx*>(data);
    const size_t i = static_cast<size_t>(idx);
    if (i >= c->h->size()) return ImPlotPoint(0.0, FieldOf(c->latest, c->field));
    const HistPoint& p = (*c->h)[i];
    return ImPlotPoint(p.t - c->now, FieldOf(p, c->field));
}

std::filesystem::path ExeDir() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

}  // namespace

// ---------------------------------------------------------------------------

App::App(float dpiScale) : s_(dpiScale), dpi_(dpiScale), poller_(std::make_unique<XInputSource>()), output_(poller_) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    invFreq_ = 1.0 / static_cast<double>(f.QuadPart);
    qpc0_ = c.QuadPart;
    Log::Get().Info(std::string("EliteTune ") + kVersion + " - MODE LOGICIEL (Windows).");
    engineCfg_.left = engineCfg_.right = DefaultStick();
    // Reprise de la session precedente (reglages en cours, profil charge).
    Session ses;
    std::string err;
    if (ProfileStore::LoadSession(ses, err)) {
        engineCfg_ = ses.working.cfg;
        engineCfg_.enabled = ses.engineEnabled;  // la sortie virtuelle, elle, reste inactive au demarrage
    engineCfg_.Sanitize();
    loggedCfg_ = engineCfg_;
        checkUpdates_ = ses.checkUpdates;
    theme_ = ThemeFromKey(ses.theme.c_str());
    uiScalePct_ = std::clamp(ses.uiScalePct, 80, 175);
    visualDirty_ = true;
        strncpy_s(nameBuf_, ses.working.name.c_str(), _TRUNCATE);
        strncpy_s(gameBuf_, ses.working.game.c_str(), _TRUNCATE);
        strncpy_s(notesBuf_, ses.working.notes.c_str(), _TRUNCATE);
        if (!ses.activeFile.empty()) {
            const ProfileEntry e = ProfileStore::Load(ProfileStore::Dir() / FromUtf8(ses.activeFile));
            if (e.ok) {
                hasActive_ = true;
                activePath_ = e.path;
                activeSaved_ = e.p;
            }
        }
        Log::Get().Info("Session precedente restauree" +
                        (hasActive_ ? " (profil " + ses.activeFile + ")." : std::string(".")));
    } else if (!err.empty()) {
        Log::Get().Warn(err);
    }
    PushEngine();
    sessionDirty_ = false;
    poller_.Start();
    // Mises a jour : installeurs deja telecharges supprimes, verification au demarrage si demandee.
    updater_ = std::make_unique<Updater>(kUpdateRepo, update::ParseVersion(kVersion).value_or(update::Version{}));
    Updater::CleanupOldDownloads();
    if (checkUpdates_) updater_->CheckAsync();
}

App::~App() {
    if (sessionDirty_) SaveSessionNow();
    // L'OutputController (detruit apres ce corps, avant poller_) restaure HidHide
    // et retire la manette virtuelle ; le thread temps reel s'arrete ensuite.
}

void App::EmergencyBypass() {
    // 1) Pure Raw tout de suite : le thread temps reel le prend au cycle suivant (< 1 ms) et
    //    remet le filtre RC a zero. 2) Arret de la sortie : les jeux retrouvent la manette native.
    if (engineCfg_.enabled) {
        engineCfg_.enabled = false;
        PushEngine();
        Log::Get().Warn("BYPASS : traitement coupe (Pure Raw), filtre RC reinitialise.");
    }
    if (!output_.IsActiveOrStarting()) return;
    Log::Get().Warn("BYPASS : arret de la sortie virtuelle, retour a la manette native.");
    output_.RequestDisable();
}

bool App::TakeVisualChange(ThemeId& theme, float& scale) {
    if (!visualDirty_) return false;
    visualDirty_ = false;
    theme = theme_;
    scale = dpi_ * static_cast<float>(uiScalePct_) / 100.f;
    return true;
}

Vec2 App::LiveOut(bool left, Vec2 raw, const StickParams& p) const {
    // Filtre RC en service (mode Traitement, ou Raw + Courbe + RC) : seule la boucle 1 kHz connait son etat.
    if (engineCfg_.enabled && p.rc.enabled && (!p.pureRaw || p.PureRawRcActive())) {
        const Poller::StickOut o = poller_.ProcessedSticks();
        return left ? NormalizeStick(o.lx, o.ly) : NormalizeStick(o.rx, o.ry);
    }
    return ProcessStick(raw, p);
}

void App::LogEngineChanges(const EngineConfig& a, const EngineConfig& b) {
    if (a.enabled != b.enabled)
        Log::Get().Info(b.enabled ? "Mode : traitement actif." : "Mode : Pure Raw (traitement desactive, brut bit pour bit).");
    auto stick = [](const char* name, const StickParams& x, const StickParams& y) {
        const std::string n = name;
        auto mode = [](const StickParams& s) {
            return !s.pureRaw ? "Traitement"
                   : s.rawRc  ? (s.RawModeActive() ? "Raw + Courbe + RC"
                                                   : "Raw + Courbe + RC (courbe 0, filtre decoche : brut)")
                              : "Pure Raw (bypass, aucun traitement)";
        };
        if (x.pureRaw != y.pureRaw || x.rawRc != y.rawRc || (y.rawRc && x.rc.enabled != y.rc.enabled) ||
            (y.rawRc && (x.expo == 0.f) != (y.expo == 0.f)) || (y.rawRc && x.rawStage != y.rawStage))
            Log::Get().Info("Stick " + n + " : mode " + mode(y) +
                            (y.pureRaw && y.rawRc && y.rc.enabled
                                 ? (y.rawStage == RcStage::PreCurve ? " ; filtre RC avant la courbe." : " ; filtre RC apres la courbe.")
                                 : "."));
        if (x.rc.enabled != y.rc.enabled || (y.rc.enabled && x.rc.stage != y.rc.stage)) {
            char b[160];
            if (y.rc.enabled)
                std::snprintf(b, sizeof(b), "Stick %s : filtre RC actif, %.0f Hz, %s ; etat du filtre reinitialise.",
                              name, y.rc.cutoffHz, RcStageName(y.rc.stage));
            else
                std::snprintf(b, sizeof(b), "Stick %s : filtre RC desactive.", name);
            Log::Get().Info(b);
        }
    };
    stick("gauche", a.left, b.left);
    stick("droit", a.right, b.right);
}

double App::NowS() const {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart - qpc0_) * invFreq_;
}

void App::DrainSamples() {
    RawState s;
    while (poller_.PopSample(s)) {
        latest_ = s;
        haveSample_ = true;
        const double t = static_cast<double>(s.qpc - qpc0_) * invFreq_;
        const Vec2 l = NormalizeStick(s.lx, s.ly), r = NormalizeStick(s.rx, s.ry);
        // Meme calcul que le thread temps reel, avec les reglages courants.
        const Vec2 ol = engineCfg_.enabled ? ProcessStick(l, engineCfg_.left) : l;
        const Vec2 orr = engineCfg_.enabled ? ProcessStick(r, engineCfg_.right) : r;
        history_.push_back({t, l.x, l.y, r.x, r.y, ol.x, ol.y, orr.x, orr.y});
        trailL_.push_back(l);
        trailR_.push_back(r);
        outTrailL_.push_back(ol);
        outTrailR_.push_back(orr);
        // Circularite et resolution : chaque rapport compte (aucun extremum perdu entre deux images).
        if (diagRunning_ && diagTest_ == DiagTest::Circularity) circ_.Add(diagLeft_ ? l : r);
        if (diagRunning_ && diagTest_ == DiagTest::Resolution)
            res_.Add(diagLeft_ ? s.lx : s.rx, diagLeft_ ? s.ly : s.ry);
    }
    for (auto* d : {&trailL_, &trailR_, &outTrailL_, &outTrailR_})
        while (d->size() > kTrail) d->pop_front();
    const double now = NowS();
    while (!history_.empty() && history_.front().t < now - kHistS - 0.5) history_.pop_front();
}

void App::Frame() {
    DrainSamples();
    if (sessionDirty_ && NowS() - lastSessionSave_ > 1.0) SaveSessionNow();  // au plus une ecriture par seconde
    const PollerStatus st = poller_.Status();
    // Batterie : interrogee toutes les 3 s hors du thread temps reel (inutile en USB : « filaire »).
    if (!st.connected) {
        battery_ = {};
        batterySlot_ = -1;
    } else if (st.device.slot != batterySlot_ || NowS() - batteryT_ > 3.0) {
        battery_ = QueryBattery(st.device.slot);
        batterySlot_ = st.device.slot;
        batteryT_ = NowS();
    }
    if (st.connectGeneration != seenGeneration_) {
        seenGeneration_ = st.connectGeneration;
        history_.clear();
        for (auto* d : {&trailL_, &trailR_, &outTrailL_, &outTrailR_}) d->clear();
        diagRunning_ = false;  // une mesure ne se poursuit pas sur une autre manette
        pnp_.RequestRescan();
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Side));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("##sidebar", ImVec2(236 * s_, 0), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawSidebar(st);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, 0);
    ImGui::BeginGroup();
    DrawHeader(st);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Bg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26 * s_, 20 * s_));
    ImGui::BeginChild("##main", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    static const char* const kSubtitles[] = {
        "Surveillez les entrées et l'état de la sortie virtuelle.",
        "Ajustez les zones mortes et la courbe de réponse de votre manette.",
        "Mesurez le signal brut avant tout traitement.",
        "Enregistrez vos réglages logiciels et comparez leurs courbes de réponse.",
        "Inspectez les pilotes, la boucle temps réel et le journal système.",
    };
    PageHeader(static_cast<int>(page_) + 1, kSubtitles[static_cast<int>(page_)]);
    switch (page_) {
        case Page::Overview: DrawOverview(st); break;
        case Page::Tuning: DrawTuning(st); break;
        case Page::Diagnostics: DrawDiagnostics(st); break;
        case Page::Profiles: DrawProfiles(); break;
        case Page::Settings: DrawSettings(st); break;
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::EndGroup();
    ImGui::End();
}

// --- Barre du haut --------------------------------------------------------

const char* App::PageName(Page p) {
    switch (p) {
        case Page::Overview: return "Tableau de bord";
        case Page::Tuning: return "Réglage des sticks";
        case Page::Diagnostics: return "Tests & diagnostic";
        case Page::Profiles: return "Profils & comparateur";
        default: return "Paramètres & logs";
    }
}

void App::DrawHeader(const PollerStatus& st) {
    const float h = 56 * s_;
    const float pad = 26 * s_;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Side));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, 0));
    ImGui::BeginChild("##header", ImVec2(0, h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float ww = ImGui::GetWindowWidth();
    dl->AddLine(ImVec2(wp.x, wp.y + h - 1), ImVec2(wp.x + ww, wp.y + h - 1), Hex(pal::Border));

    // Fil d'Ariane.
    {
        const float ty = wp.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
        float x = wp.x + pad;
        auto put = [&](const char* t, uint32_t col) {
            dl->AddText(ImVec2(x, ty), Hex(col), t);
            x += ImGui::CalcTextSize(t).x + 10 * s_;
        };
        put("Elite Series 2", pal::TextDim);
        put("/", pal::TextFaint);
        put(PageName(page_), pal::Text);
    }

    // Puces d'etat, de droite a gauche : BYPASS, sortie, mode, batterie, profil.
    char buf[160];
    const OutputStatus os = output_.Status();
    const bool outActive = os.state == OutputState::Active || os.state == OutputState::Starting;
    const float gap = 8 * s_;
    const float chipH = BadgeSize("X").y;
    const float cy = (h - chipH) * 0.5f;
    float right = ww - pad;

    auto chipAt = [&](const char* text, const BadgeStyle& bs, const char* tip) {
        const ImVec2 sz = BadgeSize(text);
        const float bh = sz.y;
        right -= sz.x;
        ImGui::SetCursorPos(ImVec2(right, (h - bh) * 0.5f));
        Badge(text, bs);
        if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        right -= gap;
    };

    // Bypass = arret d'urgence de la sortie.
    {
        const char* lbl = "BYPASS";
        const float bw = ImGui::CalcTextSize(lbl).x + ImGui::GetStyle().FramePadding.x * 2.4f;
        right -= bw;
        ImGui::SetCursorPos(ImVec2(right, cy));
        if (!outActive) ImGui::BeginDisabled();
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.f);
        ImGui::PushStyleColor(ImGuiCol_Button, HexV4(pal::Red, outActive ? 0.85f : 0.16f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, HexV4(pal::Red, 1.f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, HexV4(pal::RedActive));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(outActive ? 0xFFFFFF : pal::Red));
        ImGui::PushFont(g_fonts.uiBold);
        if (ImGui::Button(lbl, ImVec2(bw, chipH))) EmergencyBypass();
        ImGui::PopFont();
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();
        if (!outActive) ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Arrêt d'urgence (aussi : Ctrl+Alt+B, même en jeu).\n"
                              "Restaure HidHide, retire la manette virtuelle : les jeux retrouvent l'Elite native.");
        right -= gap;
    }

    // Bascule rapide sombre / clair (le choix complet est dans Parametres & logs > Apparence).
    {
        const float bsz = chipH;
        right -= bsz;
        ImGui::SetCursorPos(ImVec2(right, cy));
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 0, 0, 0));
        const bool toggled = ImGui::Button("##themeToggle", ImVec2(bsz, bsz));
        ImGui::PopStyleColor(3);
        if (toggled) {
            theme_ = CurrentIsLight() ? ThemeId::Dark : ThemeId::Light;
            visualDirty_ = true;
            sessionDirty_ = true;
            Log::Get().Info(std::string("Apparence : thème ") + ThemeName(theme_) + ".");
        }
        const bool hv = ImGui::IsItemHovered();
        dl->AddRectFilled(p0, p0 + ImVec2(bsz, bsz), Hex(hv ? pal::ControlHover : pal::Control), ImGui::GetStyle().FrameRounding);
        const ImVec2 cc = p0 + ImVec2(bsz, bsz) * 0.5f;
        const float r = bsz * 0.2f;
        const ImU32 ic = Hex(hv ? pal::Text : pal::TextDim);
        if (CurrentIsLight()) {  // lune : passer en sombre
            dl->AddCircleFilled(cc, r * 1.15f, ic, 24);
            dl->AddCircleFilled(cc + ImVec2(r * 0.55f, -r * 0.45f), r * 1.0f, Hex(hv ? pal::ControlHover : pal::Control), 24);
        } else {  // soleil : passer en clair
            dl->AddCircleFilled(cc, r * 0.75f, ic, 20);
            for (int k = 0; k < 8; ++k) {
                const float a = k * 3.14159265f / 4.f;
                const ImVec2 u(std::cos(a), std::sin(a));
                dl->AddLine(cc + u * (r * 1.2f), cc + u * (r * 1.75f), ic, 1.4f * s_);
            }
        }
        if (hv) ImGui::SetTooltip(CurrentIsLight() ? "Passer au thème sombre" : "Passer au thème clair");
        right -= gap;
    }

    // Etat de la sortie virtuelle.
    const char* outTip = "Manette native : les jeux lisent l'Elite directement, EliteTune n'intervient pas.\n"
                         "X360 virtuelle : les jeux lisent la manette virtuelle alimentée par EliteTune.";
    if (os.state == OutputState::Active) {
        std::snprintf(buf, sizeof(buf), "Sortie X360 virtuelle%s", os.cloakActive ? " · Elite masquée" : "");
        chipAt(buf, StyleFor(pal::Green), outTip);
    } else if (os.state == OutputState::Starting || os.state == OutputState::Stopping) {
        std::snprintf(buf, sizeof(buf), "Sortie : %s", OutputStateName(os.state));
        chipAt(buf, StyleFor(pal::Amber), outTip);
    } else if (os.state == OutputState::Error) {
        chipAt("Sortie : erreur", StyleFor(pal::Red), outTip);
    } else {
        chipAt("Sortie native", NeutralStyle(), outTip);
    }

    chipAt("Mode logiciel", StyleFor(pal::Amber),
           "Tous les traitements de cette application sont faits par Windows (couche logicielle).\n"
           "Rien n'est écrit dans la mémoire de la manette.");

    // Batterie (sans fil seulement : en USB, XInput repond « filaire » sans niveau).
    if (st.connected && battery_.ok && battery_.level >= 0) {
        std::snprintf(buf, sizeof(buf), "Batterie %s", BatteryLevelName(battery_.level));
        chipAt(buf, StyleFor(battery_.level <= 0 ? pal::Red : battery_.level == 1 ? pal::Amber : pal::Green),
               "Palier rapporté par XInput (vide / faible / moyenne / pleine) : pas de pourcentage.");
    }

    // Mise a jour disponible : clic = page Parametres.
    if (updater_) {
        const UpdateStatus us = updater_->Status();
        if (us.state == UpdateState::Available || us.state == UpdateState::Downloading || us.state == UpdateState::Ready) {
            const std::string lbl = "Mise à jour " + update::ToString(us.release.version);
            chipAt(lbl.c_str(), StyleFor(pal::Green), "Nouvelle version disponible. Clic : Paramètres & logs.");
            if (ImGui::IsItemClicked()) page_ = Page::Settings;
        }
    }

    // Profil actif.
    {
        std::string lbl = hasActive_ ? activeSaved_.name : "aucun";
        if (lbl.size() > 28) lbl = lbl.substr(0, 26) + "…";
        const bool mod = WorkingModified();
        lbl = "Profil : " + lbl;
        if (hasActive_ && mod) lbl += " · modifié";
        chipAt(lbl.c_str(), hasActive_ ? StyleFor(mod ? pal::Amber : pal::Green, false) : NeutralStyle(),
               hasActive_ ? "Profil chargé (page Profils & comparateur)."
                          : "Aucun profil chargé : les réglages en cours sont conservés automatiquement.");
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

// --- Mises a jour -------------------------------------------------------------

void App::DrawUpdateCard() {
    BeginCard("##upd", "Mises à jour|GITHUB RELEASES", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    const UpdateStatus us = updater_->Status();
    const bool configured = us.state != UpdateState::NotConfigured;
    const bool busy = updater_->Busy() || us.state == UpdateState::Checking || us.state == UpdateState::Downloading;
    char b[160];

    if (BeginKv("##updkv", 180 * s_)) {
        KvRow("Version installée", kVersion);
        KvRow("Source", configured ? ("github.com/" + updater_->Repo()).c_str() : "non configurée",
              configured ? pal::Text : pal::Amber, false);
        if (us.release.tag.empty())
            KvRow("Dernière version publiée", us.checkedOnce ? "-" : "non vérifiée", pal::TextDim, false);
        else
            KvRow("Dernière version publiée", update::ToString(us.release.version).c_str());
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(0, 4 * s_));

    ImGui::BeginDisabled(!configured);
    if (ChipCheck("Vérifier au démarrage", &checkUpdates_)) sessionDirty_ = true;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Une requête vers api.github.com à chaque lancement (rien d'autre n'est envoyé).\n"
                          "Rien n'est téléchargé ni installé sans votre clic.");
    ImGui::SameLine(0, 10 * s_);
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(us.state == UpdateState::Checking ? "Recherche…" : "Rechercher une mise à jour"))
        updater_->CheckAsync();
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    auto line = [&](uint32_t col, const std::string& t) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(col));
        ImGui::TextWrapped("%s", t.c_str());
        ImGui::PopStyleColor();
    };
    switch (us.state) {
        case UpdateState::NotConfigured:
            line(pal::TextDim, "Cette version a été compilée sans dépôt de mise à jour : la vérification est "
                               "désactivée (option CMake ET_UPDATE_REPO).");
            break;
        case UpdateState::Idle:
        case UpdateState::Checking:
            break;
        case UpdateState::UpToDate:
            line(pal::Green, "EliteTune est à jour.");
            break;
        case UpdateState::Error:
            line(pal::Red, us.message);
            break;
        case UpdateState::Available:
        case UpdateState::Downloading:
        case UpdateState::Ready: {
            std::snprintf(b, sizeof(b), "Version %s disponible", update::ToString(us.release.version).c_str());
            ImGui::Dummy(ImVec2(0, 2 * s_));
            ImGui::PushFont(g_fonts.cardTitle);
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Green));
            ImGui::TextUnformatted(b);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            std::snprintf(b, sizeof(b), "%s · %.1f Mo", us.release.assetName.c_str(), us.release.assetSize / 1048576.0);
            line(pal::TextDim, b);
            if (!us.release.notes.empty()) {
                const float h = std::min(160 * s_, ImGui::GetTextLineHeightWithSpacing() *
                                                       (2.f + std::count(us.release.notes.begin(), us.release.notes.end(), '\n')));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Deep));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * s_, 8 * s_));
                ImGui::BeginChild("##notes", ImVec2(0, h), ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding);
                ImGui::PopStyleVar();
                ImGui::TextWrapped("%s", us.release.notes.c_str());
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }
            const OutputStatus os = output_.Status();
            const bool outBusy = os.state != OutputState::Off && os.state != OutputState::Error;
            if (us.state == UpdateState::Available) {
                if (PrimaryButton("Télécharger")) updater_->DownloadAsync();
                if (!us.release.pageUrl.empty()) {
                    ImGui::SameLine(0, 10 * s_);
                    if (ImGui::Button("Voir la publication"))
                        ShellExecuteW(nullptr, L"open", FromUtf8(us.release.pageUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                if (!us.message.empty()) line(pal::Amber, us.message);
            } else if (us.state == UpdateState::Downloading) {
                const float t = us.total ? static_cast<float>(us.received) / us.total : 0.f;
                std::snprintf(b, sizeof(b), "%.1f / %.1f Mo", us.received / 1048576.0, us.total / 1048576.0);
                ImGui::PushFont(g_fonts.mono);
                ImGui::ProgressBar(t, ImVec2(-1, 0), b);
                ImGui::PopFont();
            } else {
                line(pal::Green, "Téléchargée, taille et empreinte SHA-256 vérifiées.");
                ImGui::BeginDisabled(outBusy);
                if (PrimaryButton("Installer et redémarrer")) pendingInstaller_ = us.installer;
                ImGui::EndDisabled();
                if (outBusy) line(pal::Amber, "Désactivez d'abord la sortie virtuelle (BYPASS) : pas de mise à jour en jeu.");
                line(pal::TextDim, "EliteTune se ferme (HidHide restauré), l'installeur s'ouvre avec sa barre de "
                                   "progression, puis EliteTune se relance. Installé pour tous les utilisateurs : "
                                   "Windows demande une confirmation. Profils et pilotes ne sont pas touchés.");
            }
            break;
        }
    }
    ImGui::Dummy(ImVec2(0, 2 * s_));
    line(pal::TextFaint, "Installeur non signé : son empreinte est comparée à celle publiée sur GitHub. Cela protège "
                         "d'un fichier abîmé ou modifié en chemin, pas d'un dépôt GitHub compromis.");
    EndCard();
}

// --- Barre laterale ---------------------------------------------------------

namespace {
// Icones de navigation dessinees (pas de police d'icones) dans un carre de cote sz.
void NavIcon(ImDrawList* dl, int kind, ImVec2 p, float sz, ImU32 col) {
    const float t = std::max(1.f, sz / 11.f);
    switch (kind) {
        case 0: {  // grille 2 x 2
            const float g = sz * 0.16f, q = (sz - g) * 0.5f;
            for (int i = 0; i < 4; ++i) {
                const ImVec2 o = p + ImVec2((i % 2) * (q + g), (i / 2) * (q + g));
                dl->AddRect(o, o + ImVec2(q, q), col, 1.5f, 0, t);
            }
            break;
        }
        case 1: {  // curseurs
            const float xs[3] = {0.18f, 0.5f, 0.82f}, ks[3] = {0.62f, 0.3f, 0.55f};
            for (int i = 0; i < 3; ++i) {
                const float x = p.x + sz * xs[i];
                dl->AddLine(ImVec2(x, p.y), ImVec2(x, p.y + sz), col, t);
                const float y = p.y + sz * ks[i];
                dl->AddLine(ImVec2(x - sz * 0.15f, y), ImVec2(x + sz * 0.15f, y), col, t);
            }
            break;
        }
        case 2: {  // impulsion
            const ImVec2 pts[6] = {p + ImVec2(0, sz * 0.55f),         p + ImVec2(sz * 0.28f, sz * 0.55f),
                                   p + ImVec2(sz * 0.42f, sz * 0.15f), p + ImVec2(sz * 0.6f, sz * 0.9f),
                                   p + ImVec2(sz * 0.72f, sz * 0.55f), p + ImVec2(sz, sz * 0.55f)};
            dl->AddPolyline(pts, 6, col, 0, t);
            break;
        }
        case 3: {  // disquette
            dl->AddRect(p, p + ImVec2(sz, sz), col, 2.f, 0, t);
            dl->AddRect(p + ImVec2(sz * 0.25f, 0), p + ImVec2(sz * 0.75f, sz * 0.32f), col, 0.f, 0, t);
            dl->AddRect(p + ImVec2(sz * 0.22f, sz * 0.58f), p + ImVec2(sz * 0.78f, sz), col, 0.f, 0, t);
            break;
        }
        default: {  // terminal
            dl->AddRect(p, p + ImVec2(sz, sz), col, 2.f, 0, t);
            dl->AddLine(p + ImVec2(sz * 0.22f, sz * 0.32f), p + ImVec2(sz * 0.42f, sz * 0.5f), col, t);
            dl->AddLine(p + ImVec2(sz * 0.42f, sz * 0.5f), p + ImVec2(sz * 0.22f, sz * 0.68f), col, t);
            dl->AddLine(p + ImVec2(sz * 0.5f, sz * 0.7f), p + ImVec2(sz * 0.78f, sz * 0.7f), col, t);
            break;
        }
    }
}
}  // namespace

void App::DrawSidebar(const PollerStatus& st) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float w = ImGui::GetWindowWidth();
    const float H = ImGui::GetWindowHeight();
    const float pad = 16 * s_;
    dl->AddLine(ImVec2(wp.x + w - 1, wp.y), ImVec2(wp.x + w - 1, wp.y + H), Hex(pal::Border));

    // Logo : carre vert citron, anneau et point (meme motif que l'icone de l'application).
    const float logo = 36 * s_;
    const ImVec2 lp = wp + ImVec2(pad, 24 * s_);
    dl->AddRectFilled(lp, lp + ImVec2(logo, logo), Hex(pal::Green), 8 * s_);
    const ImVec2 lc = lp + ImVec2(logo * 0.5f, logo * 0.5f);
    dl->AddCircle(lc, logo * 0.29f, Hex(pal::OnAccent), 32, 2.2f * s_);
    dl->AddCircleFilled(lc, logo * 0.1f, Hex(pal::OnAccent), 16);
    ImGui::PushFont(g_fonts.cardTitle);
    const float nameH = ImGui::GetTextLineHeight();
    dl->AddText(g_fonts.cardTitle, g_fonts.cardTitle->FontSize * 1.1f, ImVec2(lp.x + logo + 10 * s_, lp.y - 2 * s_),
                Hex(pal::Text), "EliteTune");
    ImGui::PopFont();
    dl->AddText(g_fonts.caps, g_fonts.caps->FontSize * 0.9f, ImVec2(lp.x + logo + 10 * s_, lp.y + nameH * 1.12f),
                Hex(pal::TextDim), "ELITE SERIES 2");
    const float sepY = lp.y + logo + 24 * s_;
    dl->AddLine(ImVec2(wp.x + pad, sepY), ImVec2(wp.x + w - pad, sepY), Hex(pal::Border));

    ImGui::SetCursorScreenPos(ImVec2(wp.x + pad + 4 * s_, sepY + 20 * s_));
    Overline("NAVIGATION", pal::TextFaint);
    ImGui::Dummy(ImVec2(0, 8 * s_));

    struct Item {
        Page page;
        const char* label;
    };
    static const Item items[] = {
        {Page::Overview, "Tableau de bord"},     {Page::Tuning, "Réglage des sticks"},
        {Page::Diagnostics, "Tests & diagnostic"}, {Page::Profiles, "Profils & comparateur"},
        {Page::Settings, "Paramètres & logs"},
    };
    const float itemH = 42 * s_;
    const float iw = w - pad * 2;
    for (int i = 0; i < 5; ++i) {
        const Item& it = items[i];
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(wp.x + pad, ImGui::GetCursorScreenPos().y));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool sel = page_ == it.page;
        if (ImGui::InvisibleButton("##nav", ImVec2(iw, itemH))) page_ = it.page;
        const bool hov = ImGui::IsItemHovered();
        if (sel) {
            dl->AddRectFilled(p, p + ImVec2(iw, itemH), Hex(pal::Green, pal::IsLight ? 26 : 22), 9 * s_);
            // Barre d'accent verticale : la page active se repere d'un coup d'oeil.
            dl->AddRectFilled(ImVec2(p.x, p.y + itemH * 0.24f), ImVec2(p.x + 3.5f * s_, p.y + itemH * 0.76f),
                              Hex(pal::Green), 2 * s_);
        } else if (hov) {
            dl->AddRectFilled(p, p + ImVec2(iw, itemH), Hex(pal::Control), 9 * s_);
        }
        const ImU32 col = Hex(sel ? pal::Green : (hov ? pal::Text : pal::TextDim));
        const float isz = 15 * s_;
        NavIcon(dl, i, ImVec2(p.x + 14 * s_, p.y + (itemH - isz) * 0.5f), isz, col);
        const float ty = p.y + (itemH - ImGui::GetTextLineHeight()) * 0.5f;
        if (sel) ImGui::PushFont(g_fonts.uiBold);
        dl->AddText(ImVec2(p.x + 42 * s_, ty), sel ? Hex(pal::Text) : col, it.label);
        if (sel) ImGui::PopFont();
        ImGui::PopID();
        ImGui::Dummy(ImVec2(0, 4 * s_));
    }

    // Pied : manette detectee et version, dans un encart arrondi.
    const float footY = wp.y + H - 80 * s_;
    dl->AddRectFilled(ImVec2(wp.x + pad, footY), ImVec2(wp.x + w - pad, wp.y + H - 14 * s_), Hex(pal::Panel), 10 * s_);
    dl->AddRect(ImVec2(wp.x + pad, footY), ImVec2(wp.x + w - pad, wp.y + H - 14 * s_), Hex(pal::Border), 10 * s_);
    std::string dev;
    uint32_t dcol = pal::Amber;
    if (!st.connected) {
        dev = "Aucune manette XInput";
    } else if (const DeviceDescriptor* md = CurrentDesc(st); md && md->isElite2) {
        dev = std::string("Elite Series 2 · ") + TransportName(CurrentTransport(st));
        dcol = pal::Green;
    } else if (md) {
        dev = std::string(md->name) + " · générique";
    } else {
        dev = "Manette XInput générique";
    }
    const float ly = footY + 13 * s_;
    const float ix = wp.x + pad + 12 * s_;
    dl->AddCircleFilled(ImVec2(ix + 4 * s_, ly + ImGui::GetTextLineHeight() * 0.5f), 7 * s_, Hex(dcol, 40), 16);
    dl->AddCircleFilled(ImVec2(ix + 4 * s_, ly + ImGui::GetTextLineHeight() * 0.5f), 3.5f * s_, Hex(dcol), 12);
    ImGui::PushClipRect(ImVec2(wp.x, wp.y), ImVec2(wp.x + w - pad - 8 * s_, wp.y + H), true);
    dl->AddText(ImVec2(ix + 16 * s_, ly), Hex(pal::TextStrong), dev.c_str());
    ImGui::PopClipRect();
    char ver[96];
    std::snprintf(ver, sizeof(ver), "EliteTune %s  ·  logiciel Windows", kVersion);
    dl->AddText(g_fonts.caps, g_fonts.caps->FontSize, ImVec2(ix, ly + 27 * s_), Hex(pal::TextFaint), ver);
    ImGui::SetCursorScreenPos(ImVec2(wp.x, footY));
    ImGui::InvisibleButton("##foot", ImVec2(w, 66 * s_));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Interface %.0f images/s · boucle de lecture %.0f Hz", ImGui::GetIO().Framerate, st.poll.loopHz);
}

void App::PageHeader(int index, const char* subtitle) {
    (void)index;
    ImGui::PushFont(g_fonts.title);
    ImGui::TextUnformatted(PageName(page_));
    ImGui::PopFont();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 4 * s_);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextUnformatted(subtitle);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 8 * s_));
}
// --- Tableau de bord -----------------------------------------------------------

void App::DrawDeviceBanner(const PollerStatus& st) {
    const float h = 100 * s_;
    BeginCard("##banner", nullptr, ImVec2(0, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float ww = ImGui::GetWindowWidth();
    char over[96], title[160], sub[200];
    const Transport tr = st.connected ? CurrentTransport(st) : Transport::Unknown;
    bool elite = false;
    if (!st.connected) {
        std::snprintf(over, sizeof(over), "XINPUT  /  ELITE SERIES 2");
        std::snprintf(title, sizeof(title), "En attente d'une manette");
        std::snprintf(sub, sizeof(sub), "Branchez votre manette pour afficher les entrées en direct.");
    } else {
        std::snprintf(over, sizeof(over), "XINPUT  /  SLOT %d", st.device.slot);
        const DeviceDescriptor* md = CurrentDesc(st);
        elite = md && md->isElite2;
        if (elite)
            std::snprintf(title, sizeof(title), "Elite Series 2 détectée");
        else if (md)
            std::snprintf(title, sizeof(title), "%s (générique)", md->name);
        else if (st.device.vidPidKnown)
            std::snprintf(title, sizeof(title), "Manette %04X:%04X (générique)", st.device.vid, st.device.pid);
        else
            std::snprintf(title, sizeof(title), "Manette XInput (VID/PID inconnus)");
        std::snprintf(sub, sizeof(sub), "%s%s · identification : %s", TransportName(tr),
                      elite ? "" : " · le masquage HidHide ne s'applique qu'à l'Elite", st.device.idMethod.c_str());
    }
    Overline(over, pal::Green);
    ImGui::PushFont(g_fonts.cardTitle);
    dl->AddText(g_fonts.cardTitle, g_fonts.cardTitle->FontSize * 1.2f, ImGui::GetCursorScreenPos(), Hex(pal::Text), title);
    ImGui::Dummy(ImVec2(0, g_fonts.cardTitle->FontSize * 1.2f));
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextUnformatted(sub);
    ImGui::PopStyleColor();

    // Etat, a droite, precede d'un motif de points et d'un anneau (decor).
    const char* state = !st.connected ? "Non connectée" : elite ? "Connectée" : "Connectée · générique";
    const BadgeStyle bs = StyleFor(!st.connected ? pal::Amber : elite ? pal::Green : pal::Amber);
    const ImVec2 bsz = BadgeSize(state);
    const float bx = ww - 20 * s_ - bsz.x;
    ImGui::SetCursorPos(ImVec2(bx, (h - bsz.y) * 0.5f));
    Badge(state, bs);
    if (ww > 760 * s_) {
        const ImVec2 rc(wp.x + bx - 56 * s_, wp.y + h * 0.5f);
        const float step = 12 * s_;
        for (int col = 0; col < 14; ++col)
            for (int row = -2; row <= 2; ++row) {
                const ImVec2 d(rc.x - 40 * s_ - col * step, rc.y + row * step);
                if (((col * 7 + row * 3 + 11) % 5) == 0) continue;
                const bool lit = st.connected && ((col + row * 2 + 20) % 4 == 0) && col < 7;
                const uint8_t a = static_cast<uint8_t>(std::max(20, 140 - col * 9));
                dl->AddCircleFilled(d, 1.1f * s_, Hex(lit ? pal::Green : pal::RadarRing, lit ? 200 : a), 6);
            }
        dl->AddCircle(rc, 26 * s_, Hex(pal::RadarRing), 48, 1.f);
        dl->AddCircle(rc, 17 * s_, Hex(pal::RadarRing), 40, 1.f);
        dl->AddCircle(rc, 8 * s_, Hex(st.connected ? pal::Green : pal::RadarRing, 200), 24, 1.f);
        for (int k = 0; k < 24; ++k) {
            const float an = k * 3.14159265f / 12.f;
            const ImVec2 u(std::cos(an), std::sin(an));
            dl->AddLine(rc + u * (28 * s_), rc + u * (31 * s_), Hex(pal::RadarRing), 1.f);
        }
        dl->AddLine(rc - ImVec2(32 * s_, 0), rc + ImVec2(32 * s_, 0), Hex(pal::RadarAxis), 1.f);
        dl->AddLine(rc - ImVec2(0, 32 * s_), rc + ImVec2(0, 32 * s_), Hex(pal::RadarAxis), 1.f);
    }
    if (st.connected) {
        ImGui::SetCursorPos(ImVec2(0, 0));
        ImGui::InvisibleButton("##bannerTip", ImVec2(ww, h));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Slot XInput %d · identification : %s", st.device.slot, st.device.idMethod.c_str());
    }
    EndCard();
}

void App::DrawOverview(const PollerStatus& st) {
    const float gap = 14 * s_;
    const float sp = ImGui::GetStyle().ItemSpacing.y;
    DrawDeviceBanner(st);
    ImGui::Dummy(ImVec2(0, gap - sp * 2));
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float topH = std::max(290 * s_, (avail.y - gap) * 0.54f);
    const float halfW = (avail.x - gap) * 0.5f;

    DrawStickCard("##cardL", "Stick gauche|LS", true, st, ImVec2(halfW, topH));
    ImGui::SameLine(0, gap);
    DrawStickCard("##cardR", "Stick droit|RS", false, st, ImVec2(0, topH));

    ImGui::Dummy(ImVec2(0, gap - sp * 2));
    const float botH = std::max(270 * s_, ImGui::GetContentRegionAvail().y);
    const float wAll = avail.x - 3 * gap;
    DrawTimeSeries(ImVec2(wAll * 0.28f, botH), st.connected);
    ImGui::SameLine(0, gap);
    DrawInputsCard(ImVec2(wAll * 0.245f, botH), st.connected);
    ImGui::SameLine(0, gap);
    DrawRateCard(ImVec2(wAll * 0.205f, botH), st);
    ImGui::SameLine(0, gap);
    DrawOutputCard(ImVec2(0, botH), st, output_.Status());
}

void App::DrawStickCard(const char* id, const char* title, bool left, const PollerStatus& st, ImVec2 size) {
    BeginCard(id, title, size);
    const bool live = st.connected && haveSample_;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImVec2 inner = ImGui::GetContentRegionAvail();
    const float chipsH = ImGui::GetFrameHeight() + 12 * s_;
    const float radarSize = std::max(120 * s_, std::min(inner.y - chipsH, inner.x * 0.5f));
    const int16_t rx = left ? latest_.lx : latest_.rx;
    const int16_t ry = left ? latest_.ly : latest_.ry;
    const Vec2 raw = NormalizeStick(rx, ry);

    // Meme fonction que le thread temps reel (pure) : l'affichage montre exactement ce qui est envoye.
    const StickParams& prm = ParamsFor(left);
    const Vec2 out = engineCfg_.enabled ? LiveOut(left, raw, prm) : raw;

    RadarInput ri;
    ri.raw = raw;
    ri.out = out;
    ri.showOut = engineCfg_.enabled;
    ri.trail = left ? &trailL_ : &trailR_;
    ri.outTrail = left ? &outTrailL_ : &outTrailR_;
    ri.connected = live;
    ri.params = engineCfg_.enabled && !prm.pureRaw ? &prm : nullptr;
    ri.layers = layers_;
    Radar(left ? "##radarL" : "##radarR", radarSize, ri);

    ImGui::SameLine(0, 16 * s_);
    ImGui::BeginGroup();
    const float x0 = ImGui::GetCursorScreenPos().x;
    const float colW = std::max(90 * s_, ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 16 * s_ - x0);
    ImGui::Dummy(ImVec2(0, 14 * s_));
    auto row = [&](const char* k, const char* v, uint32_t col) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextStrong));
        ImGui::TextUnformatted(k);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushFont(g_fonts.mono);
        const float w = ImGui::CalcTextSize(v).x;
        ImGui::SetCursorScreenPos(ImVec2(x0 + colW - w, ImGui::GetCursorScreenPos().y + 1 * s_));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(col));
        ImGui::TextUnformatted(v);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    };
    auto rule = [&]() {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddLine(ImVec2(x0, p.y + 2 * s_), ImVec2(x0 + colW, p.y + 2 * s_), Hex(pal::Border));
        ImGui::Dummy(ImVec2(0, 10 * s_));
    };
    char b[64];
    const uint32_t rawCol = live ? pal::Text : pal::TextDim;
    const uint32_t rawAcc = live ? pal::Cyan : pal::TextDim;

    SectionLabel("BRUT · INT16");
    std::snprintf(b, sizeof(b), "%+d  /  %+d", live ? rx : 0, live ? ry : 0);
    row("X / Y", b, rawAcc);
    rule();

    SectionLabel("NORMALISÉ");
    std::snprintf(b, sizeof(b), "%+.4f  /  %+.4f", live ? raw.x : 0.f, live ? raw.y : 0.f);
    row("X / Y", b, rawCol);
    const float mag = live ? Magnitude(raw) : 0.f;
    const bool sat = live && (std::abs(rx) >= 32767 || std::abs(ry) >= 32767 || rx == -32768 || ry == -32768);
    std::snprintf(b, sizeof(b), "%.2f %%", mag * 100.f);
    row("Amplitude", b, sat ? pal::Red : rawCol);
    std::snprintf(b, sizeof(b), "%.1f°", live ? AngleDeg(raw) : 0.f);
    row("Angle", b, rawCol);

    if (engineCfg_.enabled) {
        rule();
        SectionLabel("SORTIE TRAITÉE");
        const uint32_t outCol = live ? pal::Green : pal::TextDim;
        std::snprintf(b, sizeof(b), "%+d  /  %+d", live ? DenormalizeAxis(out.x) : 0, live ? DenormalizeAxis(out.y) : 0);
        row("X / Y", b, outCol);
        std::snprintf(b, sizeof(b), "%.2f %%", live ? Magnitude(out) * 100.f : 0.f);
        row("Amplitude", b, outCol);
        row("Gate", GateName(prm.gate), pal::TextDim);
    }
    if (sat) {
        ImGui::Dummy(ImVec2(0, 4 * s_));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Red));
        ImGui::TextUnformatted("Saturation d'axe");
        ImGui::PopStyleColor();
    }
    ImGui::EndGroup();

    // Calques, en bas de carte.
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - 14 * s_ - ImGui::GetFrameHeight()));
    DrawLayerLegend(engineCfg_.enabled);
    EndCard();
}
void App::DrawTimeSeries(ImVec2 size, bool connected) {
    const bool eng = engineCfg_.enabled;
    BeginCard("##ts", eng ? "Signaux|3 S" : "Signaux bruts|3 S", size);
    if (Chip("Gauche", tsLeft_)) tsLeft_ = true;
    ImGui::SameLine(0, 6 * s_);
    if (Chip("Droit", !tsLeft_)) tsLeft_ = false;
    ImGui::Dummy(ImVec2(0, 4 * s_));
    const double now = NowS();
    HistPoint latest{now, 0, 0, 0, 0, 0, 0, 0, 0};
    if (haveSample_) {
        const Vec2 l = NormalizeStick(latest_.lx, latest_.ly), r = NormalizeStick(latest_.rx, latest_.ry);
        const Vec2 ol = eng ? ProcessStick(l, engineCfg_.left) : l, orr = eng ? ProcessStick(r, engineCfg_.right) : r;
        latest = {now, l.x, l.y, r.x, r.y, ol.x, ol.y, orr.x, orr.y};
    }
    if (ImPlot::BeginPlot("##tsplot", ImVec2(-1, -1),
                          ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoMouseText)) {
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoHighlight, ImPlotAxisFlags_NoHighlight);
        ImPlot::SetupAxisLimits(ImAxis_X1, -kHistS, 0.0, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, -1.05, 1.05, ImPlotCond_Always);
        // Legende au-dessus du trace (hors de la zone des courbes) : ne masque jamais le signal.
        ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_Outside);
        if (connected) {
            // Brut X/Y du stick choisi, puis traite X/Y si le moteur est actif.
            const int base = tsLeft_ ? 0 : 2;
            struct S {
                const char* name;
                int field;
                ImVec4 col;
                float w;
            };
            const S series[4] = {{"X brut", base, HexV4(pal::Cyan), 1.2f},
                                 {"Y brut", base + 1, HexV4(pal::Indigo), 1.2f},
                                 {"X traité", base + 4, HexV4(pal::Green), 1.8f},
                                 {"Y traité", base + 5, HexV4(pal::Amber), 1.8f}};
            const bool extend = haveSample_;
            const int count = static_cast<int>(history_.size()) + (extend ? 1 : 0);
            for (int i = 0; i < (eng ? 4 : 2); ++i) {
                SeriesCtx ctx{&history_, latest, extend, now, series[i].field};
                ImPlot::SetNextLineStyle(series[i].col, series[i].w * s_);
                ImPlot::PlotLineG(series[i].name, SeriesGetter, &ctx, count);
            }
        }
        ImPlot::EndPlot();
    }
    EndCard();
}

void App::DrawInputsCard(ImVec2 size, bool connected) {
    BeginCard("##inputs", "Gâchettes & boutons", size);
    char b[32];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto bar = [&](const char* label, uint8_t v) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextStrong));
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (engineCfg_.enabled && connected) {
            const uint8_t o = ProcessTrigger(v, label[0] == 'L' ? engineCfg_.lt : engineCfg_.rt);
            std::snprintf(b, sizeof(b), "%3u → %3u", static_cast<unsigned>(v), static_cast<unsigned>(o));
        } else {
            std::snprintf(b, sizeof(b), "%3u", static_cast<unsigned>(v));
        }
        ImGui::PushFont(g_fonts.mono);
        const float tw = ImGui::CalcTextSize(b).x;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 16 * s_ - tw);
        ImGui::TextUnformatted(b);
        ImGui::PopFont();
        // Barre fine sous la valeur.
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, bh = 3 * s_;
        dl->AddRectFilled(p, p + ImVec2(w, bh), Hex(pal::Control), bh);
        if (v) dl->AddRectFilled(p, p + ImVec2(w * v / 255.f, bh), Hex(v >= 255 ? pal::Red : pal::Cyan), bh);
        ImGui::Dummy(ImVec2(w, bh + 4 * s_));
    };
    bar("LT", connected ? latest_.lt : 0);
    bar("RT", connected ? latest_.rt : 0);

    ImGui::Dummy(ImVec2(0, 8 * s_));
    // Boutons de face : pastilles rondes aux couleurs habituelles.
    {
        struct F {
            uint16_t mask;
            const char* name;
            uint32_t col;
        };
        static const F face[] = {{btn::A, "A", pal::BtnA}, {btn::B, "B", pal::BtnB}, {btn::X, "X", pal::BtnX},
                                 {btn::Y, "Y", pal::BtnY}};
        const float d = ImGui::GetFrameHeight() * 0.95f;
        ImGui::PushFont(g_fonts.uiBold);
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine(0, 8 * s_);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(d, d));
            const bool on = connected && (latest_.buttons & face[i].mask);
            const ImVec2 cc = p + ImVec2(d * 0.5f, d * 0.5f);
            dl->AddCircleFilled(cc, d * 0.5f, on ? Hex(face[i].col) : Hex(pal::Control), 24);
            const ImVec2 ts = ImGui::CalcTextSize(face[i].name);
            dl->AddText(cc - ts * 0.5f, on ? Hex(pal::OnAccent) : Hex(face[i].col), face[i].name);
        }
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, 4 * s_));
    struct B {
        uint16_t mask;
        const char* name;
    };
    static const B buttons[] = {{btn::LB, "LB"},       {btn::RB, "RB"},
                                {btn::LS, "LS"},     {btn::RS, "RS"},       {btn::View, "View"},
                                {btn::Menu, "Menu"}, {btn::DpadUp, "↑"},    {btn::DpadDown, "↓"},
                                {btn::DpadLeft, "←"}, {btn::DpadRight, "→"}};
    const float maxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const B& bt : buttons) {
        const bool on = connected && (latest_.buttons & bt.mask);
        const ImVec2 sz = BadgeSize(bt.name, g_fonts.mono);
        if (!first) {
            ImGui::SameLine(0, 6 * s_);
            if (ImGui::GetCursorScreenPos().x + sz.x > maxX) ImGui::NewLine();
        }
        first = false;
        Badge(bt.name, on ? BadgeStyle{Hex(pal::OnAccent), Hex(pal::Green), Hex(pal::Green), false, 0} : NeutralStyle(),
              g_fonts.uiBold);
    }

    ImGui::Dummy(ImVec2(0, 8 * s_));
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextWrapped("Palettes arrière non exposées par XInput : assignez-les à des boutons standard "
                       "dans l'app Xbox Accessoires.");
    ImGui::PopStyleColor();
    EndCard();
}

void App::DrawRateCard(ImVec2 size, const PollerStatus& st) {
    BeginCard("##rate", "Taux de rapport", size);
    const ReportStats& r = st.rate;
    char b[64];
    ImGui::PushFont(g_fonts.title);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(st.connected && r.reliable ? pal::Green : pal::Text));
    if (st.connected && r.reliable)
        std::snprintf(b, sizeof(b), r.atPollLimit ? "> %.0f Hz" : "%.0f Hz", r.atPollLimit ? 900.0 : r.estimatedHz);
    else
        std::snprintf(b, sizeof(b), "- Hz");
    ImGui::TextUnformatted(b);
    ImGui::PopStyleColor();
    ImGui::PopFont();

    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(st.connected && !r.reliable ? pal::Amber : pal::TextFaint));
    ImGui::TextWrapped("%s", !st.connected   ? "Aucune manette."
                             : !r.reliable  ? "Bougez un stick en continu pour mesurer."
                             : r.atPollLimit ? "Au moins 900 Hz : limite de la mesure (lecture à 1 kHz)."
                                             : "Mesure fiable (stick en mouvement).");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Nombre de rapports par seconde : 1000 / intervalle moyen entre deux changements d'état.\n"
                          "La lecture se fait toutes les 1 ms : au-delà de ~900 Hz, la valeur exacte n'est pas mesurable.");
    ImGui::PopStyleColor();

    if (BeginKv("##ratekv", 78 * s_)) {
        std::snprintf(b, sizeof(b), "%d", r.updatesLastSecond);
        KvRow("États / s", b);
        std::snprintf(b, sizeof(b), "%.2f ms", r.meanIntervalMs);
        KvRow("Moyenne", b);
        std::snprintf(b, sizeof(b), "%.2f ms", r.medianIntervalMs);
        KvRow("Médiane", b);
        std::snprintf(b, sizeof(b), "%.1f / %.1f ms", r.minIntervalMs, r.p95IntervalMs);
        KvRow("Min / p95", b);
        std::snprintf(b, sizeof(b), "%.2f ms", r.jitterMs);
        KvRow("Gigue (σ)", b);
        std::snprintf(b, sizeof(b), "%d", r.intervalSamples);
        KvRow("Échantillons", b);
        ImGui::EndTable();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("Délai manette → PC uniquement, résolution ~1 ms. Ce n'est pas la latence de bout en bout.");
    ImGui::PopStyleColor();
    if (st.connected && CurrentTransport(st) == Transport::Bluetooth) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
        ImGui::TextWrapped("Bluetooth : rapports généralement moins fréquents et plus irréguliers qu'en USB, plus "
                           "sensibles aux interférences (Wi-Fi 2,4 GHz, autres appareils). En compétition, le câble "
                           "reste préférable. La latence radio n'est pas mesurable ici.");
        ImGui::PopStyleColor();
    }
    EndCard();
}

const DeviceDescriptor* App::CurrentDesc(const PollerStatus& st, bool* fromPnp) const {
    if (fromPnp) *fromPnp = false;
    if (!st.connected) return nullptr;
    if (!st.device.vidPidKnown) return st.device.desc;
    // XInput peut renvoyer l'identifiant generique 045E:02FF : modele lu dans les noeuds PnP.
    return ResolveModel(st.device.vid, st.device.pid, pnp_.Devices(), fromPnp);
}

Transport App::CurrentTransport(const PollerStatus& st) const {
    if (const DeviceDescriptor* md = CurrentDesc(st); md && md->pid != kPidXboxGipGeneric) return md->transport;
    if (!st.device.vidPidKnown) return Transport::Unknown;
    // PID absent de la table : on regarde par quel bus arrive un noeud PnP du meme VID/PID.
    Transport t = Transport::Unknown;
    for (const PnpDevice& d : pnp_.Devices()) {
        if (d.vid != st.device.vid || d.pid != st.device.pid) continue;
        const Transport x = TransportFromHwid(FromUtf8(d.instanceId));
        if (x == Transport::Unknown) continue;
        if (t != Transport::Unknown && t != x) return Transport::Unknown;  // ambigu : on ne devine pas
        t = x;
    }
    return t;
}

std::string App::DiagnosticReport(const PollerStatus& st) const {
    std::string o;
    char b[512];
    auto add = [&](const char* fmt, auto... a) {
        std::snprintf(b, sizeof(b), fmt, a...);
        o += b;
        o += "\n";
    };
    add("EliteTune %s - rapport de diagnostic", kVersion);
    add("Manette XInput : %s", st.connected ? "connectee" : "aucune");
    if (st.connected) {
        const DeviceInfo& d = st.device;
        add("  slot %d, VID:PID %s %04X:%04X v%04X, identification : %s", d.slot, d.vidPidKnown ? "" : "(inconnus)",
            d.vid, d.pid, d.productVersion, d.idMethod.c_str());
        bool viaPnp = false;
        const DeviceDescriptor* md = CurrentDesc(st, &viaPnp);
        add("  modele : %s%s, transport : %s", md ? md->name : "non repertorie", viaPnp ? " (deduit des noeuds PnP)" : "",
            TransportName(CurrentTransport(st)));
        if (battery_.ok)
            add("  batterie : %s, niveau %d", BatteryKindName(battery_.kind), battery_.level);
        const ReportStats& r = st.rate;
        add("Taux de rapport : %.0f Hz%s (%s)", r.estimatedHz, r.atPollLimit ? " [limite de lecture]" : "",
            r.reliable ? "fiable" : "NON fiable : bouger un stick en continu");
        add("  moyenne %.3f ms, mediane %.3f ms, min %.3f ms, p95 %.3f ms, gigue %.3f ms", r.meanIntervalMs,
            r.medianIntervalMs, r.minIntervalMs, r.p95IntervalMs, r.jitterMs);
        add("  %d etats/s, %d intervalles", r.updatesLastSecond, r.intervalSamples);
    }
    add("Boucle de lecture : %.0f Hz, pire ecart %.2f ms", st.poll.loopHz, st.poll.maxGapMs);
    const auto& pnp = pnp_.Devices();
    add("Peripheriques Xbox (PnP) : %d", static_cast<int>(pnp.size()));
    for (const PnpDevice& p : pnp)
        add("  %04X:%04X | %s | %s | service %s | %s", p.vid, p.pid, p.desc ? p.desc->name : "?", p.name.c_str(),
            p.service.c_str(), p.instanceId.c_str());
    return o;
}

// --- Parametres & Logs --------------------------------------------------------

void App::DrawAppearanceCard() {
    BeginCard("##appearance", "Apparence|INTERFACE", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    const float colW = ImGui::GetContentRegionAvail().x * 0.5f;
    ImGui::BeginGroup();
    Overline("THÈME", pal::TextFaint);
    const ThemeId themes[] = {ThemeId::Dark, ThemeId::Black, ThemeId::Light, ThemeId::System};
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (Chip(ThemeName(themes[i]), theme_ == themes[i]) && theme_ != themes[i]) {
            theme_ = themes[i];
            visualDirty_ = true;
            sessionDirty_ = true;
            Log::Get().Info(std::string("Apparence : thème ") + ThemeName(theme_) + ".");
        }
        if (ImGui::IsItemHovered()) {
            switch (themes[i]) {
                case ThemeId::Dark: ImGui::SetTooltip("Gris sombres, accent vert citron. Par défaut."); break;
                case ThemeId::Black: ImGui::SetTooltip("Fond noir pur : écrans OLED, pièce sombre."); break;
                case ThemeId::Light: ImGui::SetTooltip("Fond clair, accents assombris pour rester lisibles."); break;
                case ThemeId::System: ImGui::SetTooltip("Suit le mode clair / sombre des applications Windows."); break;
            }
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextUnformatted(theme_ == ThemeId::System
                               ? (CurrentIsLight() ? "Système : Windows est en mode clair." : "Système : Windows est en mode sombre.")
                               : "Appliqué immédiatement, conservé d'une session à l'autre.");
    ImGui::PopStyleColor();
    ImGui::EndGroup();

    ImGui::SameLine(colW);
    ImGui::BeginGroup();
    Overline("TAILLE DE L'INTERFACE", pal::TextFaint);
    const int scales[] = {90, 100, 110, 125, 150};
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine();
        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "%d %%", scales[i]);
        if (Chip(lbl, uiScalePct_ == scales[i]) && uiScalePct_ != scales[i]) {
            uiScalePct_ = scales[i];
            visualDirty_ = true;
            sessionDirty_ = true;
            Log::Get().Info("Apparence : taille de l'interface " + std::to_string(uiScalePct_) + " %.");
        }
    }
    char info[128];
    std::snprintf(info, sizeof(info), "Échelle Windows de cet écran : %.0f %% · rendu final : %.0f %%.", dpi_ * 100.f,
                  dpi_ * uiScalePct_);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextUnformatted(info);
    ImGui::TextUnformatted("Texte rendu avec FreeType, portions © The FreeType Project (www.freetype.org).");
    ImGui::PopStyleColor();
    ImGui::EndGroup();
    EndCard();
}

void App::DrawSettings(const PollerStatus& st) {
    const float gap = 12 * s_;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float half = (avail - gap) * 0.5f;
    const float keyW = 190 * s_;
    char b[160];

    DrawAppearanceCard();
    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));

    // Source d'entree.
    BeginCard("##src", "Source d'entrée|XINPUT", ImVec2(half, 0), ImGuiChildFlags_AutoResizeY);
    if (BeginKv("##srckv", keyW)) {
        const DeviceInfo& d = st.device;
        KvRow("Backend", d.backend.empty() ? "XInput 1.4" : d.backend.c_str());
        KvRow("État", st.connected ? "connectée" : "aucune manette", st.connected ? pal::Green : pal::TextDim, false);
        std::snprintf(b, sizeof(b), "%d", d.slot);
        KvRow("Slot XInput", st.connected ? b : "-");
        if (d.vidPidKnown) {
            std::snprintf(b, sizeof(b), "%04X:%04X  (v%04X)", d.vid, d.pid, d.productVersion);
            KvRow("VID:PID", b);
        } else {
            KvRow("VID:PID", "inconnus", pal::Amber);
        }
        bool viaPnp = false;
        const DeviceDescriptor* md = CurrentDesc(st, &viaPnp);
        KvRow("Modèle", md ? md->name : "non répertorié", md && md->isElite2 ? pal::Green : pal::Amber, false);
        if (viaPnp)
            KvRow("Modèle déduit de", "liste PnP (XInput donne un identifiant générique)", pal::TextDim, false);
        {
            const Transport t = CurrentTransport(st);
            KvRow("Transport", st.connected && t != Transport::Unknown ? TransportName(t) : "?");
            if (st.connected && battery_.ok) {
                std::snprintf(b, sizeof(b), "%s%s%s", BatteryKindName(battery_.kind), battery_.level >= 0 ? " · " : "",
                              battery_.level >= 0 ? BatteryLevelName(battery_.level) : "");
                KvRow("Batterie (XInput)", b, battery_.level == 0 ? pal::Red : battery_.level == 1 ? pal::Amber : pal::Text,
                      false);
            }
        }
        KvRow("Identification", d.idMethod.empty() ? "-" : d.idMethod.c_str(), pal::TextDim, false);
        if (md)
            KvRow("PID validé sur matériel", md->verified ? "oui" : "non (à confirmer sur la manette)",
                  md->verified ? pal::Green : pal::Amber, false);
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(0, 4 * s_));
    if (ImGui::Button("Copier le rapport de diagnostic")) {
        ImGui::SetClipboardText(DiagnosticReport(st).c_str());
        diagCopiedT_ = NowS();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Copie dans le presse-papiers les identifiants de la manette, la mesure du taux de rapport\n"
                          "et la liste des périphériques Xbox. À coller dans un message pour signaler un problème.\n"
                          "Aucune donnée personnelle (ni nom d'utilisateur, ni chemin de dossier).");
    if (NowS() - diagCopiedT_ < 3.0) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Green));
        ImGui::TextUnformatted("Copié.");
        ImGui::PopStyleColor();
    }
    EndCard();

    ImGui::SameLine(0, gap);

    // Boucle temps reel.
    BeginCard("##loop", "Boucle temps réel|WINDOWS", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    if (BeginKv("##loopkv", keyW)) {
        KvRow("Cible", "1000 Hz");
        std::snprintf(b, sizeof(b), "%.0f Hz", st.poll.loopHz);
        KvRow("Mesurée", b, st.poll.loopHz > 900 ? pal::Green : pal::Amber);
        std::snprintf(b, sizeof(b), "%.2f ms", st.poll.maxGapMs);
        KvRow("Pire écart (250 ms)", b, st.poll.maxGapMs > 4.0 ? pal::Amber : pal::Text);
        std::snprintf(b, sizeof(b), "%.1f µs", st.poll.avgReadUs);
        KvRow("Coût d'une lecture", b);
        KvRow("MMCSS « Games »", st.poll.mmcss ? "actif" : "indisponible", st.poll.mmcss ? pal::Green : pal::Amber,
              false);
        KvRow("Timer haute résolution", st.poll.highResTimer ? "oui" : "non",
              st.poll.highResTimer ? pal::Green : pal::Amber, false);
        std::snprintf(b, sizeof(b), "%llu", static_cast<unsigned long long>(st.poll.dropped));
        KvRow("Échantillons perdus", b, st.poll.dropped ? pal::Amber : pal::Text);
        ImGui::EndTable();
    }
    EndCard();

    // Sortie virtuelle.
    BeginCard("##out", "Sortie virtuelle & masquage", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    DrawOutputDetails(output_.Status(), keyW);
    EndCard();

    // PnP.
    BeginCard("##pnp", "Périphériques Xbox|SETUPAPI · LECTURE SEULE", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    if (ImGui::Button("Rescanner")) pnp_.RequestRescan();
    const auto devs = pnp_.Devices();
    ImGui::SameLine();
    ImGui::TextDisabled("%zu noeud(s)", devs.size());
    if (!devs.empty() &&
        ImGui::BeginTable("##pnptbl", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Nom", ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::TableSetupColumn("VID:PID", ImGuiTableColumnFlags_WidthFixed, 90 * s_);
        ImGui::TableSetupColumn("Pilote", ImGuiTableColumnFlags_WidthFixed, 120 * s_);
        ImGui::TableSetupColumn("Instance", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableHeadersRow();
        for (const auto& d : devs) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(d.name.empty() ? "(sans nom)" : d.name.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::PushFont(g_fonts.mono);
            ImGui::Text("%04X:%04X", d.vid, d.pid);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(d.service.empty() ? "-" : d.service.c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
            ImGui::TextUnformatted(d.instanceId.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    EndCard();

    DrawUpdateCard();

    // Logs.
    BeginCard("##logs", "Journal système", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    if (ImGui::Button("Exporter les logs")) {
        const auto path = Log::Get().ExportToDir(et::AppDataDir() / L"logs");
        lastExport_ = path.empty() ? std::string("Échec de l'export.") : ("Exporté : " + ToUtf8(path.wstring()));
    }
    if (!lastExport_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", lastExport_.c_str());
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Deep));
    ImGui::BeginChild("##logscroll", ImVec2(0, 220 * s_), ImGuiChildFlags_Border);
    ImGui::PushFont(g_fonts.mono);
    for (const auto& e : Log::Get().Snapshot()) {
        const uint32_t col = e.level == LogLevel::Error ? pal::Red : e.level == LogLevel::Warn ? pal::Amber : pal::TextDim;
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(col));
        ImGui::Text("[%9.3f] %-5s %s", e.t, LogLevelName(e.level), e.msg.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    EndCard();
}

void App::DrawOutputCard(ImVec2 size, const PollerStatus& st, const OutputStatus& os) {
    BeginCard("##outcard", "Sortie virtuelle", size);
    char b[96];
    const bool active = os.state == OutputState::Active;
    const bool busy = os.state == OutputState::Starting || os.state == OutputState::Stopping;

    // Bouton principal.
    if (busy) ImGui::BeginDisabled();
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, HexV4(pal::Red, 0.18f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, HexV4(pal::Red, 0.30f));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Red));
        if (ImGui::Button("Désactiver (manette native)")) EmergencyBypass();
        ImGui::PopStyleColor(3);
    } else {
        if (PrimaryButton(busy ? OutputStateName(os.state) : "Activer la sortie")) output_.RequestEnable(cloakOption_);
    }
    if (busy) ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 2 * s_));
    if (active || busy) ImGui::BeginDisabled();
    ImGui::Checkbox("Masquer l'Elite aux jeux (HidHide)", &cloakOption_);
    if (active || busy) ImGui::EndDisabled();
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 4 * s_),
                                            ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y + 4 * s_), Hex(pal::Border));
        ImGui::Dummy(ImVec2(0, 10 * s_));
    }

    // Pilotes manquants.
    if (!os.vigemInstalled) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
        ImGui::TextWrapped("ViGEmBus non installé.");
        ImGui::PopStyleColor();
    }
    if (cloakOption_ && !os.hidhideInstalled) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
        ImGui::TextWrapped("HidHide non installé : les jeux verraient deux manettes.");
        ImGui::PopStyleColor();
    }

    if (BeginKv("##outkv", 86 * s_)) {
        const SampleStats& l = st.output.latencyUs;
        if (active && l.n > 0) {
            std::snprintf(b, sizeof(b), "%.0f / %.0f µs", l.p50, l.p99);
            KvRow("Ajoutée", b, l.p99 < 1000 ? pal::Green : pal::Amber);
            std::snprintf(b, sizeof(b), "%.0f µs", l.max);
            KvRow("Max", b);
        } else {
            KvRow("Ajoutée", "-", pal::TextFaint);
        }
        std::snprintf(b, sizeof(b), "%llu", static_cast<unsigned long long>(st.output.submitted));
        KvRow("Transmis", b);
        if (st.output.failures) {
            std::snprintf(b, sizeof(b), "%llu", static_cast<unsigned long long>(st.output.failures));
            KvRow("Échecs", b, pal::Red);
        }
        ImGui::EndTable();
    }

    // Ce que voient les jeux (sonde garde-fou).
    if (active && os.probeValid) {
        const bool good = os.virtualVisibleToGames && (!os.cloakRequested || !os.eliteVisibleToGames);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(good ? pal::Green : pal::Amber));
        if (!os.virtualVisibleToGames)
            ImGui::TextWrapped("Les jeux ne voient pas encore la manette virtuelle.");
        else if (os.eliteVisibleToGames)
            ImGui::TextWrapped(os.cloakActive ? "Elite encore visible par les jeux : débranchez-la puis rebranchez-la."
                                              : "Les jeux voient l'Elite ET la virtuelle.");
        else if (os.otherVisibleToGames == 0)
            ImGui::TextWrapped("Les jeux ne voient que la manette virtuelle.");
        ImGui::PopStyleColor();
        if (os.virtualVisibleToGames && os.otherVisibleToGames > 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
            ImGui::TextWrapped("Les jeux voient aussi %d autre(s) manette(s) (non Elite, non masquée(s)).",
                               os.otherVisibleToGames);
            ImGui::PopStyleColor();
        }
    }

    if (!os.message.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(os.messageIsError ? pal::Red : pal::TextDim));
        ImGui::TextWrapped("%s", os.message.c_str());
        ImGui::PopStyleColor();
    }
    if (os.needsElevation && !os.elevated) {
        if (ImGui::Button("Relancer en administrateur", ImVec2(-1, 0))) wantRelaunchAdmin_ = true;
    }
    EndCard();
}

void App::DrawOutputDetails(const OutputStatus& os, float keyW) {
    char b[96];
    std::error_code ec;
    const bool guard = std::filesystem::exists(ExeDir() / "EliteTuneGuard.exe", ec);
    if (BeginKv("##outdet", keyW)) {
        KvRow("État", OutputStateName(os.state),
              os.state == OutputState::Active  ? pal::Green
              : os.state == OutputState::Error ? pal::Red
                                               : pal::TextDim,
              false);
        KvRow("ViGEmBus", os.vigemInstalled ? "installé (pilote signé, projet archivé)" : "absent",
              os.vigemInstalled ? pal::Text : pal::Amber, false);
        KvRow("HidHide", os.hidhideInstalled ? os.hidhidePath.c_str() : "absent",
              os.hidhideInstalled ? pal::Text : pal::Amber);
        KvRow("Droits administrateur", os.elevated ? "oui" : "non", pal::Text, false);
        KvRow("Garde-fou", guard ? "EliteTuneGuard.exe présent" : "absent : pas de restauration après plantage",
              guard ? pal::Green : pal::Red, false);
        std::snprintf(b, sizeof(b), "%d", os.virtualSlot);
        KvRow("Slot XInput virtuel", os.virtualSlot >= 0 ? b : "-");
        KvRow("Masquage HidHide", os.cloakActive ? "actif (posé par EliteTune)" : "inactif",
              os.cloakActive ? pal::Green : pal::TextDim, false);
        ImGui::EndTable();
    }
    if (!os.hiddenByUs.empty()) {
        SectionLabel("PÉRIPHÉRIQUES MASQUÉS PAR ELITETUNE (retirés à la désactivation)");
        ImGui::PushFont(g_fonts.mono);
        for (const auto& d : os.hiddenByUs) ImGui::TextUnformatted(d.c_str());
        ImGui::PopFont();
    }
    if (os.probeValid) {
        SectionLabel("CE QUE VOIT UN JEU (sonde : processus non autorisé dans HidHide)");
        ImGui::PushFont(g_fonts.mono);
        if (os.probe.empty()) ImGui::TextDisabled("aucune manette XInput");
        for (const auto& p : os.probe) {
            const DeviceDescriptor* d = p.vidPidKnown ? FindDescriptor(p.vid, p.pid) : nullptr;
            const bool isVirtual = p.slot == os.virtualSlot;
            ImGui::Text("slot %d  %04X:%04X  %s", p.slot, p.vid, p.pid,
                        isVirtual ? "manette virtuelle EliteTune" : d ? d->name : "?");
        }
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, 4 * s_));
    if (ImGui::Button("Restaurer HidHide (état résiduel)")) output_.RequestRestoreHidHide();
    ImGui::SameLine();
    ImGui::TextDisabled("Ne retire que ce qu'EliteTune a ajouté.");
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("Risque anti-cheat non nul (Ricochet, BattlEye) : pilotes publics et signés, aucune injection "
                       "dans les jeux, mais rien ne garantit qu'une manette virtuelle ne soit pas signalée.");
    ImGui::PopStyleColor();
}

// --- Legende des radars : calques commutables --------------------------------------

void App::DrawLayerLegend(bool engineOn) {
    struct Item {
        const char* label;
        bool* flag;
        uint32_t col;
        int shape;  // 0 anneau, 1 point plein, 2 carre, 3 grille
        bool enabled;
        const char* tip;
    };
    const Item items[] = {
        {"Brut", &layers_.raw, pal::Cyan, 0, true, "Position lue sur la manette, et sa traînée."},
        {engineOn ? "Traité" : "Traité (désactivé)", &layers_.out, pal::Green, 1, engineOn,
         "Position envoyée à la manette virtuelle, calculée par le même moteur que la boucle 1 kHz."},
        {"Zones", &layers_.zones, pal::Amber, 2, engineOn,
         "Deadzone intérieure et limite de saturation, dessinées dans l'espace d'entrée."},
        {"Grille", &layers_.grid, pal::Green, 3, engineOn,
         "Où arrivent, après traitement, des cercles d'entrée (20 à 100 %) et des rayons tous les 15°."},
    };
    // Puces cliquables, a la suite du curseur courant.
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    const float mark = 16 * s_, h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool first = true;
    for (const Item& it : items) {
        if (!first) ImGui::SameLine(0, 6 * s_);
        first = false;
        const float w = pad.x * 2 + mark + ImGui::CalcTextSize(it.label).x;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::PushID(it.label);
        if (ImGui::InvisibleButton("##lg", ImVec2(w, h)) && it.enabled) *it.flag = !*it.flag;
        const bool hov = ImGui::IsItemHovered();
        if (hov)
            ImGui::SetTooltip("%s%s", it.tip, it.enabled ? "\nClic : afficher / masquer." : "\nActivez le traitement.");
        ImGui::PopID();

        const bool on = it.enabled && *it.flag;
        dl->AddRectFilled(p0, p0 + ImVec2(w, h), Hex(hov && it.enabled ? pal::ControlHover : pal::Control),
                          ImGui::GetStyle().FrameRounding);
        const float x = p0.x + pad.x, y = p0.y + pad.y;
        const float lineH = ImGui::GetTextLineHeight();
        const ImU32 c = Hex(it.col, on ? 255 : 70);
        const ImVec2 m(x + 5 * s_, y + lineH * 0.5f);
        const float r = 4.5f * s_;
        switch (it.shape) {
            case 0: dl->AddCircle(m, r, c, 16, 1.5f); break;
            case 1: dl->AddCircleFilled(m, r, c, 16); break;
            case 2: dl->AddRect(m - ImVec2(r, r), m + ImVec2(r, r), c, 1.f, 0, 1.5f); break;
            default:
                dl->AddCircle(m, r, c, 16, 1.f);
                dl->AddLine(m - ImVec2(r, 0), m + ImVec2(r, 0), c);
                dl->AddLine(m - ImVec2(0, r), m + ImVec2(0, r), c);
                break;
        }
        dl->AddText(ImVec2(x + mark, y), Hex(on ? pal::TextStrong : pal::TextFaint), it.label);
    }
}

// --- Stick Tuning (P2) -----------------------------------------------------------

StickParams App::DefaultStick() {
    StickParams p;
    p.gate = Gate::Radial;
    p.inner = 0.05f;
    p.outer = 0.02f;
    p.Sanitize();
    return p;
}

void App::PushEngine() {
    if (linkSticks_) {
        if (tuneLeft_)
            engineCfg_.right = engineCfg_.left;
        else
            engineCfg_.left = engineCfg_.right;
    }
    if (linkTriggers_) {
        if (tuneLt_)
            engineCfg_.rt = engineCfg_.lt;
        else
            engineCfg_.lt = engineCfg_.rt;
    }
    engineCfg_.Sanitize();
    engineVersion_ = poller_.SetEngineConfig(engineCfg_);
    LogEngineChanges(loggedCfg_, engineCfg_);
    loggedCfg_ = engineCfg_;
    sessionDirty_ = true;
}

void App::DrawTuning(const PollerStatus& st) {
    const float gap = 12 * s_;
    const bool live = st.connected && haveSample_;
    const OutputStatus os = output_.Status();
    bool changed = false;

    BeginCard("##tuneTop", "Moteur de traitement", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    {
        // Etat du moteur, a droite du titre.
        // Mode de chaque stick ; meme mode des deux cotes : un seul libelle, sinon « G : … · D : … ».
        auto mode = [](const StickParams& s) -> std::string {
            if (s.Bypassed()) return "Pure Raw · bypass";
            if (s.pureRaw) return "Raw + Courbe + RC";
            return s.rc.enabled ? "Traitement · RC" : "Traitement actif";
        };
        const std::string ml = mode(engineCfg_.left), mr = mode(engineCfg_.right);
        const std::string lblS = !engineCfg_.enabled ? std::string("Pure Raw · bypass")
                                 : ml == mr         ? ml
                                                    : "G : " + ml + "  ·  D : " + mr;
        const char* lbl = lblS.c_str();
        const ImVec2 bs = BadgeSize(lbl);
        const ImVec2 cur = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() - 16 * s_ - bs.x, 12 * s_));
        Badge(lbl, StyleFor(engineCfg_.enabled ? pal::Green : pal::Amber));
        ImGui::SetCursorPos(cur);
    }
    changed |= ChipCheck("Traitement actif", &engineCfg_.enabled);
    ImGui::SameLine(0, 28 * s_);
    if (Chip("Stick gauche", !tuneTriggers_ && tuneLeft_)) {
        tuneTriggers_ = false;
        tuneLeft_ = true;
    }
    ImGui::SameLine();
    if (Chip("Stick droit", !tuneTriggers_ && !tuneLeft_)) {
        tuneTriggers_ = false;
        tuneLeft_ = false;
    }
    ImGui::SameLine();
    if (Chip("Gâchettes", tuneTriggers_)) tuneTriggers_ = true;
    ImGui::SameLine(0, 28 * s_);
    bool& link = tuneTriggers_ ? linkTriggers_ : linkSticks_;
    if (ChipCheck(tuneTriggers_ ? "Lier LT / RT" : "Lier gauche / droite", &link) && link) changed = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Tant que c'est coché, chaque modification est recopiée sur l'autre %s.",
                          tuneTriggers_ ? "gâchette" : "stick");
    ImGui::SameLine();
    if (ImGui::Button("Copier vers l'autre")) {
        if (tuneTriggers_)
            (tuneLt_ ? engineCfg_.rt : engineCfg_.lt) = tuneLt_ ? engineCfg_.lt : engineCfg_.rt;
        else
            (tuneLeft_ ? engineCfg_.right : engineCfg_.left) = tuneLeft_ ? engineCfg_.left : engineCfg_.right;
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Copie une fois les réglages affichés vers l'autre %s.", tuneTriggers_ ? "gâchette" : "stick");
    ImGui::SameLine(0, 28 * s_);
    if (ImGui::Button("Valeurs par défaut")) {
        engineCfg_.left = engineCfg_.right = DefaultStick();
        engineCfg_.lt = engineCfg_.rt = TriggerParams{};
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sticks : Radial, 5 %% / 2 %%. Gâchettes : course inchangée.");

    const bool applied = st.output.engineVersion == engineVersion_;
    const bool outActive = os.state == OutputState::Active;
    uint32_t col = pal::TextFaint;
    const char* msg;
    if (!engineCfg_.enabled) {
        msg = "Pure Raw : la manette virtuelle reçoit le brut, bit pour bit (aucune deadzone, courbe ni filtre).";
    } else if (!outActive) {
        col = pal::Amber;
        msg = "Aperçu seulement : la sortie virtuelle est inactive, les jeux reçoivent la manette native (non traitée).";
    } else if (!applied) {
        col = pal::Amber;
        msg = "Application en cours…";
    } else {
        col = pal::Green;
        msg = "Appliqué à la manette virtuelle, dans le même cycle que la lecture (1 kHz).";
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(col));
    ImGui::TextWrapped("%s", msg);
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("Rien n'est écrit dans la manette. Réglages conservés automatiquement d'une session à l'autre ; "
                       "pour les nommer, page Profils. Transformation de la position de chaque stick (et lissage RC "
                       "si activé) : aucune macro, aucun anti-recul.");
    ImGui::PopStyleColor();
    EndCard();
    if (changed) PushEngine();

    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (tuneTriggers_) {
        DrawTriggerTuning(live, avail);
        return;
    }
    const float leftW = std::clamp(avail.y * 0.92f, 300 * s_, avail.x * 0.48f);

    StickParams& p = tuneLeft_ ? engineCfg_.left : engineCfg_.right;
    const int16_t rx = tuneLeft_ ? latest_.lx : latest_.rx;
    const int16_t ry = tuneLeft_ ? latest_.ly : latest_.ry;
    const Vec2 raw = NormalizeStick(rx, ry);
    const Vec2 out = LiveOut(tuneLeft_, raw, p);

    BeginCard("##tuneRadar", tuneLeft_ ? "Stick gauche|APERÇU" : "Stick droit|APERÇU", ImVec2(leftW, avail.y));
    DrawLayerLegend(true);
    {
        const ImVec2 in = ImGui::GetContentRegionAvail();
        const float textH = ImGui::GetTextLineHeightWithSpacing() * 3.2f;
        const float sz = std::max(140 * s_, std::min(in.x, in.y - textH));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (in.x - sz) * 0.5f);
        RadarInput ri;
        ri.raw = raw;
        ri.out = out;
        ri.showOut = true;  // apercu toujours visible ici, meme moteur desactive
        ri.trail = tuneLeft_ ? &trailL_ : &trailR_;
        // Trainee traitee calculee ici avec les reglages affiches (meme moteur desactive : apercu).
        tuneTrail_.clear();
        for (const Vec2& v : *ri.trail) tuneTrail_.push_back(ProcessStick(v, p));
        ri.outTrail = &tuneTrail_;
        ri.connected = live;
        ri.params = p.pureRaw ? nullptr : &p;  // Pure Raw (+ RC) : aucune deadzone appliquee, rien a dessiner
        ri.layers = layers_;
        Radar("##radarTune", sz, ri);

        ImGui::PushFont(g_fonts.mono);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(live ? pal::Cyan : pal::TextFaint));
        ImGui::Text("brut    %+7d %+7d   %6.2f %%", live ? rx : 0, live ? ry : 0, live ? Magnitude(raw) * 100.f : 0.f);
        ImGui::PopStyleColor();
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(live ? pal::Green : pal::TextFaint));
        ImGui::Text("traité  %+7d %+7d   %6.2f %%", live ? DenormalizeAxis(out.x) : 0, live ? DenormalizeAxis(out.y) : 0,
                    live ? Magnitude(out) * 100.f : 0.f);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
        ImGui::TextUnformatted(p.RawModeActive() && engineCfg_.enabled
                                   ? "Raw + Courbe + RC : brut, filtre RC (si coché) et courbe, sans deadzone."
                               : p.pureRaw            ? "Pure Raw : brut et traité sont superposés."
                               : !engineCfg_.enabled ? "Aperçu : le traitement est désactivé (Pure Raw)."
                               : p.rc.enabled        ? "Point vert : sortie filtrée réelle ; traînée sans filtre RC."
                                                     : "Ambre : deadzone et limite de saturation (espace d'entrée).");
        ImGui::PopStyleColor();
    }
    EndCard();

    ImGui::SameLine(0, gap);
    BeginCard("##tuneParams", "Réglages", ImVec2(0, avail.y));
    // Zone defilante : Mode + Gate + Deadzones + Filtre RC + Courbe ne tiennent pas toujours en
    // hauteur (petite fenetre) ; la carte elle-meme ne defile pas, la courbe serait coupee.
    {
        const float curveMin = 230 * s_;  // hauteur visible minimale reservee a la courbe
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));  // meme fond que la carte
        ImGui::BeginChild("##stickParamsScroll", ImVec2(0, 0), ImGuiChildFlags_None);
        ImGui::PopStyleColor();
        const float viewH = ImGui::GetContentRegionAvail().y;
        if (DrawStickParams(p, raw, live, std::max(curveMin, viewH * 0.45f))) PushEngine();
        ImGui::EndChild();
    }
    EndCard();
}

void App::DrawTriggerTuning(bool live, ImVec2 avail) {
    const float gap = 12 * s_;
    const float leftW = std::clamp(avail.x * 0.42f, 300 * s_, avail.x * 0.48f);

    BeginCard("##trigViz", "Gâchettes|BRUT → TRAITÉ", ImVec2(leftW, avail.y));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto block = [&](const char* name, uint8_t rawV, const TriggerParams& p, bool selected) {
        const uint8_t outV = ProcessTrigger(rawV, p);
        ImGui::Dummy(ImVec2(0, 8 * s_));
        ImGui::PushFont(g_fonts.uiBold);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(selected ? pal::Text : pal::TextDim));
        ImGui::TextUnformatted(name);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        const float W = ImGui::GetContentRegionAvail().x, H = 22 * s_;
        auto bar = [&](float frac, uint32_t col, bool zones) {
            const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1 = p0 + ImVec2(W, H);
            dl->AddRectFilled(p0, p1, Hex(pal::Deep), 4.f);
            if (zones) {  // debut ignore et fin de course deja a 100 %, en ambre
                if (p.inner > 0.f) dl->AddRectFilled(p0, ImVec2(p0.x + W * p.inner, p1.y), Hex(pal::Amber, 45), 4.f);
                if (p.outer > 0.f) dl->AddRectFilled(ImVec2(p1.x - W * p.outer, p0.y), p1, Hex(pal::Amber, 45), 4.f);
            }
            if (frac > 0.f) dl->AddRectFilled(p0, ImVec2(p0.x + W * frac, p1.y), Hex(col, 200), 4.f);
            dl->AddRect(p0, p1, Hex(pal::Border), 4.f);
            ImGui::Dummy(ImVec2(W, H));
        };
        bar(live ? rawV / 255.f : 0.f, rawV >= 255 ? pal::Red : pal::Cyan, true);
        bar(live ? outV / 255.f : 0.f, pal::Green, false);
        ImGui::PushFont(g_fonts.mono);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(live ? pal::Cyan : pal::TextFaint));
        ImGui::Text("brut   %3u  %5.1f %%", live ? rawV : 0, live ? rawV / 2.55f : 0.f);
        ImGui::PopStyleColor();
        ImGui::SameLine(0, 24 * s_);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(live ? pal::Green : pal::TextFaint));
        ImGui::Text("traité %3u  %5.1f %%", live ? outV : 0, live ? outV / 2.55f : 0.f);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    };
    block("LT", latest_.lt, engineCfg_.lt, tuneLt_);
    block("RT", latest_.rt, engineCfg_.rt, !tuneLt_);
    ImGui::Dummy(ImVec2(0, 10 * s_));
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("Barre du haut : course brute, zones ambre = début ignoré et fin de course déjà à 100 %%. "
                       "Barre du bas : valeur envoyée à la manette virtuelle.");
    ImGui::Dummy(ImVec2(0, 4 * s_));
    ImGui::TextWrapped("Les crans de gâchette (trigger locks) de l'Elite agissent dans la manette, avant EliteTune. "
                       "Vérifiez sur la barre brute la course réellement rapportée dans chaque position.");
    if (!engineCfg_.enabled) {
        ImGui::Dummy(ImVec2(0, 4 * s_));
        ImGui::TextWrapped("Aperçu : le traitement est désactivé.");
    }
    ImGui::PopStyleColor();
    EndCard();

    ImGui::SameLine(0, gap);
    BeginCard("##trigParams", "Réglages", ImVec2(0, avail.y));
    if (Chip("LT (gauche)", tuneLt_)) tuneLt_ = true;
    ImGui::SameLine(0, 18 * s_);
    if (Chip("RT (droite)", !tuneLt_)) tuneLt_ = false;
    TriggerParams& p = tuneLt_ ? engineCfg_.lt : engineCfg_.rt;
    bool ch = false;
    ImGui::Dummy(ImVec2(0, 6 * s_));
    SectionLabel("COURSE");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 130 * s_);
    auto pct = [&](const char* label, float& v, float maxPct, const char* tip) {
        float x = v * 100.f;
        if (ThinSlider(label, &x, 0.f, maxPct, "%.1f %%", 120 * s_)) {
            v = x / 100.f;
            ch = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    };
    pct("Début ignoré", p.inner, 30.f, "Début de course sans effet : évite les pressions involontaires.");
    pct("Fin à 100 %", p.outer, 30.f, "Fin de course où la sortie est déjà à 100 % : tir complet sans enfoncer à fond.");
    pct("Anti-deadzone", p.antiDeadzone, 40.f,
        "Sortie minimale dès le début ignoré franchi, pour passer la deadzone de gâchette du jeu.");
    ImGui::PopItemWidth();

    const uint8_t rawV = tuneLt_ ? latest_.lt : latest_.rt;
    float marker = -1.f;
    const float x = rawV / 255.f;
    if (live && x > p.inner) marker = std::clamp((x - p.inner) / (1.f - p.inner - p.outer), 0.f, 1.f);
    ch |= DrawCurveSection(p.curve, marker);
    if (ch) PushEngine();
    EndCard();
}

bool App::DrawStickParams(StickParams& p, Vec2 raw, bool live, float curveH) {
    bool ch = false;
    SectionLabel("MODE");
    const bool modeRawRc = p.pureRaw && p.rawRc;
    if (Chip("Traitement", !p.pureRaw)) {
        p.pureRaw = p.rawRc = false;
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Gate, deadzones, filtre RC et courbe de réponse appliqués (réglages ci-dessous).");
    ImGui::SameLine();
    if (Chip("Pure Raw", p.pureRaw && !p.rawRc)) {
        p.pureRaw = true;
        p.rawRc = false;
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Bypass complet : sortie = entrée brute, bit pour bit. Ni centre, ni deadzone, ni\n"
                          "anti-deadzone, ni gate, ni courbe, ni filtre. Vos réglages sont conservés mais ignorés.");
    ImGui::SameLine();
    if (Chip("Raw + Courbe + RC", modeRawRc)) {
        p.pureRaw = p.rawRc = true;  // filtre RC laisse tel quel (desactive par defaut)
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Brut + courbe concave / convexe + filtre RC facultatif. Deadzones à 0 %%, pas de gate,\n"
                          "pas de courbe à points : le jeu garde ses propres réglages.");
    if (p.pureRaw) {
        ImGui::Dummy(ImVec2(0, 2 * s_));  // badge et detail sur leur propre ligne : jamais coupes
        const bool on = p.RawModeActive();
        Badge(on ? "RAW + COURBE + RC ACTIF" : "PURE RAW ACTIF", StyleFor(pal::Green));
        ImGui::SameLine(0, 10 * s_);
        char d[96];
        if (on && p.expo != 0.f && p.rc.enabled)
            std::snprintf(d, sizeof(d), "courbe %+.1f · RC %.0f Hz %s", p.expo * 10.f, p.rc.cutoffHz,
                          p.rawStage == RcStage::PreCurve ? "avant courbe" : "après courbe");
        else if (on && p.expo != 0.f)
            std::snprintf(d, sizeof(d), "courbe %+.1f · RC désactivé", p.expo * 10.f);
        else if (on)
            std::snprintf(d, sizeof(d), "courbe linéaire · RC %.0f Hz", p.rc.cutoffHz);
        else
            std::snprintf(d, sizeof(d), "%s", modeRawRc ? "courbe 0 et filtre décoché : brut tel quel"
                                                        : "brut transmis tel quel");
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(modeRawRc && !on ? pal::Amber : pal::TextDim));
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", d);
        ImGui::PopStyleColor();
    }
    // Raw + Courbe + RC : les blocs inactifs montrent les valeurs reellement appliquees (0 %, lineaire),
    // sans effacer les reglages enregistres (retrouves en revenant au mode Traitement).
    StickParams view = p;
    if (modeRawRc) {
        view.inner = view.outer = view.antiDeadzone = 0.f;
        view.center = {};
        view.curve = Curve::Linear();
    }
    StickParams& g = modeRawRc ? view : p;
    ImGui::Dummy(ImVec2(0, 6 * s_));
    ImGui::BeginDisabled(p.pureRaw);
    SectionLabel("GATE");
    const Gate gates[] = {Gate::Radial, Gate::Square, Gate::RoundDiagonal};
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0, 18 * s_);
        if (Chip(GateName(gates[i]), g.gate == gates[i])) {
            g.gate = gates[i];
            ch = true;
        }
    }
    const char* desc = "";
    switch (g.gate) {
        case Gate::Radial:
            desc = "Deadzone ronde, angle conservé. Sortie en disque : en diagonale, chaque axe plafonne à 71 %.";
            break;
        case Gate::Square:
            desc = "Deadzone par axe (croix morte autour des axes). Diagonales à 100 % ; angle déformé près des axes.";
            break;
        case Gate::RoundDiagonal:
            desc = "Deadzone ronde puis projection disque → carré : diagonales à 100 % sans croix morte. "
                   "Légère déformation d'angle entre axes et diagonales.";
            break;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("%s", desc);
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0, 6 * s_));
    SectionLabel("DEADZONES");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 130 * s_);
    auto pct = [&](const char* label, float& v, float maxPct, const char* tip) {
        float x = v * 100.f;
        if (ThinSlider(label, &x, 0.f, maxPct, "%.1f %%", 120 * s_)) {
            v = x / 100.f;
            ch = true;
        }
        if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    };
    pct("Intérieure", g.inner, 30.f, "Zone centrale sans sortie : absorbe le bruit et le drift au repos.");
    pct("Extérieure", g.outer, 20.f, "Bord où la sortie est déjà à 100 % : garantit d'atteindre le maximum.");
    pct("Anti-deadzone", g.antiDeadzone, 40.f,
        "Sortie minimale dès la sortie de la deadzone, pour franchir la deadzone du jeu.\n"
        "Mieux : régler la deadzone du jeu au minimum plutôt que d'empiler les deux.");
    if (modeRawRc) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
        ImGui::TextWrapped("Raw + Courbe + RC : deadzones à 0 %% et courbe à points linéaire, imposées. Vos "
                           "réglages sont conservés et reviennent en mode Traitement.");
        ImGui::PopStyleColor();
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, 6 * s_));
    // Filtre RC : actif en mode Traitement et en Raw + Courbe + RC ; ignore en Pure Raw (bypass).
    ImGui::BeginDisabled(p.pureRaw && !p.rawRc);
    SectionLabel("FILTRE RC (PASSE-BAS 1ER ORDRE)");
    ch |= ChipCheck("Filtre RC", &p.rc.enabled);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Lisse le micro-jitter du capteur. Contrepartie : un retard, d'autant plus grand que\n"
                          "la fréquence de coupure est basse. Calculé à 1 kHz avec le temps réel entre deux cycles.");
    ImGui::SameLine(0, 18 * s_);
    // Place du filtre : propre a chaque mode (Traitement : apres courbe par defaut ; Raw + Courbe + RC :
    // avant la courbe exposant par defaut, pour ne pas amplifier le bruit).
    ImGui::BeginDisabled(!p.rc.enabled);
    RcStage& stg = p.pureRaw ? p.rawStage : p.rc.stage;
    if (Chip("Avant courbe", stg == RcStage::PreCurve)) {
        stg = RcStage::PreCurve;
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(p.pureRaw ? "Par défaut dans ce mode. Lisse le brut, puis applique la courbe : les micro-mouvements\n"
                                      "sont amplifiés, mais pas le micro-bruit déjà lissé."
                                    : "Filtre la position après la deadzone, avant la courbe : le jitter est lissé avant\n"
                                      "d'être amplifié par une courbe raide. Retard ressenti variable selon la pente.");
    ImGui::SameLine();
    if (Chip("Après courbe", stg == RcStage::PostCurve)) {
        stg = RcStage::PostCurve;
        ch = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(p.pureRaw ? "Applique la courbe au brut, puis lisse la sortie : retard égal partout, mais le bruit\n"
                                      "est amplifié par la courbe avant d'être lissé."
                                    : "Par défaut. Filtre la sortie finale envoyée au jeu : retard égal partout.");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!p.rc.enabled);
    {
        float fc = p.rc.cutoffHz;
        if (ThinSlider("Coupure", &fc, RcFilterParams::kMinHz, RcFilterParams::kMaxHz, "%.0f Hz", 120 * s_)) {
            p.rc.cutoffHz = fc;
            ch = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Fréquence de coupure fc : au-dessus, les variations sont atténuées.\n"
                              "Les mouvements volontaires du pouce restent en général sous 10-15 Hz.");
        const RcInfo inf = ComputeRcInfo(p.rc.cutoffHz);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(p.rc.enabled ? pal::TextDim : pal::TextFaint));
        ImGui::TextWrapped("Retard estimé : %.1f ms (τ, mouvement lent) · %.2f ms à %.0f Hz (déphasage -45°) · "
                           "95 %% d'un échelon en %.1f ms.",
                           inf.tauMs, inf.delayAtFcMs, p.rc.cutoffHz, inf.settle95Ms);
        ImGui::PopStyleColor();
    }
    ImGui::EndDisabled();  // !rc.enabled
    ImGui::EndDisabled();  // Pure Raw (bypass)

    // Courbe exposant : separee du filtre RC, active en Traitement et en Raw + Courbe + RC.
    ImGui::Dummy(ImVec2(0, 6 * s_));
    ImGui::BeginDisabled(p.pureRaw && !p.rawRc);
    SectionLabel("COURBE CONCAVE / CONVEXE");
    {
        // Affiche de -10 a +10 (pas de 0,1) ; enregistre de -1 a +1 (c = valeur / 10).
        float e = p.expo * 10.f;
        if (ThinSlider("Courbe", &e, kExpoMin * 10.f, kExpoMax * 10.f, "%+.1f", 120 * s_)) {
            e = std::round(e * 10.f) / 10.f;
            p.expo = std::fabs(e) < 0.05f ? 0.f : e / 10.f;  // aimant sur 0 : lineaire exact
            ch = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Négatif : concave, amplifie les petits mouvements au centre (y = x^p, p < 1).\n"
                              "0 : linéaire. Positif : convexe, adoucit le centre (p > 1). Maj : réglage fin.");
        const double pw = ExpoPower(p.expo);
        const float y10 = ApplyExpo(0.10f, p.expo), y25 = ApplyExpo(0.25f, p.expo);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(p.expo < 0.f ? pal::Green : p.expo > 0.f ? pal::Cyan : pal::TextDim));
        ImGui::TextWrapped("%s · p = %.3f · 10 %% du stick → %.1f %% · 25 %% → %.1f %% · 100 %% → 100 %%",
                           p.expo < 0.f ? "Concave" : p.expo > 0.f ? "Convexe" : "Linéaire", pw, y10 * 100.f,
                           y25 * 100.f);
        ImGui::PopStyleColor();
        if (p.expo != 0.f && ImGui::SmallButton("Revenir au linéaire (0)")) {
            p.expo = 0.f;
            ch = true;
        }
        if (p.expo < 0.f && p.pureRaw) {
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
            ImGui::TextWrapped("Sans deadzone, une courbe concave amplifie aussi le drift au repos : gardez une "
                               "deadzone dans le jeu.");
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndDisabled();
    ImGui::PopItemWidth();

    ImGui::Dummy(ImVec2(0, 6 * s_));
    ImGui::BeginDisabled(p.pureRaw);
    float marker = -1.f;
    if (live) {
        const Vec2 v{raw.x - g.center.x, raw.y - g.center.y};
        const float r = g.gate == Gate::Square ? std::max(std::fabs(v.x), std::fabs(v.y)) : Magnitude(v);
        if (r > g.inner) marker = std::clamp((r - g.inner) / (1.f - g.inner - g.outer), 0.f, 1.f);
    }
    ch |= DrawCurveSection(g.curve, marker, curveH, p.Bypassed() ? 0.f : p.expo);
    ImGui::EndDisabled();
    return ch;
}

bool App::DrawCurveSection(Curve& c, float marker, float minH, float expo) {
    bool ch = false;
    ImGui::Dummy(ImVec2(0, 6 * s_));
    SectionLabel("COURBE DE RÉPONSE");
    struct Preset {
        const char* name;
        float mid;
    };
    const Preset presets[] = {{"Linéaire", 0.5f}, {"Précision", 0.36f}, {"Très précis", 0.25f}, {"Réactif", 0.64f}};
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::SmallButton(presets[i].name)) {
            c = presets[i].mid == 0.5f ? Curve::Linear() : Curve::ThreePoint(presets[i].mid);
            ch = true;
        }
    }
    ImGui::SameLine(0, 18 * s_);
    if (ImGui::SmallButton("+ point") && c.count < Curve::kMaxPoints) {
        int k = 0;  // inserer au milieu du plus grand intervalle
        for (int i = 1; i + 1 < c.count; ++i)
            if (c.pts[i + 1].x - c.pts[i].x > c.pts[k + 1].x - c.pts[k].x) k = i;
        const float x = 0.5f * (c.pts[k].x + c.pts[k + 1].x);
        const float y = c.Eval(x);
        for (int i = c.count; i > k + 1; --i) c.pts[i] = c.pts[i - 1];
        c.pts[k + 1] = {x, y};
        ++c.count;
        c.Prepare();
        ch = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("- point") && c.count > 2) {
        // Retire le point interieur le plus proche de la droite qui relie ses voisins.
        int best = c.count - 2;
        float bestErr = 1e9f;
        for (int i = 1; i + 1 < c.count; ++i) {
            const Vec2 a = c.pts[i - 1], b = c.pts[i + 1], m = c.pts[i];
            const float t = (m.x - a.x) / (b.x - a.x);
            const float err = std::fabs(a.y + t * (b.y - a.y) - m.y);
            if (err < bestErr) {
                bestErr = err;
                best = i;
            }
        }
        for (int i = best; i + 1 < c.count; ++i) c.pts[i] = c.pts[i + 1];
        --c.count;
        c.Prepare();
        ch = true;
    }

    // Graphe a gauche, saisie numerique des points a droite (precision au millieme).
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    const float h = std::max(std::max(160 * s_, minH), rest.y - ImGui::GetTextLineHeightWithSpacing() * 1.4f);
    const float listW = 190 * s_;
    const float plotW = std::min(rest.x - listW - 12 * s_, h * 1.25f);
    ch |= DrawCurveEditor(c, marker, ImVec2(std::max(160 * s_, plotW), h), expo);
    ImGui::SameLine(0, 12 * s_);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##pts", ImVec2(listW, h), ImGuiChildFlags_None);
    ImGui::PopStyleColor();
    SectionLabel("POINTS  entrée → sortie");
    bool edited = false;
    ImGui::PushFont(g_fonts.mono);
    for (int i = 0; i < c.count; ++i) {
        ImGui::PushID(i);
        float v[2] = {c.pts[i].x * 100.f, c.pts[i].y * 100.f};
        ImGui::SetNextItemWidth(-1);
        if (i == 0) {
            ImGui::BeginDisabled();  // origine imposee : pas de sortie au repos
            ImGui::DragFloat2("##p", v, 0.f, 0.f, 0.f, "%.1f");
            ImGui::EndDisabled();
        } else if (ImGui::DragFloat2("##p", v, 0.1f, 0.f, 100.f, "%.1f", ImGuiSliderFlags_AlwaysClamp)) {
            const float lo = c.pts[i - 1].x * 100.f + 1.f;
            const float hi = i + 1 < c.count ? c.pts[i + 1].x * 100.f - 1.f : 100.f;
            c.pts[i] = {std::clamp(v[0], lo, hi) / 100.f, v[1] / 100.f};
            edited = true;
        }
        if (ImGui::IsItemHovered() && i > 0)
            ImGui::SetTooltip("Glisser, ou Ctrl+clic pour saisir une valeur (en %%).");
        ImGui::PopID();
    }
    ImGui::PopFont();
    ImGui::EndChild();
    if (edited) {
        c.Prepare();
        ch = true;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextUnformatted("Glisser les points ambre ou les saisir. Interpolation monotone : la sortie ne recule jamais.");
    ImGui::PopStyleColor();
    return ch;
}

bool App::DrawCurveEditor(Curve& c, float marker, ImVec2 size, float expo) {
    bool ch = false;
    if (!ImPlot::BeginPlot("##curve", size, ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoLegend |
                                                ImPlotFlags_NoMouseText))
        return false;
    ImPlot::SetupAxes("entrée (après deadzone)", "sortie", ImPlotAxisFlags_Lock, ImPlotAxisFlags_Lock);
    ImPlot::SetupAxesLimits(-0.02, 1.02, -0.02, 1.02, ImPlotCond_Always);

    const double idv[2] = {0.0, 1.0};
    ImPlot::SetNextLineStyle(HexV4(pal::TextFaint), 1.f);
    ImPlot::PlotLine("##id", idv, idv, 2);

    // Vert : courbe resultante (courbe a points puis exposant). Si l'exposant est actif, la courbe a
    // points seule (celle des poignees ambre) reste dessinee en fin.
    static double xs[129], ys[129], ps[129];
    for (int i = 0; i <= 128; ++i) {
        xs[i] = i / 128.0;
        ps[i] = c.Eval(static_cast<float>(xs[i]));
        ys[i] = ApplyExpo(static_cast<float>(ps[i]), expo);
    }
    if (expo != 0.f) {
        ImPlot::SetNextLineStyle(HexV4(pal::Amber), 1.f);
        ImPlot::PlotLine("##pts", xs, ps, 129);
    }
    ImPlot::SetNextLineStyle(HexV4(pal::Green), 2.f);
    ImPlot::PlotLine("##c", xs, ys, 129);

    if (marker >= 0.f) {
        const double mx = marker, my = ApplyExpo(c.Eval(marker), expo);
        ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 5.f, HexV4(pal::Cyan), 1.f, HexV4(pal::Cyan));
        ImPlot::PlotScatter("##m", &mx, &my, 1);
    }

    for (int i = 1; i < c.count; ++i) {
        double x = c.pts[i].x, y = c.pts[i].y;
        if (ImPlot::DragPoint(i, &x, &y, HexV4(pal::Amber), 5.f)) {
            const bool last = i == c.count - 1;
            const double lo = c.pts[i - 1].x + 0.01;
            const double hi = last ? 1.0 : c.pts[i + 1].x - 0.01;
            c.pts[i] = {static_cast<float>(std::clamp(x, lo, hi)), static_cast<float>(std::clamp(y, 0.0, 1.0))};
            ch = true;
        }
    }
    ImPlot::EndPlot();
    if (ch) c.Prepare();
    return ch;
}

// --- Tests & Diagnostic (P5) ---------------------------------------------------------

void App::DiagStart() {
    rest_.Reset();
    ret_.Reset();
    circ_.Reset();
    res_.Reset();
    diagRunning_ = true;
    diagStart_ = NowS();
}

void App::DiagApply(const char* what, float inner, Vec2 center, bool setCenter, float outer) {
    StickParams& p = diagLeft_ ? engineCfg_.left : engineCfg_.right;
    if (inner >= 0.f) p.inner = inner;
    if (setCenter) p.center = center;
    if (outer >= 0.f) p.outer = outer;
    tuneLeft_ = diagLeft_;  // si les sticks sont lies, la copie part de celui qu'on vient de regler
    tuneTriggers_ = false;
    PushEngine();
    char b[256];
    std::snprintf(b, sizeof(b), "%s appliqué au stick %s (Stick Tuning, logiciel).%s", what,
                  diagLeft_ ? "gauche" : "droit",
                  engineCfg_.enabled ? "" : " Cochez « Traitement actif » pour l'envoyer aux jeux.");
    diagMsg_ = b;
    diagMsgT_ = NowS();
}

void App::DrawDiagnostics(const PollerStatus& st) {
    const float gap = 12 * s_;
    const bool live = st.connected && haveSample_;
    const double now = NowS();
    if (diagRunning_ && !live) diagRunning_ = false;
    const Vec2 cur = diagLeft_ ? NormalizeStick(latest_.lx, latest_.ly) : NormalizeStick(latest_.rx, latest_.ry);

    // Repos et retour : echantillonnes a chaque image (ponderation dans le temps ; la manette
    // n'envoie rien tant que rien ne bouge, l'horloge doit pourtant avancer).
    if (diagRunning_) {
        if (diagTest_ == DiagTest::Rest) {
            rest_.Add(cur);
            if (now - diagStart_ >= diagRestSecs_) diagRunning_ = false;
        } else if (diagTest_ == DiagTest::Return) {
            ret_.Add(now, cur);
            if (ret_.Points().size() >= kReturnTarget) diagRunning_ = false;
        }
    }

    const char* names[] = {"Repos (drift)", "Retour au centre", "Circularité", "Résolution"};
    BeginCard("##diagTop", "Choisir un test|SIGNAL BRUT", ImVec2(0, 0),
              ImGuiChildFlags_AutoResizeY);
    ImGui::BeginDisabled(diagRunning_);
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (Chip(names[i], static_cast<int>(diagTest_) == i)) {
            diagTest_ = static_cast<DiagTest>(i);
            diagZoom_ = i < 2 ? 8.f : 1.f;
        }
    }
    ImGui::SameLine(0, 28 * s_);
    if (Chip("Stick gauche", diagLeft_)) diagLeft_ = true;
    ImGui::SameLine();
    if (Chip("Stick droit", !diagLeft_)) diagLeft_ = false;
    if (diagTest_ == DiagTest::Rest) {
        ImGui::SameLine(0, 28 * s_);
        ThinSlider("Durée", &diagRestSecs_, 2.f, 15.f, "%.0f s", 52 * s_, 210 * s_);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 28 * s_);
    if (!diagRunning_) {
        ImGui::BeginDisabled(!live);
        if (ImGui::Button("Démarrer")) DiagStart();
        ImGui::EndDisabled();
    } else if (ImGui::Button("Arrêter")) {
        diagRunning_ = false;
    }

    const char* how = "";
    switch (diagTest_) {
        case DiagTest::Rest:
            how = "Posez la manette à plat sans toucher les sticks, puis Démarrer. Mesure le décalage moyen (drift) "
                  "et le bruit au repos.";
            break;
        case DiagTest::Return:
            how = "Poussez le stick à fond puis lâchez-le d'un coup, dans des directions variées. Chaque position de "
                  "repos est relevée automatiquement (8 lâchers).";
            break;
        case DiagTest::Circularity:
            how = "Faites tourner le stick lentement contre le bord, plusieurs tours dans les deux sens. Le contour "
                  "montre le rayon atteint dans chaque direction.";
            break;
        case DiagTest::Resolution:
            how = "Balayez lentement toute la course des deux axes. Compte les valeurs distinctes rapportées et en "
                  "déduit le pas.";
            break;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextWrapped("%s", how);
    ImGui::PopStyleColor();
    char status[128];
    uint32_t scol = pal::TextFaint;
    if (!live) {
        std::snprintf(status, sizeof(status), "Aucune manette : branchez-la pour mesurer.");
    } else if (diagRunning_) {
        scol = pal::Amber;
        if (diagTest_ == DiagTest::Rest)
            std::snprintf(status, sizeof(status), "Mesure en cours… %.1f / %.0f s", now - diagStart_, diagRestSecs_);
        else if (diagTest_ == DiagTest::Return)
            std::snprintf(status, sizeof(status), "Mesure en cours… %zu / %zu lâchers%s", ret_.Points().size(),
                          kReturnTarget, ret_.Armed() ? "  (lâchez le stick)" : "");
        else
            std::snprintf(status, sizeof(status), "Mesure en cours… Arrêter quand c'est fini.");
    } else {
        std::snprintf(status, sizeof(status), "Prêt. Rien n'est écrit dans la manette ; une suggestion ne s'applique "
                                              "que si vous cliquez dessus.");
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(scol));
    ImGui::TextUnformatted(status);
    ImGui::PopStyleColor();
    EndCard();

    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float leftW = std::clamp(avail.y * 0.92f, 300 * s_, avail.x * 0.5f);

    const diag::RestStats rs = rest_.Compute();
    const diag::ReturnStats rt = ret_.Compute();
    const diag::CircularityStats cs = circ_.Compute();

    BeginCard("##diagRadar", diagLeft_ ? "Stick gauche|BRUT" : "Stick droit|BRUT", ImVec2(leftW, avail.y));
    ThinSlider("Zoom", &diagZoom_, 1.f, 20.f, "x%.0f", 48 * s_, 240 * s_);
    {
        const ImVec2 in = ImGui::GetContentRegionAvail();
        const float sz = std::max(140 * s_, std::min(in.x, in.y - ImGui::GetTextLineHeightWithSpacing() * 2.4f));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (in.x - sz) * 0.5f);
        RadarInput ri;
        ri.raw = cur;
        ri.trail = diagLeft_ ? &trailL_ : &trailR_;
        ri.connected = live;
        ri.zoom = diagZoom_;
        ri.layers.out = ri.layers.zones = ri.layers.grid = false;
        if (diagTest_ == DiagTest::Rest && rs.n > 0) {
            ri.hasMean = true;
            ri.mean = rs.mean;
            ri.suggestCenter = rs.mean;
            ri.suggestRadius = rs.suggestedInnerCentered;
        } else if (diagTest_ == DiagTest::Return && rt.n > 0) {
            retMarks_.clear();
            for (const auto& p : ret_.Points()) retMarks_.push_back(p.rest);
            ri.marks = &retMarks_;
            ri.hasMean = true;
            ri.mean = rt.mean;
            ri.suggestRadius = rt.suggestedInnerRaw;  // autour du zero : couvre tous les retours
        } else if (diagTest_ == DiagTest::Circularity) {
            ri.radii = circ_.Radii().data();
            ri.radiiCount = diag::CircularityAnalyzer::kBins;
        }
        Radar("##radarDiag", sz, ri);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
        if (diagTest_ == DiagTest::Circularity)
            ImGui::TextWrapped("Contour : vert = 100 %% (±5), ambre = écart, rouge = au-delà de 120 %% (plage carrée).");
        else
            ImGui::TextWrapped("Croix rouge : centre mesuré. Cercle vert pointillé : deadzone suggérée. "
                               "Croix ambre : positions de retour.");
        ImGui::PopStyleColor();
    }
    EndCard();

    ImGui::SameLine(0, gap);
    BeginCard("##diagRes", "Résultats", ImVec2(0, avail.y));
    char v[128];
    auto row = [&](const char* k, const char* val, uint32_t col = pal::Text) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
        ImGui::TextUnformatted(k);
        ImGui::PopStyleColor();
        ImGui::SameLine(230 * s_);
        ImGui::PushFont(g_fonts.mono);
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(col));
        ImGui::TextUnformatted(val);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    };
    auto pctc = [&](float f) {  // pourcentage et unites XInput
        std::snprintf(v, sizeof(v), "%+6.2f %%  (%+d)", f * 100.f, static_cast<int>(std::lround(f * 32767.f)));
        return v;
    };
    auto faint = [&](const char* t) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
        ImGui::TextWrapped("%s", t);
        ImGui::PopStyleColor();
    };
    auto verdict = [&](float off) {
        const uint32_t col = off < 0.02f ? pal::Green : off < 0.06f ? pal::Amber : pal::Red;
        const char* t = off < 0.02f ? "Centre sain (< 2 %)" : off < 0.06f ? "Léger décalage (2 à 6 %)"
                                                                           : "Décalage marqué (> 6 %)";
        row("Verdict (indicatif)", t, col);
    };
    const StickParams& cp = diagLeft_ ? engineCfg_.left : engineCfg_.right;
    std::snprintf(v, sizeof(v), "inner %.1f %%  outer %.1f %%  centre (%+.2f, %+.2f) %%", cp.inner * 100.f,
                  cp.outer * 100.f, cp.center.x * 100.f, cp.center.y * 100.f);
    row("Réglage actuel", v, pal::TextDim);
    ImGui::Dummy(ImVec2(0, 6 * s_));

    switch (diagTest_) {
        case DiagTest::Rest: {
            if (rs.n == 0) {
                faint("Pas encore de mesure.");
                break;
            }
            SectionLabel("MESURE");
            std::snprintf(v, sizeof(v), "%d", rs.n);
            row("Échantillons", v);
            row("Décalage moyen X", pctc(rs.mean.x));
            row("Décalage moyen Y", pctc(rs.mean.y));
            row("Décalage |v|", pctc(Magnitude(rs.mean)));
            row("Bruit (σ)", pctc(rs.sigma));
            row("Écart max au centre mesuré", pctc(rs.maxDev));
            row("Écart max au zéro", pctc(rs.maxAbs));
            verdict(Magnitude(rs.mean));
            ImGui::Dummy(ImVec2(0, 8 * s_));
            SectionLabel("SUGGESTIONS");
            ImGui::BeginDisabled(diagRunning_ || rs.n < 30);
            std::snprintf(v, sizeof(v), "Deadzone intérieure %.1f %%", rs.suggestedInnerRaw * 100.f);
            if (ImGui::Button(v)) DiagApply("Deadzone", rs.suggestedInnerRaw, {}, true);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Couvre l'écart maximal au zéro + 25 %% de marge. Remet le centre à zéro.");
            ImGui::SameLine();
            std::snprintf(v, sizeof(v), "Centre corrigé + deadzone %.1f %%", rs.suggestedInnerCentered * 100.f);
            if (ImGui::Button(v)) DiagApply("Centre et deadzone", rs.suggestedInnerCentered, rs.mean, true);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Décale le centre logiciel sur le repos mesuré : la deadzone n'a plus\n"
                                  "qu'à absorber le bruit, elle peut être plus petite.");
            ImGui::EndDisabled();
            faint("La deadzone du jeu s'ajoute à celle d'EliteTune : réglez-la au minimum dans le jeu.");
            break;
        }
        case DiagTest::Return: {
            if (rt.n == 0) {
                faint("Pas encore de lâcher enregistré.");
                break;
            }
            SectionLabel("RETOURS");
            ImGui::PushFont(g_fonts.mono);
            for (const auto& p : ret_.Points()) {
                ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
                ImGui::Text("depuis %4.0f°   x %+6.2f %%  y %+6.2f %%   |v| %5.2f %%", p.fromAngleDeg,
                            p.rest.x * 100.f, p.rest.y * 100.f, Magnitude(p.rest) * 100.f);
                ImGui::PopStyleColor();
            }
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 4 * s_));
            row("Centre moyen X", pctc(rt.mean.x));
            row("Centre moyen Y", pctc(rt.mean.y));
            row("Pire retour", pctc(rt.maxAbs));
            row("Dispersion", pctc(rt.spread));
            verdict(rt.maxAbs);
            ImGui::Dummy(ImVec2(0, 8 * s_));
            SectionLabel("SUGGESTION");
            ImGui::BeginDisabled(diagRunning_ || rt.n < 3);
            std::snprintf(v, sizeof(v), "Deadzone intérieure %.1f %%", rt.suggestedInnerRaw * 100.f);
            if (ImGui::Button(v)) DiagApply("Deadzone", rt.suggestedInnerRaw, {}, true);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Couvre tous les retours mesurés + 25 %% de marge : le stick lâché ne\n"
                                  "produit plus de mouvement. Remet le centre à zéro.");
            ImGui::EndDisabled();
            faint("Le retour au centre varie d'un lâcher à l'autre (frottement du mécanisme) : c'est ce test, plus "
                  "que le repos, qui fixe la deadzone utile. Au moins 3 lâchers pour une suggestion.");
            break;
        }
        case DiagTest::Circularity: {
            if (cs.filled == 0) {
                faint("Pas encore de mesure.");
                break;
            }
            SectionLabel("CONTOUR");
            std::snprintf(v, sizeof(v), "%.0f %%  (%d / %d secteurs de 5°)", cs.coverage * 100.f, cs.filled,
                          diag::CircularityAnalyzer::kBins);
            row("Couverture", v, cs.coverage >= 0.95f ? pal::Green : pal::Amber);
            std::snprintf(v, sizeof(v), "%.1f %%", cs.meanRadius * 100.f);
            row("Rayon moyen", v);
            std::snprintf(v, sizeof(v), "%.1f %%  /  %.1f %%", cs.minRadius * 100.f, cs.maxRadius * 100.f);
            row("Rayon min / max", v);
            std::snprintf(v, sizeof(v), "%.1f %%", cs.meanError * 100.f);
            row("Erreur moyenne |r - 100 %|", v, cs.meanError < 0.05f ? pal::Green : pal::Amber);
            ImGui::Dummy(ImVec2(0, 6 * s_));
            if (cs.coverage < 0.95f) faint("Continuez à tourner : certaines directions ne sont pas encore couvertes.");
            if (cs.maxRadius > 1.05f)
                faint("Rayon supérieur à 100 % : la plage XInput est carrée, les diagonales peuvent dépasser le cercle. "
                      "Les gates Radial et Round Diagonal ramènent la sortie dans les limites.");
            if (cs.minRadius < 0.85f) {
                ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Amber));
                ImGui::TextWrapped("Certaines directions n'ont pas atteint le bord (minimum %.0f %%) : continuez à "
                                   "tourner contre le bord. Pas de suggestion tant que le contour est incomplet.",
                                   cs.minRadius * 100.f);
                ImGui::PopStyleColor();
            } else if (cs.minRadius < 0.99f && cs.coverage >= 0.95f) {
                const float outer = std::clamp(1.f - cs.minRadius + 0.01f, 0.f, 0.5f);
                SectionLabel("SUGGESTION");
                ImGui::BeginDisabled(diagRunning_);
                std::snprintf(v, sizeof(v), "Deadzone extérieure %.1f %%", outer * 100.f);
                if (ImGui::Button(v)) DiagApply("Deadzone extérieure", -1.f, {}, false, outer);
                ImGui::EndDisabled();
                faint("Dans la direction la plus faible, le stick n'atteint pas 100 % : avec cette deadzone "
                      "extérieure, la sortie atteint 100 % dans toutes les directions (gates Radial et Round Diagonal).");
            }
            break;
        }
        case DiagTest::Resolution: {
            const diag::AxisResolution ax = res_.X(), ay = res_.Y();
            SectionLabel("PAR AXE");
            auto axis = [&](const char* name, const diag::AxisResolution& a) {
                if (a.step > 0)
                    std::snprintf(v, sizeof(v), "%6d valeurs   pas %d   ~%.1f bits", a.distinct, a.step, a.bits);
                else
                    std::snprintf(v, sizeof(v), "%6d valeurs   (balayez davantage)", a.distinct);
                row(name, v, a.step > 0 ? pal::Text : pal::TextFaint);
            };
            axis("Axe X", ax);
            axis("Axe Y", ay);
            ImGui::Dummy(ImVec2(0, 6 * s_));
            faint("XInput rapporte des valeurs sur 16 bits. Un pas de 1 ne prouve pas 16 bits réels : le bruit du "
                  "capteur remplit aussi les valeurs intermédiaires. Un pas supérieur à 1 révèle une quantification "
                  "(par exemple 256 → 8 bits). Les butées (±32767) sont exclues du calcul.");
            break;
        }
    }
    if (!diagMsg_.empty() && now - diagMsgT_ < 6.0) {
        ImGui::Dummy(ImVec2(0, 6 * s_));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Green));
        ImGui::TextWrapped("%s", diagMsg_.c_str());
        ImGui::PopStyleColor();
    }
    EndCard();
}

// --- Profils & Comparateur (P6) ---------------------------------------------------------

profile::Profile App::WorkingProfile() const {
    profile::Profile p;
    p.name = nameBuf_;
    p.game = gameBuf_;
    p.notes = notesBuf_;
    p.cfg = engineCfg_;
    return p;
}

bool App::WorkingModified() const {
    if (!hasActive_) return false;
    return !profile::SameSettings(engineCfg_, activeSaved_.cfg) || activeSaved_.name != nameBuf_ ||
           activeSaved_.game != gameBuf_ || activeSaved_.notes != notesBuf_;
}

void App::SaveSessionNow() {
    Session s;
    s.engineEnabled = engineCfg_.enabled;
    s.checkUpdates = checkUpdates_;
    s.theme = ThemeKey(theme_);
    s.uiScalePct = uiScalePct_;
    s.activeFile = hasActive_ ? ToUtf8(activePath_.filename().wstring()) : std::string();
    s.working = WorkingProfile();
    if (!ProfileStore::SaveSession(s)) Log::Get().Warn("Sauvegarde de la session impossible.");
    sessionDirty_ = false;
    lastSessionSave_ = NowS();
}

void App::RefreshProfiles() {
    const std::wstring sel = selIdx_ >= 0 && selIdx_ < static_cast<int>(profiles_.size())
                                 ? profiles_[selIdx_].path.filename().wstring() : L"";
    const std::wstring cmp = cmpIdx_ >= 0 && cmpIdx_ < static_cast<int>(profiles_.size())
                                 ? profiles_[cmpIdx_].path.filename().wstring() : L"";
    profiles_ = ProfileStore::List();
    profilesLoaded_ = true;
    selIdx_ = cmpIdx_ = -1;
    for (int i = 0; i < static_cast<int>(profiles_.size()); ++i) {
        const std::wstring f = profiles_[i].path.filename().wstring();
        if (!sel.empty() && f == sel) selIdx_ = i;
        if (!cmp.empty() && f == cmp) cmpIdx_ = i;
    }
}

void App::ProfMsg(const std::string& m, uint32_t col) {
    profMsg_ = m;
    profMsgCol_ = col;
    profMsgT_ = NowS();
    (col == pal::Red ? Log::Get().Warn(m) : Log::Get().Info(m));
}

void App::LoadIntoWorking(const ProfileEntry& e) {
    const bool en = engineCfg_.enabled;  // charger un profil ne change pas « Traitement actif »
    engineCfg_ = e.p.cfg;
    engineCfg_.enabled = en;
    strncpy_s(nameBuf_, e.p.name.c_str(), _TRUNCATE);
    strncpy_s(gameBuf_, e.p.game.c_str(), _TRUNCATE);
    strncpy_s(notesBuf_, e.p.notes.c_str(), _TRUNCATE);
    hasActive_ = true;
    activePath_ = e.path;
    activeSaved_ = WorkingProfile();  // reference = ce qui est maintenant affiche (texte tronque inclus)
    linkSticks_ = linkTriggers_ = false;  // un lien actif recopierait un stick sur l'autre a la prochaine retouche
    PushEngine();
    ProfMsg("Profil « " + e.p.name + " » chargé" +
                (e.warnings.empty() ? "." : " (" + std::to_string(e.warnings.size()) + " correction(s), voir les logs)."),
            pal::Green);
    for (const auto& w : e.warnings) Log::Get().Warn("Profil " + e.p.name + " : " + w);
}

bool App::SaveWorkingTo(const std::filesystem::path& file) {
    std::string err;
    const profile::Profile p = WorkingProfile();
    if (!ProfileStore::Save(file, p, err)) {
        ProfMsg(err, pal::Red);
        return false;
    }
    hasActive_ = true;
    activePath_ = file;
    activeSaved_ = p;
    sessionDirty_ = true;
    RefreshProfiles();
    for (int i = 0; i < static_cast<int>(profiles_.size()); ++i)
        if (profiles_[i].path == file) selIdx_ = i;
    ProfMsg("Profil « " + p.name + " » enregistré : " + ToUtf8(file.wstring()), pal::Green);
    return true;
}

void App::DrawProfiles() {
    if (!profilesLoaded_) RefreshProfiles();
    const float gap = 12 * s_;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float leftW = std::clamp(avail.x * 0.34f, 280 * s_, 420 * s_);
    const int n = static_cast<int>(profiles_.size());

    // --- Liste ---
    BeginCard("##profList", "Profils enregistrés", ImVec2(leftW, avail.y));
    const float btnH = ImGui::GetFrameHeightWithSpacing() * 3.2f;
    ImGui::BeginChild("##plist", ImVec2(0, ImGui::GetContentRegionAvail().y - btnH), ImGuiChildFlags_Border);
    if (n == 0) {
        // Etat vide centre.
        const char* t1 = "Aucun profil enregistré";
        const char* t2 = "Nommez les réglages en cours pour les enregistrer.";
        const ImVec2 a = ImGui::GetContentRegionAvail();
        ImGui::PushFont(g_fonts.cardTitle);
        const ImVec2 s1 = ImGui::CalcTextSize(t1);
        ImGui::PopFont();
        const ImVec2 s2 = ImGui::CalcTextSize(t2);
        const float y = std::max(8 * s_, a.y * 0.4f - s1.y);
        ImGui::SetCursorPos(ImVec2(std::max(8 * s_, (ImGui::GetWindowWidth() - s1.x) * 0.5f), y));
        ImGui::PushFont(g_fonts.cardTitle);
        ImGui::TextUnformatted(t1);
        ImGui::PopFont();
        ImGui::SetCursorPosX(std::max(8 * s_, (ImGui::GetWindowWidth() - s2.x) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
        ImGui::TextUnformatted(t2);
        ImGui::PopStyleColor();
    }
    for (int i = 0; i < n; ++i) {
        const ProfileEntry& e = profiles_[i];
        ImGui::PushID(i);
        const bool active = hasActive_ && e.path == activePath_;
        const std::string label = e.ok ? e.p.name : ToUtf8(e.path.filename().wstring());
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(!e.ok ? pal::Red : active ? pal::Green : pal::Text));
        if (ImGui::Selectable(label.c_str(), selIdx_ == i, ImGuiSelectableFlags_AllowDoubleClick)) {
            selIdx_ = i;
            if (ImGui::IsMouseDoubleClicked(0) && e.ok) pendingLoad_ = i;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) {
            if (!e.ok)
                ImGui::SetTooltip("Illisible : %s\n%s", e.error.c_str(), ToUtf8(e.path.wstring()).c_str());
            else
                ImGui::SetTooltip("%s\nDouble-clic pour charger.", ToUtf8(e.path.wstring()).c_str());
        }
        if (e.ok && (!e.p.game.empty() || active)) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
            ImGui::Text(" %s%s%s", e.p.game.c_str(), !e.p.game.empty() && active ? " · " : "",
                        active ? (WorkingModified() ? "chargé, modifié" : "chargé") : "");
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    const bool sel = selIdx_ >= 0 && selIdx_ < n;
    const bool selOk = sel && profiles_[selIdx_].ok;
    ImGui::BeginDisabled(!selOk);
    if (ImGui::Button("Charger")) pendingLoad_ = selIdx_;
    ImGui::SameLine();
    if (ImGui::Button("Comparer")) cmpIdx_ = selIdx_;
    ImGui::SameLine();
    if (ImGui::Button("Exporter…")) {
        const ProfileEntry& e = profiles_[selIdx_];
        const auto dst = ProfileFileDialog(true, e.path.filename().wstring());
        std::string err;
        if (!dst.empty()) {
            if (ProfileStore::Save(dst, e.p, err))
                ProfMsg("Exporté : " + ToUtf8(dst.wstring()), pal::Green);
            else
                ProfMsg(err, pal::Red);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!sel);
    if (ImGui::Button("Supprimer")) pendingDelete_ = selIdx_;
    ImGui::EndDisabled();
    if (ImGui::Button("Importer…")) {
        const auto src = ProfileFileDialog(false, L"");
        if (!src.empty()) {
            ProfileEntry e = ProfileStore::Load(src);
            if (!e.ok) {
                ProfMsg("Import refusé : " + e.error, pal::Red);
            } else {
                // Nom libre dans le dossier des profils : jamais d'ecrasement silencieux.
                std::string name = e.p.name.empty() ? ToUtf8(src.stem().wstring()) : e.p.name;
                std::filesystem::path dst = ProfileStore::PathFor(name);
                for (int k = 2; std::filesystem::exists(dst) && k < 100; ++k)
                    dst = ProfileStore::PathFor(name + " (" + std::to_string(k) + ")");
                if (std::filesystem::exists(dst)) {
                    ProfMsg("Import refusé : trop de profils de ce nom.", pal::Red);
                } else {
                    if (dst.stem() != ProfileStore::PathFor(name).stem()) e.p.name = ToUtf8(dst.stem().wstring());
                    std::string err;
                    if (ProfileStore::Save(dst, e.p, err)) {
                        RefreshProfiles();
                        for (int i = 0; i < static_cast<int>(profiles_.size()); ++i)
                            if (profiles_[i].path == dst) selIdx_ = i;
                        ProfMsg("Importé « " + e.p.name + " »" +
                                    (e.warnings.empty() ? "" : " avec " + std::to_string(e.warnings.size()) +
                                                                   " correction(s) (voir les logs)") +
                                    ". Pas encore chargé.",
                                pal::Green);
                        for (const auto& w : e.warnings) Log::Get().Warn("Import " + e.p.name + " : " + w);
                    } else {
                        ProfMsg(err, pal::Red);
                    }
                }
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Ouvrir le dossier"))
        ShellExecuteW(nullptr, L"open", ProfileStore::Dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    ImGui::SameLine();
    if (ImGui::Button("Actualiser")) RefreshProfiles();
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextUnformatted("Fichiers JSON lisibles et modifiables à la main.");
    ImGui::PopStyleColor();
    EndCard();

    // --- Profil en cours ---
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    BeginCard("##profCur", "Réglages en cours", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    {
        // Libelle a gauche, champ sur toute la largeur restante.
        const float lw = 84 * s_;
        auto label = [&](const char* t) {
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextStrong));
            ImGui::TextUnformatted(t);
            ImGui::PopStyleColor();
            ImGui::SameLine(16 * s_ + lw);
            ImGui::SetNextItemWidth(-1);
        };
        label("Nom");
        if (ImGui::InputTextWithHint("##nom", "Ex. Warzone précis", nameBuf_, sizeof(nameBuf_))) sessionDirty_ = true;
        label("Jeu");
        if (ImGui::InputTextWithHint("##jeu", "Facultatif", gameBuf_, sizeof(gameBuf_))) sessionDirty_ = true;
        label("Notes");
        if (ImGui::InputTextMultiline("##notes", notesBuf_, sizeof(notesBuf_),
                                      ImVec2(-1, ImGui::GetTextLineHeight() * 2.6f)))
            sessionDirty_ = true;
    }

    const bool modified = WorkingModified();
    uint32_t scol = pal::TextFaint;
    std::string status;
    if (!hasActive_) {
        status = "Non enregistrés dans un profil (conservés automatiquement d'une session à l'autre).";
    } else if (modified) {
        scol = pal::Amber;
        status = "Modifiés depuis le chargement de « " + activeSaved_.name + " ».";
    } else {
        scol = pal::Green;
        status = "Identiques au profil « " + activeSaved_.name + " ».";
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(scol));
    ImGui::TextWrapped("%s", status.c_str());
    ImGui::PopStyleColor();

    const bool named = profile::SafeFileName(nameBuf_) != "profil" || std::string(nameBuf_) == "profil";
    ImGui::BeginDisabled(!named || nameBuf_[0] == 0);
    if (ImGui::Button("Enregistrer")) {
        const auto dst = ProfileStore::PathFor(nameBuf_);
        // Fichier existant qui n'est pas le profil charge : on demande avant d'ecraser.
        if (std::filesystem::exists(dst) && !(hasActive_ && dst == activePath_))
            pendingOverwrite_ = dst;
        else
            SaveWorkingTo(dst);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && nameBuf_[0] == 0)
        ImGui::SetTooltip("Donnez d'abord un nom au profil.");
    ImGui::SameLine();
    ImGui::BeginDisabled(!modified);
    if (ImGui::Button("Annuler les modifications")) {
        ProfileEntry e;
        e.ok = true;
        e.path = activePath_;
        e.p = activeSaved_;
        LoadIntoWorking(e);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Nouveau (valeurs par défaut)")) {
        engineCfg_.left = engineCfg_.right = DefaultStick();
        engineCfg_.lt = engineCfg_.rt = TriggerParams{};
        nameBuf_[0] = gameBuf_[0] = notesBuf_[0] = 0;
        hasActive_ = false;
        PushEngine();
        ProfMsg("Réglages remis aux valeurs par défaut (aucun profil chargé).", pal::Green);
    }
    ImGui::SameLine();
    if (ImGui::Button("Copier le JSON")) {
        ImGui::SetClipboardText(profile::ToJson(WorkingProfile()).c_str());
        ProfMsg("JSON des réglages en cours copié dans le presse-papiers.", pal::Green);
    }
    if (!profMsg_.empty() && NowS() - profMsgT_ < 8.0) {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(profMsgCol_));
        ImGui::TextWrapped("%s", profMsg_.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextWrapped("Un profil ne contient que des réglages logiciels EliteTune : rien n'est écrit dans la manette. "
                       "Charger un profil ne change ni « Traitement actif » ni la sortie virtuelle.");
    ImGui::PopStyleColor();
    EndCard();
    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
    DrawComparator(ImGui::GetContentRegionAvail());
    ImGui::EndGroup();

    // --- Confirmations ---
    if (pendingLoad_ >= 0) {
        if (pendingLoad_ < n && profiles_[pendingLoad_].ok) {
            if (modified || (!hasActive_ && !profile::SameSettings(engineCfg_, profiles_[pendingLoad_].p.cfg)))
                ImGui::OpenPopup("Charger le profil ?");
            else {
                LoadIntoWorking(profiles_[pendingLoad_]);
                pendingLoad_ = -1;
            }
        } else {
            pendingLoad_ = -1;
        }
    }
    if (ImGui::BeginPopupModal("Charger le profil ?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const bool valid = pendingLoad_ >= 0 && pendingLoad_ < n;
        ImGui::Text("Les réglages en cours, non enregistrés, seront remplacés par « %s ».",
                    valid ? profiles_[pendingLoad_].p.name.c_str() : "?");
        if (ImGui::Button("Charger") && valid) {
            LoadIntoWorking(profiles_[pendingLoad_]);
            pendingLoad_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler") || !valid) {
            pendingLoad_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!pendingOverwrite_.empty() && !ImGui::IsPopupOpen("Remplacer le profil ?")) ImGui::OpenPopup("Remplacer le profil ?");
    if (ImGui::BeginPopupModal("Remplacer le profil ?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Un profil existe déjà sous ce nom :\n%s", ToUtf8(pendingOverwrite_.wstring()).c_str());
        if (ImGui::Button("Remplacer")) {
            SaveWorkingTo(pendingOverwrite_);
            pendingOverwrite_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler")) {
            pendingOverwrite_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (pendingDelete_ >= 0 && !ImGui::IsPopupOpen("Supprimer le profil ?")) ImGui::OpenPopup("Supprimer le profil ?");
    if (ImGui::BeginPopupModal("Supprimer le profil ?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const bool valid = pendingDelete_ >= 0 && pendingDelete_ < n;
        ImGui::Text("Mettre à la corbeille « %s » ?\nRécupérable depuis la corbeille Windows.",
                    valid ? ToUtf8(profiles_[pendingDelete_].path.filename().wstring()).c_str() : "?");
        if (ImGui::Button("Mettre à la corbeille") && valid) {
            std::string err;
            const auto path = profiles_[pendingDelete_].path;
            if (ProfileStore::MoveToRecycleBin(path, err)) {
                if (hasActive_ && path == activePath_) hasActive_ = false;  // reglages en cours conserves
                ProfMsg("Profil mis à la corbeille.", pal::Green);
                RefreshProfiles();
            } else {
                ProfMsg(err, pal::Red);
            }
            pendingDelete_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler") || !valid) {
            pendingDelete_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void App::DrawComparator(ImVec2 size) {
    const int n = static_cast<int>(profiles_.size());
    if (cmpIdx_ >= n || (cmpIdx_ >= 0 && !profiles_[cmpIdx_].ok)) cmpIdx_ = -1;
    BeginCard("##profCmp", "Comparateur", size);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Green));
    ImGui::TextUnformatted("En cours");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextUnformatted("vs");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240 * s_);
    const char* preview = cmpIdx_ >= 0 ? profiles_[cmpIdx_].p.name.c_str() : "Valeurs par défaut";
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Indigo));
    if (ImGui::BeginCombo("##cmp", preview)) {
        ImGui::PopStyleColor();
        if (ImGui::Selectable("Valeurs par défaut", cmpIdx_ < 0)) cmpIdx_ = -1;
        for (int i = 0; i < n; ++i) {
            if (!profiles_[i].ok) continue;
            ImGui::PushID(i);
            if (ImGui::Selectable(profiles_[i].p.name.c_str(), cmpIdx_ == i)) cmpIdx_ = i;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    } else {
        ImGui::PopStyleColor();
    }
    const char* ch[] = {"Stick gauche", "Stick droit", "LT", "RT"};
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (Chip(ch[i], cmpChannel_ == i)) cmpChannel_ = i;
    }
    const bool stick = cmpChannel_ < 2;
    if (stick) {
        ImGui::SameLine(0, 24 * s_);
        ChipCheck("Diagonale (45°)", &cmpDiag_);
    }

    EngineConfig b;
    if (cmpIdx_ >= 0) {
        b = profiles_[cmpIdx_].p.cfg;
    } else {
        b.left = b.right = DefaultStick();
    }
    const EngineConfig& a = engineCfg_;

    // Reponse : sortie en fonction de l'entree, le long d'une direction (sticks) ou de la course.
    static double xs[101], ya[101], yb[101];
    const float ang = cmpDiag_ ? 0.78539816f : 0.f;
    for (int i = 0; i <= 100; ++i) {
        const float r = i / 100.f;
        xs[i] = r;
        if (stick) {
            const StickParams& pa = cmpChannel_ == 0 ? a.left : a.right;
            const StickParams& pb = cmpChannel_ == 0 ? b.left : b.right;
            const Vec2 in{r * std::cos(ang), r * std::sin(ang)};
            ya[i] = Magnitude(ProcessStick(in, pa));
            yb[i] = Magnitude(ProcessStick(in, pb));
        } else {
            ya[i] = ProcessTriggerNorm(r, cmpChannel_ == 2 ? a.lt : a.rt);
            yb[i] = ProcessTriggerNorm(r, cmpChannel_ == 2 ? b.lt : b.rt);
        }
    }
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    const float tableW = std::min(360 * s_, rest.x * 0.45f);
    const float plotH = std::max(150 * s_, rest.y - ImGui::GetTextLineHeightWithSpacing() * 1.3f);
    if (ImPlot::BeginPlot("##cmpPlot", ImVec2(rest.x - tableW - 12 * s_, plotH),
                          ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoMouseText)) {
        ImPlot::SetupAxes(stick ? "entrée brute |v|" : "course brute", "sortie", ImPlotAxisFlags_Lock,
                          ImPlotAxisFlags_Lock);
        // En diagonale, Square et Round Diagonal sortent jusqu'a sqrt(2) (coin de la plage XInput).
        ImPlot::SetupAxesLimits(-0.02, 1.02, -0.02, stick && cmpDiag_ ? 1.48 : 1.08, ImPlotCond_Always);
        ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_Outside);
        const double idv[2] = {0.0, 1.0};
        ImPlot::SetNextLineStyle(HexV4(pal::TextFaint), 1.f);
        ImPlot::PlotLine("##id", idv, idv, 2);
        ImPlot::SetNextLineStyle(HexV4(pal::Indigo), 2.f);
        ImPlot::PlotLine(cmpIdx_ >= 0 ? profiles_[cmpIdx_].p.name.c_str() : "Par défaut", xs, yb, 101);
        ImPlot::SetNextLineStyle(HexV4(pal::Green), 2.f);
        ImPlot::PlotLine("En cours", xs, ya, 101);
        ImPlot::EndPlot();
    }
    ImGui::SameLine(0, 12 * s_);
    ImGui::BeginChild("##cmpTable", ImVec2(tableW, plotH));
    if (ImGui::BeginTable("##diff", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Réglage", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("En cours", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Comparé", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableHeadersRow();
        auto row = [&](const char* k, const std::string& va, const std::string& vb) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
            ImGui::TextUnformatted(k);
            ImGui::PopStyleColor();
            const bool diff = va != vb;
            ImGui::PushFont(g_fonts.mono);
            ImGui::TableSetColumnIndex(1);
            ImGui::PushStyleColor(ImGuiCol_Text, HexV4(diff ? pal::Amber : pal::Text));
            ImGui::TextUnformatted(va.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(vb.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        };
        auto pct = [](float f) {
            char t[24];
            std::snprintf(t, sizeof(t), "%.1f %%", f * 100.f);
            return std::string(t);
        };
        auto curve = [](const Curve& c) {
            if (c.IsIdentity()) return std::string("linéaire");
            char t[48];
            std::snprintf(t, sizeof(t), "%d pts · C(0,5)=%.2f", c.count, c.Eval(0.5f));
            return std::string(t);
        };
        if (stick) {
            const StickParams& pa = cmpChannel_ == 0 ? a.left : a.right;
            const StickParams& pb = cmpChannel_ == 0 ? b.left : b.right;
            auto gs = [](Gate g) { return std::string(g == Gate::RoundDiagonal ? "Round Diag." : GateName(g)); };
            row("Gate", gs(pa.gate), gs(pb.gate));
            row("Intérieure", pct(pa.inner), pct(pb.inner));
            row("Extérieure", pct(pa.outer), pct(pb.outer));
            row("Anti-deadzone", pct(pa.antiDeadzone), pct(pb.antiDeadzone));
            row("Centre X", pct(pa.center.x), pct(pb.center.x));
            row("Centre Y", pct(pa.center.y), pct(pb.center.y));
            row("Courbe", curve(pa.curve), curve(pb.curve));
        } else {
            const TriggerParams& pa = cmpChannel_ == 2 ? a.lt : a.rt;
            const TriggerParams& pb = cmpChannel_ == 2 ? b.lt : b.rt;
            row("Début ignoré", pct(pa.inner), pct(pb.inner));
            row("Fin à 100 %", pct(pa.outer), pct(pb.outer));
            row("Anti-deadzone", pct(pa.antiDeadzone), pct(pb.antiDeadzone));
            row("Courbe", curve(pa.curve), curve(pb.curve));
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextFaint));
    ImGui::TextUnformatted(stick ? "Amplitude de sortie le long de l'axe X (ou de la diagonale), centre corrigé inclus."
                                 : "Sortie en fonction de la course rapportée par la manette.");
    ImGui::PopStyleColor();
    EndCard();
}

void App::DrawPlaceholder(const char* title, const char* phase, const char* text) {
    BeginCard("##ph", title, ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    Badge(phase, StyleFor(pal::Amber, false), g_fonts.mono);
    ImGui::Dummy(ImVec2(0, 4 * s_));
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextDim));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    EndCard();
}

}  // namespace et::ui
