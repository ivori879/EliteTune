#include "app/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "app/theme.h"
#include "imgui_internal.h"  // ImLerp, ImLengthSqr

namespace et::ui {

namespace {
ImVec2 BadgePad() { return ImVec2(ImGui::GetStyle().FramePadding.x, ImGui::GetStyle().FramePadding.y * 0.7f); }
}  // namespace

ImVec2 BadgeSize(const char* text, ImFont* font) {
    if (font) ImGui::PushFont(font);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    if (font) ImGui::PopFont();
    const ImVec2 pad = BadgePad();
    return ImVec2(ts.x + pad.x * 2 + ts.y * 0.9f, ts.y + pad.y * 2);  // + place pour la pastille
}

void Badge(const char* text, const BadgeStyle& st, ImFont* font) {
    if (font) ImGui::PushFont(font);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 pad = BadgePad();
    const float dotSpace = st.dot ? ts.y * 0.9f : 0.f;
    const ImVec2 size(ts.x + pad.x * 2 + dotSpace, ts.y + pad.y * 2);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float round = ImGui::GetStyle().FrameRounding;
    dl->AddRectFilled(p, p + size, st.bg, round);
    dl->AddRect(p, p + size, st.border, round, 0, 1.f);
    float x = p.x + pad.x;
    if (st.dot) {
        const float r = ts.y * 0.22f;
        dl->AddCircleFilled(ImVec2(x + r, p.y + size.y * 0.5f), r, st.dotColor, 16);
        x += dotSpace;
    }
    dl->AddText(ImVec2(x, p.y + pad.y), st.fg, text);
    ImGui::Dummy(size);
    if (font) ImGui::PopFont();
}

bool BeginCard(const char* id, const char* title, ImVec2 size, ImGuiChildFlags extraFlags) {
    const float s = UiScale();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, HexV4(pal::Panel));
    ImGui::PushStyleColor(ImGuiCol_Border, HexV4(pal::Border));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18 * s, 16 * s));
    const bool open = ImGui::BeginChild(id, size, ImGuiChildFlags_Border | extraFlags,
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    {
        // Relief discret : liseré clair en haut de la carte (theme sombre) ou ombre portee (clair).
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        const float rr = ImGui::GetStyle().ChildRounding;
        if (!pal::IsLight)
            dl->AddLine(ImVec2(wp.x + rr, wp.y + 1.f), ImVec2(wp.x + ws.x - rr, wp.y + 1.f), IM_COL32(255, 255, 255, 10), 1.f);
        else
            ImGui::GetBackgroundDrawList()->AddRectFilled(wp + ImVec2(0, 2.f * s), wp + ws + ImVec2(0, 2.f * s),
                                                          IM_COL32(15, 23, 42, 10), rr);
    }
    if (title && *title) {
        // « Titre|ETIQUETTE » : l'etiquette est alignee a droite, en petites capitales.
        const char* bar = std::strchr(title, '|');
        const std::string head = bar ? std::string(title, bar) : std::string(title);
        const float y0 = ImGui::GetCursorPosY();
        ImGui::PushFont(g_fonts.cardTitle);
        ImGui::TextUnformatted(head.c_str());
        const float h = ImGui::GetTextLineHeight();
        ImGui::PopFont();
        if (bar && bar[1]) {
            // Etiquette en pastille discrete, alignee a droite sur la ligne du titre.
            const ImVec2 cur = ImGui::GetCursorPos();
            ImGui::PushFont(g_fonts.caps);
            const ImVec2 ts = ImGui::CalcTextSize(bar + 1);
            const ImVec2 pad(7 * s, 3 * s);
            const ImVec2 local(ImGui::GetWindowWidth() - 18 * s - ts.x - pad.x * 2, y0 + (h - ts.y - pad.y * 2) * 0.5f);
            const ImVec2 sp = ImGui::GetWindowPos() + local - ImVec2(ImGui::GetScrollX(), ImGui::GetScrollY());
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(sp, sp + ts + pad * 2, Hex(pal::Control), 5 * s);
            dl->AddText(sp + pad, Hex(pal::TextDim), bar + 1);
            ImGui::PopFont();
            ImGui::SetCursorPos(cur);
        }
        ImGui::Dummy(ImVec2(0, 6 * s));
    }
    return open;
}

void Overline(const char* text, uint32_t color) {
    ImGui::PushFont(g_fonts.caps);
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(color));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

bool Chip(const char* label, bool selected, ImVec2 size) {
    const float s = UiScale();
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, HexV4(pal::Green, pal::IsLight ? 0.13f : 0.15f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, HexV4(pal::Green, 0.22f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, HexV4(pal::Green, 0.28f));
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::Green));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::TextStrong));
    }
    const bool clicked = ImGui::Button(label, size);
    if (selected) {
        // Contour accent : l'etat choisi se lit sans dependre de la seule couleur de fond.
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), Hex(pal::Green, 110),
                                            ImGui::GetStyle().FrameRounding, 0, 1.f * s);
        ImGui::PopStyleColor(4);
    } else {
        ImGui::PopStyleColor();
    }
    return clicked;
}

bool ChipCheck(const char* label, bool* v) {
    // Case a cocher sous forme de bouton : carre (vide ou coche) suivi du libelle.
    const float s = UiScale();
    const float box = 13 * s, gap = 8 * s;
    const char* end = ImGui::FindRenderedTextEnd(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    const ImVec2 size(pad.x * 2 + box + gap + ts.x, pad.y * 2 + ts.y);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##chk", size);
    ImGui::PopID();
    if (clicked) *v = !*v;
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bg = *v ? Hex(pal::Green, act ? 70 : hov ? 54 : 38)
                        : Hex(act ? pal::ControlActive : hov ? pal::ControlHover : pal::Control);
    dl->AddRectFilled(p, p + size, bg, ImGui::GetStyle().FrameRounding);
    if (*v) dl->AddRect(p, p + size, Hex(pal::Green, 110), ImGui::GetStyle().FrameRounding, 0, 1.f * s);
    const ImU32 fg = Hex(*v ? pal::Green : pal::TextStrong);
    const ImVec2 b0(p.x + pad.x, p.y + (size.y - box) * 0.5f);
    if (*v) {
        dl->AddRectFilled(b0, b0 + ImVec2(box, box), Hex(pal::Green), 3.5f * s);
        const ImU32 tick = Hex(pal::OnAccent);
        dl->AddLine(b0 + ImVec2(box * 0.24f, box * 0.53f), b0 + ImVec2(box * 0.43f, box * 0.72f), tick, 1.8f * s);
        dl->AddLine(b0 + ImVec2(box * 0.43f, box * 0.72f), b0 + ImVec2(box * 0.78f, box * 0.30f), tick, 1.8f * s);
    } else {
        dl->AddRect(b0, b0 + ImVec2(box, box), Hex(pal::TextFaint), 3.5f * s, 0, 1.3f * s);
    }
    dl->AddText(ImVec2(b0.x + box + gap, p.y + pad.y), fg, label, end);
    return clicked;
}

bool ThinSlider(const char* label, float* v, float vmin, float vmax, const char* fmt, float labelW, float width) {
    const float s = UiScale();
    const float h = ImGui::GetFrameHeight();
    const float w = width > 0.f ? width : ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h));
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    char val[48];
    std::snprintf(val, sizeof(val), fmt, *v);
    ImGui::PushFont(g_fonts.mono);
    const float valW = std::max(ImGui::CalcTextSize("100.0 %").x, ImGui::CalcTextSize(val).x);
    ImGui::PopFont();
    const char* end = ImGui::FindRenderedTextEnd(label);
    const float ty = p.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
    dl->AddText(ImVec2(p.x, ty), Hex(pal::TextStrong), label, end);

    const float r = 6.f * s;
    const float x0 = p.x + labelW + r, x1 = p.x + w - valW - 14 * s - r;
    const float cy = p.y + h * 0.5f;
    bool changed = false;
    if (x1 > x0 + 4) {
        ImGui::SetCursorScreenPos(ImVec2(x0 - r, p.y));
        ImGui::PushID(label);
        ImGui::InvisibleButton("##ts", ImVec2(x1 - x0 + 2 * r, h));
        ImGui::PopID();
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        if (act) {
            const ImGuiIO& io = ImGui::GetIO();
            float nv;
            if (io.KeyShift)  // reglage fin : 1/10 du deplacement de la souris
                nv = *v + io.MouseDelta.x / (x1 - x0) * (vmax - vmin) * 0.1f;
            else
                nv = vmin + std::clamp((io.MousePos.x - x0) / (x1 - x0), 0.f, 1.f) * (vmax - vmin);
            nv = std::clamp(nv, vmin, vmax);
            if (nv != *v) {
                *v = nv;
                changed = true;
            }
        }
        const float t = vmax > vmin ? std::clamp((*v - vmin) / (vmax - vmin), 0.f, 1.f) : 0.f;
        const float th = 4.f * s;
        dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), Hex(pal::ControlActive), th);
        const float gx = x0 + (x1 - x0) * t;
        dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(gx, cy + th * 0.5f), Hex(pal::Green), th);
        const float kr = r + (hov || act ? 1.5f * s : 0.f);
        if (hov || act) dl->AddCircleFilled(ImVec2(gx, cy), kr + 5.f * s, Hex(pal::Green, 40), 24);
        dl->AddCircleFilled(ImVec2(gx, cy), kr, Hex(pal::Green), 24);
        dl->AddCircleFilled(ImVec2(gx, cy), kr * 0.42f, Hex(pal::IsLight ? 0xFFFFFF : pal::OnAccent, 200), 16);
    }
    ImGui::PushFont(g_fonts.mono);
    const float vw = ImGui::CalcTextSize(val).x;
    dl->AddText(ImVec2(p.x + w - vw, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f), Hex(pal::Text), val);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(after);
    // Infobulle de la ligne : derniere entree = rail (IsItemHovered des appelants).
    return changed;
}

bool PrimaryButton(const char* label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, HexV4(pal::Green));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, HexV4(pal::GreenHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, HexV4(pal::GreenActive));
    ImGui::PushStyleColor(ImGuiCol_Text, HexV4(pal::OnAccent));
    ImGui::PushFont(g_fonts.uiBold);
    const bool c = ImGui::Button(label, size);
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    return c;
}
void EndCard() { ImGui::EndChild(); }

void Radar(const char* id, float size, const RadarInput& in) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(size, size));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1 = p0 + ImVec2(size, size);
    const ImVec2 c = p0 + ImVec2(size * 0.5f, size * 0.5f);
    const float zoom = std::clamp(in.zoom, 1.f, 50.f);
    const float R = size * 0.5f * 0.86f * zoom;  // echelle : 1.0 normalise -> R pixels
    const float Rv = size * 0.5f * 0.86f;         // rayon visible des anneaux
    auto toScreen = [&](Vec2 v) { return ImVec2(c.x + v.x * R, c.y - v.y * R); };

    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, Hex(pal::Deep), 8.f * UiScale());

    // Plage XInput (carre +-1) en pointilles : les diagonales brutes peuvent depasser le cercle.
    {
        const ImVec2 a = c - ImVec2(R, R), b = c + ImVec2(R, R);
        const ImVec2 corners[5] = {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y), a};
        for (int k = 0; k < 4; ++k) {
            const ImVec2 u = corners[k], v = corners[k + 1];
            const float len = std::sqrt(ImLengthSqr(v - u));
            const int dashes = static_cast<int>(len / 8.f);
            for (int d = 0; d < dashes; d += 2) {
                const float t0 = d / static_cast<float>(dashes), t1 = (d + 1) / static_cast<float>(dashes);
                dl->AddLine(ImLerp(u, v, t0), ImLerp(u, v, t1), Hex(pal::Grid, 140), 1.f);
            }
        }
    }

    // Grille polaire.
    for (int k = 0; k < 8; ++k) {
        const float a = k * 3.14159265f / 4.f;
        dl->AddLine(c, c + ImVec2(std::cos(a) * Rv, std::sin(a) * Rv), Hex(pal::Grid, 120), 1.f);
    }
    for (int i = 1; i <= 4; ++i) {
        const bool outer = i == 4 && zoom == 1.f;
        dl->AddCircle(c, Rv * i / 4.f, Hex(outer ? pal::RadarRing : pal::Grid), 96, outer ? 1.5f : 1.f);
        char lbl[12];
        snprintf(lbl, sizeof(lbl), "%.3g", i * 25.0 / zoom);  // en % de la course (3 chiffres significatifs)
        const float fs = g_fonts.mono->FontSize * 0.74f;
        const ImVec2 tsz = g_fonts.mono->CalcTextSizeA(fs, FLT_MAX, 0.f, lbl);
        // A l'interieur de chaque anneau, juste sous l'axe : jamais coupe par le bord du radar.
        dl->AddText(g_fonts.mono, fs, ImVec2(c.x + Rv * i / 4.f - tsz.x - 3.f * UiScale(), c.y + 2.f * UiScale()),
                    Hex(pal::TextFaint), lbl);
    }
    // Graduations exterieures tous les 10 degres (plus longues tous les 45).
    if (zoom == 1.f) {
        for (int k = 0; k < 72; ++k) {
            const float a = k * 3.14159265f / 36.f;
            const bool major = k % 9 == 0;
            if (k % 2 && !major) continue;
            const ImVec2 d(std::cos(a), std::sin(a));
            dl->AddLine(c + d * (Rv * 1.04f), c + d * (Rv * (major ? 1.09f : 1.065f)), Hex(pal::Grid, major ? 255 : 170), 1.f);
        }
    }
    if (zoom > 1.f) {
        char z[16];
        snprintf(z, sizeof(z), "zoom x%g", zoom);
        dl->AddText(p0 + ImVec2(8, 6), Hex(pal::Amber), z);
    }

    // --- Calques de diagnostic ---
    if (in.radii && in.radiiCount > 2) {
        constexpr float kTau = 6.2831853f;
        for (int k = 0; k < in.radiiCount; ++k) {
            const float r = in.radii[k];
            if (r <= 0.f) continue;
            const float a0 = kTau * k / in.radiiCount, a1 = kTau * (k + 1) / in.radiiCount;
            // Secteur couvert : arc au rayon atteint ; vert si proche de 100 %, ambre sinon, rouge si clippe.
            const uint32_t col = r >= 1.2f ? pal::Red : std::fabs(r - 1.f) <= 0.05f ? pal::Green : pal::Amber;
            dl->AddTriangleFilled(c, toScreen({r * std::cos(a0), r * std::sin(a0)}),
                                  toScreen({r * std::cos(a1), r * std::sin(a1)}), Hex(col, 40));
            dl->AddLine(toScreen({r * std::cos(a0), r * std::sin(a0)}), toScreen({r * std::cos(a1), r * std::sin(a1)}),
                        Hex(col, 220), 2.f);
        }
    }
    if (in.suggestRadius > 0.f) {
        const ImVec2 sc = toScreen(in.suggestCenter);
        const float rr = in.suggestRadius * R;
        constexpr int kSeg = 64;
        for (int k = 0; k < kSeg; k += 2) {
            const float a0 = 6.2831853f * k / kSeg, a1 = 6.2831853f * (k + 1) / kSeg;
            dl->AddLine(sc + ImVec2(std::cos(a0), std::sin(a0)) * rr, sc + ImVec2(std::cos(a1), std::sin(a1)) * rr,
                        Hex(pal::Green, 220), 1.5f);
        }
    }
    if (in.marks) {
        for (const Vec2& m : *in.marks) {
            const ImVec2 s = toScreen(m);
            dl->AddLine(s - ImVec2(4, 4), s + ImVec2(4, 4), Hex(pal::Amber), 1.5f);
            dl->AddLine(s - ImVec2(4, -4), s + ImVec2(4, -4), Hex(pal::Amber), 1.5f);
        }
    }
    if (in.hasMean) {
        const ImVec2 s = toScreen(in.mean);
        dl->AddLine(s - ImVec2(7, 0), s + ImVec2(7, 0), Hex(pal::Red), 2.f);
        dl->AddLine(s - ImVec2(0, 7), s + ImVec2(0, 7), Hex(pal::Red), 2.f);
    }

    // Grille deformee : on fait passer des cercles (20 a 100 %) et des rayons (tous les 15 degres)
    // de l'espace d'entree dans le moteur, et on dessine ou ils arrivent en sortie.
    if (in.params && in.layers.grid) {
        const StickParams& p = *in.params;
        constexpr float kTau = 6.2831853f;
        const ImU32 gc = Hex(pal::Green, 70);
        ImVec2 pts[97];
        for (int ring = 1; ring <= 5; ++ring) {
            const float r = ring * 0.2f;
            for (int k = 0; k <= 96; ++k) {
                const float a = kTau * k / 96.f;
                pts[k] = toScreen(ProcessStick({p.center.x + r * std::cos(a), p.center.y + r * std::sin(a)}, p));
            }
            dl->AddPolyline(pts, 97, gc, ImDrawFlags_None, ring == 5 ? 1.4f : 1.f);
        }
        for (int s = 0; s < 24; ++s) {
            const float a = kTau * s / 24.f;
            for (int k = 0; k <= 32; ++k) {
                const float r = k / 32.f;
                pts[k] = toScreen(ProcessStick({p.center.x + r * std::cos(a), p.center.y + r * std::sin(a)}, p));
            }
            dl->AddPolyline(pts, 33, gc, ImDrawFlags_None, 1.f);
        }
    }

    if (in.params && in.layers.zones) {
        const StickParams& p = *in.params;
        const ImU32 zone = Hex(pal::Amber, 34), edge = Hex(pal::Amber, 150);
        const ImVec2 off(p.center.x * R, -p.center.y * R);  // deadzones centrees sur le centre corrige
        const ImVec2 cc = c + off;
        if (p.gate == Gate::Square) {
            const float w = p.inner * R;
            if (w > 0.5f) {
                dl->AddRectFilled(ImVec2(cc.x - w, c.y - R), ImVec2(cc.x + w, c.y + R), zone);
                dl->AddRectFilled(ImVec2(c.x - R, cc.y - w), ImVec2(c.x + R, cc.y + w), zone);
            }
            const float L = (1.f - p.outer) * R;
            dl->AddRect(cc - ImVec2(L, L), cc + ImVec2(L, L), edge, 0.f, 0, 1.2f);
        } else {
            if (p.inner > 0.f) {
                dl->AddCircleFilled(cc, p.inner * R, zone, 64);
                dl->AddCircle(cc, p.inner * R, Hex(pal::Amber, 90), 64, 1.f);
            }
            dl->AddCircle(cc, (1.f - p.outer) * R, edge, 96, 1.2f);
        }
    }

    if (in.connected) {
        // Trainees recentes (fondu) : brute en cyan, traitee en vert.
        auto trail = [&](const std::deque<Vec2>* t, uint32_t col) {
            if (!t || t->empty()) return;
            const size_t n = t->size();
            size_t i = 0;
            for (const Vec2& v : *t) {
                const float age = static_cast<float>(i++) / static_cast<float>(n);
                dl->AddCircleFilled(toScreen(v), 1.7f * UiScale(), Hex(col, static_cast<uint8_t>(20 + 90 * age)), 8);
            }
        };
        const float u = UiScale();
        const bool showOut = in.showOut && in.layers.out;
        if (in.layers.raw) trail(in.trail, pal::Cyan);
        if (showOut) trail(in.outTrail, pal::Green);

        const ImVec2 pr = toScreen(in.raw);
        if (showOut) {
            const ImVec2 po = toScreen(in.out);
            if (in.layers.raw && ImLengthSqr(po - pr) > 2.f) dl->AddLine(pr, po, Hex(pal::TextDim, 150), 1.f);
            dl->AddCircleFilled(po, 11.f * u, Hex(pal::Green, 50), 24);
            dl->AddCircleFilled(po, 5.5f * u, Hex(pal::Green), 24);
        }
        if (in.layers.raw) {
            const bool clipping = std::fabs(in.raw.x) >= 0.999f || std::fabs(in.raw.y) >= 0.999f;
            dl->AddCircle(pr, 7.5f * u, Hex(clipping ? pal::Red : pal::Cyan), 32, 1.8f * u);
            dl->AddCircleFilled(pr, 1.8f * u, Hex(clipping ? pal::Red : pal::Cyan), 8);
        }
    } else {
        // Repere de centre en attente d'une manette.
        dl->AddCircle(c, 6.f, Hex(pal::Green, 200), 24, 1.2f);
        dl->AddLine(c - ImVec2(4, 0), c + ImVec2(4, 0), Hex(pal::Green, 200), 1.f);
        dl->AddLine(c - ImVec2(0, 4), c + ImVec2(0, 4), Hex(pal::Green, 200), 1.f);
    }
    dl->PopClipRect();
}

}  // namespace et::ui
