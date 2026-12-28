#include "app/theme.h"

#include <windows.h>

#include <cstring>
#include <initializer_list>
#include <string>

#include "imgui_freetype.h"
#include "implot.h"

namespace et::ui {

Fonts g_fonts;

namespace {

ThemeId g_theme = ThemeId::Dark;
float g_scale = 1.f;
bool g_light = false;

struct Palette {
    uint32_t bg, side, panel, panelHi, deep, control, controlHover, controlActive, border, borderStrong, grid,
        radarRing, radarAxis;
    uint32_t text, textStrong, textDim, textFaint;
    uint32_t green, greenHover, greenActive, onAccent, cyan, indigo, amber, red, redActive;
    uint32_t btnA, btnB, btnX, btnY;
    bool light;
};

// Sombre : gris neutres legerement bleutes, accent vert citron.
constexpr Palette kDark{0x0E0E10, 0x131316, 0x17171B, 0x1D1D22, 0x101013, 0x222228, 0x2A2A31, 0x33333B, 0x26262C,
                        0x34343C, 0x303037, 0x4A4A52, 0x3A3A42,
                        0xF4F4F5, 0xE4E4E7, 0xA1A1AA, 0x71717A,
                        0xA3E635, 0xB8F25C, 0x8CCB2A, 0x101012, 0x38BDF8, 0xA5B4FC, 0xFBBF24, 0xF87171, 0xDC2626,
                        0x4ADE80, 0xF87171, 0x60A5FA, 0xFACC15, false};
// Noir profond : pour ecrans OLED et pieces sombres.
constexpr Palette kBlack{0x000000, 0x08080A, 0x0E0E11, 0x15151A, 0x050507, 0x19191E, 0x212127, 0x2A2A31, 0x1C1C21,
                         0x2A2A31, 0x24242A, 0x3F3F46, 0x2E2E35,
                         0xF4F4F5, 0xE4E4E7, 0x9D9DA6, 0x6B6B74,
                         0xA3E635, 0xB8F25C, 0x8CCB2A, 0x000000, 0x38BDF8, 0xA5B4FC, 0xFBBF24, 0xF87171, 0xDC2626,
                         0x4ADE80, 0xF87171, 0x60A5FA, 0xFACC15, false};
// Clair : accents assombris pour rester lisibles sur blanc (contraste >= 3:1 pour les traits).
constexpr Palette kLight{0xF3F4F7, 0xFBFBFC, 0xFFFFFF, 0xF6F7F9, 0xF2F3F6, 0xECEDF1, 0xE3E5EA, 0xD8DBE2, 0xE1E3E8,
                         0xCBCED6, 0xDCDFE5, 0xB2B6BF, 0xC8CBD3,
                         0x18181B, 0x27272A, 0x52525B, 0x7C7C87,
                         0x5B9A0B, 0x6BAF12, 0x4A7F09, 0xFFFFFF, 0x0284C7, 0x4F46E5, 0xB45309, 0xDC2626, 0xB91C1C,
                         0x16A34A, 0xDC2626, 0x2563EB, 0xCA8A04, true};

void Load(const Palette& p) {
    pal::Bg = p.bg;
    pal::Side = p.side;
    pal::Panel = p.panel;
    pal::PanelHi = p.panelHi;
    pal::Deep = p.deep;
    pal::Control = p.control;
    pal::ControlHover = p.controlHover;
    pal::ControlActive = p.controlActive;
    pal::Border = p.border;
    pal::BorderStrong = p.borderStrong;
    pal::Grid = p.grid;
    pal::RadarRing = p.radarRing;
    pal::RadarAxis = p.radarAxis;
    pal::Text = p.text;
    pal::TextStrong = p.textStrong;
    pal::TextDim = p.textDim;
    pal::TextFaint = p.textFaint;
    pal::Green = p.green;
    pal::GreenHover = p.greenHover;
    pal::GreenActive = p.greenActive;
    pal::OnAccent = p.onAccent;
    pal::Cyan = p.cyan;
    pal::Indigo = p.indigo;
    pal::Amber = p.amber;
    pal::Red = p.red;
    pal::RedActive = p.redActive;
    pal::BtnA = p.btnA;
    pal::BtnB = p.btnB;
    pal::BtnX = p.btnX;
    pal::BtnY = p.btnY;
    pal::IsLight = p.light;
}

std::string FontsDir() {
    char win[MAX_PATH] = {};
    GetWindowsDirectoryA(win, MAX_PATH);
    return std::string(win) + "\\Fonts\\";
}

ImFont* TryLoad(const std::string& file, float px, bool bold = false) {
    // Latin-1 (accents FR) + tirets, puces, fleches, comparateurs, lettres grecques (tau).
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0152, 0x0153, 0x0391, 0x03C9, 0x2010, 0x2027, 0x2030, 0x203A,
                                     0x2190, 0x2193, 0x2212, 0x2212, 0x2264, 0x2265, 0};
    const std::string path = FontsDir() + file;
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;
    ImFontConfig cfg;
    // FreeType : hinting leger = glyphes alignes sur la grille de pixels (net) sans deformer les formes.
    cfg.FontBuilderFlags = ImGuiFreeTypeBuilderFlags_LightHinting;
    cfg.PixelSnapH = true;
    cfg.RasterizerMultiply = bold ? 1.f : 1.08f;  // traits fins legerement plus denses : meilleure lisibilite
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), px, &cfg, ranges);
}

ImFont* FirstOf(std::initializer_list<const char*> files, float px, bool bold = false) {
    for (const char* f : files)
        if (ImFont* font = TryLoad(f, px, bold)) return font;
    return nullptr;
}

}  // namespace

const char* ThemeName(ThemeId t) {
    switch (t) {
        case ThemeId::Light: return "Clair";
        case ThemeId::Black: return "Noir profond";
        case ThemeId::System: return "Système";
        default: return "Sombre";
    }
}

const char* ThemeKey(ThemeId t) {
    switch (t) {
        case ThemeId::Light: return "light";
        case ThemeId::Black: return "black";
        case ThemeId::System: return "system";
        default: return "dark";
    }
}

ThemeId ThemeFromKey(const char* k) {
    if (!k) return ThemeId::Dark;
    if (!std::strcmp(k, "light")) return ThemeId::Light;
    if (!std::strcmp(k, "black")) return ThemeId::Black;
    if (!std::strcmp(k, "system")) return ThemeId::System;
    return ThemeId::Dark;
}

bool SystemPrefersLight() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS)
        return false;  // inconnu : sombre
    return v != 0;
}

void SetTheme(ThemeId t) {
    g_theme = t;
    const ThemeId eff = t == ThemeId::System ? (SystemPrefersLight() ? ThemeId::Light : ThemeId::Dark) : t;
    Load(eff == ThemeId::Light ? kLight : eff == ThemeId::Black ? kBlack : kDark);
    g_light = eff == ThemeId::Light;
}

ThemeId CurrentTheme() { return g_theme; }
float UiScale() { return g_scale; }
bool CurrentIsLight() { return g_light; }

void LoadFonts(float s) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    g_fonts = Fonts{};
    // La premiere police chargee devient la police par defaut.
    g_fonts.ui = FirstOf({"segoeui.ttf", "SegUIVar.ttf"}, 16.f * s);
    if (!g_fonts.ui) g_fonts.ui = io.Fonts->AddFontDefault();
    g_fonts.uiBold = FirstOf({"seguisb.ttf", "segoeuib.ttf"}, 16.f * s, true);
    if (!g_fonts.uiBold) g_fonts.uiBold = g_fonts.ui;
    g_fonts.mono = FirstOf({"CascadiaMono.ttf", "consola.ttf", "cour.ttf"}, 15.f * s);
    if (!g_fonts.mono) g_fonts.mono = g_fonts.ui;
    g_fonts.monoBig = FirstOf({"CascadiaMono.ttf", "consola.ttf", "cour.ttf"}, 26.f * s);
    if (!g_fonts.monoBig) g_fonts.monoBig = g_fonts.mono;
    g_fonts.title = FirstOf({"segoeuib.ttf", "seguisb.ttf"}, 28.f * s, true);
    if (!g_fonts.title) g_fonts.title = g_fonts.uiBold;
    g_fonts.cardTitle = FirstOf({"seguisb.ttf", "segoeuib.ttf"}, 17.f * s, true);
    if (!g_fonts.cardTitle) g_fonts.cardTitle = g_fonts.uiBold;
    g_fonts.caps = FirstOf({"seguisb.ttf", "segoeuib.ttf"}, 12.f * s, true);
    if (!g_fonts.caps) g_fonts.caps = g_fonts.ui;
    io.FontDefault = g_fonts.ui;
    io.Fonts->Build();
}

void ApplyStyle(float s) {
    g_scale = s;
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();  // repart des valeurs par defaut : ScaleAllSizes ne s'accumule pas
    st.WindowRounding = 0.f;
    st.ChildRounding = 12.f;
    st.FrameRounding = 7.f;
    st.PopupRounding = 8.f;
    st.GrabRounding = 8.f;
    st.TabRounding = 7.f;
    st.ScrollbarRounding = 8.f;
    st.WindowBorderSize = 0.f;
    st.ChildBorderSize = 1.f;
    st.FrameBorderSize = 0.f;
    st.PopupBorderSize = 1.f;
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(12, 7);
    st.ItemSpacing = ImVec2(10, 9);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.ScrollbarSize = 11.f;
    st.CellPadding = ImVec2(8, 5);
    st.SelectableTextAlign = ImVec2(0.f, 0.5f);
    st.GrabMinSize = 14.f;
    st.DisabledAlpha = 0.45f;

    ImVec4* c = st.Colors;
    const bool L = pal::IsLight;
    c[ImGuiCol_Text] = HexV4(pal::Text);
    c[ImGuiCol_TextDisabled] = HexV4(pal::TextFaint);
    c[ImGuiCol_WindowBg] = HexV4(pal::Bg);
    c[ImGuiCol_ChildBg] = HexV4(pal::Panel);
    c[ImGuiCol_PopupBg] = HexV4(pal::Panel);
    c[ImGuiCol_Border] = HexV4(pal::Border);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = HexV4(pal::Control);
    c[ImGuiCol_FrameBgHovered] = HexV4(pal::ControlHover);
    c[ImGuiCol_FrameBgActive] = HexV4(pal::ControlActive);
    c[ImGuiCol_Button] = HexV4(pal::Control);
    c[ImGuiCol_ButtonHovered] = HexV4(pal::ControlHover);
    c[ImGuiCol_ButtonActive] = HexV4(pal::ControlActive);
    c[ImGuiCol_Header] = HexV4(pal::Green, L ? 0.14f : 0.12f);
    c[ImGuiCol_HeaderHovered] = HexV4(pal::ControlHover);
    c[ImGuiCol_HeaderActive] = HexV4(pal::ControlActive);
    c[ImGuiCol_Separator] = HexV4(pal::Border);
    c[ImGuiCol_SeparatorHovered] = HexV4(pal::BorderStrong);
    c[ImGuiCol_SeparatorActive] = HexV4(pal::Green);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = HexV4(pal::ControlActive);
    c[ImGuiCol_ScrollbarGrabHovered] = HexV4(pal::BorderStrong);
    c[ImGuiCol_ScrollbarGrabActive] = HexV4(pal::TextFaint);
    c[ImGuiCol_CheckMark] = HexV4(pal::Green);
    c[ImGuiCol_SliderGrab] = HexV4(pal::Green);
    c[ImGuiCol_SliderGrabActive] = HexV4(pal::GreenActive);
    c[ImGuiCol_PlotHistogram] = HexV4(pal::Green);
    c[ImGuiCol_TableHeaderBg] = HexV4(pal::PanelHi);
    c[ImGuiCol_TableBorderStrong] = HexV4(pal::Border);
    c[ImGuiCol_TableBorderLight] = HexV4(pal::Border, 0.7f);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = HexV4(L ? 0x000000 : 0xFFFFFF, L ? 0.025f : 0.02f);
    c[ImGuiCol_TextSelectedBg] = HexV4(pal::Green, 0.25f);
    c[ImGuiCol_NavHighlight] = HexV4(pal::Green, 0.6f);
    c[ImGuiCol_ModalWindowDimBg] = HexV4(0x000000, L ? 0.25f : 0.55f);
    st.ScaleAllSizes(s);

    ImPlotStyle& ps = ImPlot::GetStyle();
    ps = ImPlotStyle();
    if (L)
        ImPlot::StyleColorsLight();
    else
        ImPlot::StyleColorsDark();
    ps.Colors[ImPlotCol_FrameBg] = ImVec4(0, 0, 0, 0);
    ps.Colors[ImPlotCol_PlotBg] = HexV4(pal::Deep);
    ps.Colors[ImPlotCol_PlotBorder] = HexV4(pal::Border);
    ps.Colors[ImPlotCol_LegendBg] = HexV4(pal::Panel, 0.92f);
    ps.Colors[ImPlotCol_LegendBorder] = HexV4(pal::Border);
    ps.Colors[ImPlotCol_LegendText] = HexV4(pal::TextDim);
    ps.Colors[ImPlotCol_TitleText] = HexV4(pal::Text);
    ps.Colors[ImPlotCol_InlayText] = HexV4(pal::TextDim);
    ps.Colors[ImPlotCol_AxisText] = HexV4(pal::TextDim);
    ps.Colors[ImPlotCol_AxisGrid] = HexV4(pal::Grid, 0.7f);
    ps.Colors[ImPlotCol_AxisTick] = HexV4(pal::Grid);
    ps.Colors[ImPlotCol_AxisBg] = ImVec4(0, 0, 0, 0);
    ps.Colors[ImPlotCol_AxisBgHovered] = HexV4(pal::ControlHover, 0.5f);
    ps.Colors[ImPlotCol_AxisBgActive] = HexV4(pal::ControlActive, 0.5f);
    ps.Colors[ImPlotCol_Selection] = HexV4(pal::Green);
    ps.Colors[ImPlotCol_Crosshairs] = HexV4(pal::TextDim);
    ps.PlotPadding = ImVec2(8 * s, 8 * s);
    ps.LabelPadding = ImVec2(5 * s, 3 * s);
    ps.LegendPadding = ImVec2(8 * s, 6 * s);
    ps.LegendInnerPadding = ImVec2(6 * s, 4 * s);
    ps.LegendSpacing = ImVec2(6 * s, 2 * s);
    ps.LineWeight = 1.6f * s;
    ps.MarkerSize = 4.f * s;
    ps.MinorAlpha = 0.35f;
}

}  // namespace et::ui
