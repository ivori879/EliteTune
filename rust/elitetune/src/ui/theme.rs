//! Themes (sombre, noir profond, clair, systeme), polices et style egui.
//! La palette courante vit dans un thread_local : tout le code de dessin lit `pal()` a chaque image,
//! un changement de theme est donc visible a l'image suivante, sans redemarrage.

use std::cell::Cell;
use std::sync::Arc;

use egui::{Color32, CornerRadius, FontData, FontDefinitions, FontFamily, FontId, Margin, Stroke, TextStyle, Visuals};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum ThemeId {
    #[default]
    Dark,
    Light,
    Black,
    System,
}

impl ThemeId {
    pub const ALL: [ThemeId; 4] = [ThemeId::Dark, ThemeId::Black, ThemeId::Light, ThemeId::System];

    pub fn name(self) -> &'static str {
        match self {
            ThemeId::Light => "Clair",
            ThemeId::Black => "Noir profond",
            ThemeId::System => "Système",
            ThemeId::Dark => "Sombre",
        }
    }

    /// Cle de session.
    pub fn key(self) -> &'static str {
        match self {
            ThemeId::Light => "light",
            ThemeId::Black => "black",
            ThemeId::System => "system",
            ThemeId::Dark => "dark",
        }
    }

    pub fn from_key(k: &str) -> ThemeId {
        match k {
            "light" => ThemeId::Light,
            "black" => ThemeId::Black,
            "system" => ThemeId::System,
            _ => ThemeId::Dark,
        }
    }
}

/// Reglage Windows « mode des applications ».
pub fn system_prefers_light() -> bool {
    use windows::core::w;
    use windows::Win32::System::Registry::{RegGetValueW, HKEY_CURRENT_USER, RRF_RT_REG_DWORD};
    let mut v: u32 = 0;
    let mut sz = 4u32;
    let r = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            w!("Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
            w!("AppsUseLightTheme"),
            RRF_RT_REG_DWORD,
            None,
            Some(&mut v as *mut u32 as *mut _),
            Some(&mut sz),
        )
    };
    r.is_ok() && v != 0 // inconnu : sombre
}

#[derive(Clone, Copy, Debug)]
pub struct Palette {
    // Surfaces
    pub bg: Color32,
    pub side: Color32,
    pub panel: Color32,
    pub panel_hi: Color32,
    pub deep: Color32,
    pub control: Color32,
    pub control_hover: Color32,
    pub control_active: Color32,
    pub border: Color32,
    pub border_strong: Color32,
    pub grid: Color32,
    pub radar_ring: Color32,
    pub radar_axis: Color32,
    // Texte
    pub text: Color32,
    pub text_strong: Color32,
    pub text_dim: Color32,
    pub text_faint: Color32,
    // Accents
    pub green: Color32,
    pub green_hover: Color32,
    pub green_active: Color32,
    pub on_accent: Color32,
    pub cyan: Color32,
    pub indigo: Color32,
    pub amber: Color32,
    pub red: Color32,
    pub red_active: Color32,
    pub btn_a: Color32,
    pub btn_b: Color32,
    pub btn_x: Color32,
    pub btn_y: Color32,
    pub light: bool,
}

const fn hex(rgb: u32) -> Color32 {
    Color32::from_rgb((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8)
}

/// Couleur avec alpha (0..255), non premultipliee.
pub fn alpha(c: Color32, a: u8) -> Color32 {
    Color32::from_rgba_unmultiplied(c.r(), c.g(), c.b(), a)
}

/// Sombre : gris neutres legerement bleutes, accent vert citron.
pub const DARK: Palette = Palette {
    bg: hex(0x0E0E10), side: hex(0x131316), panel: hex(0x17171B), panel_hi: hex(0x1D1D22), deep: hex(0x101013),
    control: hex(0x222228), control_hover: hex(0x2A2A31), control_active: hex(0x33333B), border: hex(0x26262C),
    border_strong: hex(0x34343C), grid: hex(0x303037), radar_ring: hex(0x4A4A52), radar_axis: hex(0x3A3A42),
    text: hex(0xF4F4F5), text_strong: hex(0xE4E4E7), text_dim: hex(0xA1A1AA), text_faint: hex(0x71717A),
    green: hex(0xA3E635), green_hover: hex(0xB8F25C), green_active: hex(0x8CCB2A), on_accent: hex(0x101012),
    cyan: hex(0x38BDF8), indigo: hex(0xA5B4FC), amber: hex(0xFBBF24), red: hex(0xF87171), red_active: hex(0xDC2626),
    btn_a: hex(0x4ADE80), btn_b: hex(0xF87171), btn_x: hex(0x60A5FA), btn_y: hex(0xFACC15), light: false,
};

/// Noir profond : pour ecrans OLED et pieces sombres.
pub const BLACK: Palette = Palette {
    bg: hex(0x000000), side: hex(0x08080A), panel: hex(0x0E0E11), panel_hi: hex(0x15151A), deep: hex(0x050507),
    control: hex(0x19191E), control_hover: hex(0x212127), control_active: hex(0x2A2A31), border: hex(0x1C1C21),
    border_strong: hex(0x2A2A31), grid: hex(0x24242A), radar_ring: hex(0x3F3F46), radar_axis: hex(0x2E2E35),
    text: hex(0xF4F4F5), text_strong: hex(0xE4E4E7), text_dim: hex(0x9D9DA6), text_faint: hex(0x6B6B74),
    green: hex(0xA3E635), green_hover: hex(0xB8F25C), green_active: hex(0x8CCB2A), on_accent: hex(0x000000),
    cyan: hex(0x38BDF8), indigo: hex(0xA5B4FC), amber: hex(0xFBBF24), red: hex(0xF87171), red_active: hex(0xDC2626),
    btn_a: hex(0x4ADE80), btn_b: hex(0xF87171), btn_x: hex(0x60A5FA), btn_y: hex(0xFACC15), light: false,
};

/// Clair : accents assombris pour rester lisibles sur blanc.
pub const LIGHT: Palette = Palette {
    bg: hex(0xF3F4F7), side: hex(0xFBFBFC), panel: hex(0xFFFFFF), panel_hi: hex(0xF6F7F9), deep: hex(0xF2F3F6),
    control: hex(0xECEDF1), control_hover: hex(0xE3E5EA), control_active: hex(0xD8DBE2), border: hex(0xE1E3E8),
    border_strong: hex(0xCBCED6), grid: hex(0xDCDFE5), radar_ring: hex(0xB2B6BF), radar_axis: hex(0xC8CBD3),
    text: hex(0x18181B), text_strong: hex(0x27272A), text_dim: hex(0x52525B), text_faint: hex(0x7C7C87),
    green: hex(0x5B9A0B), green_hover: hex(0x6BAF12), green_active: hex(0x4A7F09), on_accent: hex(0xFFFFFF),
    cyan: hex(0x0284C7), indigo: hex(0x4F46E5), amber: hex(0xB45309), red: hex(0xDC2626), red_active: hex(0xB91C1C),
    btn_a: hex(0x16A34A), btn_b: hex(0xDC2626), btn_x: hex(0x2563EB), btn_y: hex(0xCA8A04), light: true,
};

thread_local! {
    static PAL: Cell<Palette> = const { Cell::new(DARK) };
}

/// Palette courante (copie).
pub fn pal() -> Palette {
    PAL.with(|p| p.get())
}

/// Remplit la palette pour le theme (System : selon Windows). Renvoie la palette appliquee.
pub fn set_theme(t: ThemeId) -> Palette {
    let eff = if t == ThemeId::System { if system_prefers_light() { ThemeId::Light } else { ThemeId::Dark } } else { t };
    let p = match eff {
        ThemeId::Light => LIGHT,
        ThemeId::Black => BLACK,
        _ => DARK,
    };
    PAL.with(|c| c.set(p));
    p
}

// --- Polices -----------------------------------------------------------------------------

pub const SEMIBOLD: &str = "semibold";
pub const BOLD: &str = "bold";

pub fn f_ui(size: f32) -> FontId {
    FontId::new(size, FontFamily::Proportional)
}
pub fn f_semi(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name(SEMIBOLD.into()))
}
pub fn f_bold(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name(BOLD.into()))
}
pub fn f_mono(size: f32) -> FontId {
    FontId::new(size, FontFamily::Monospace)
}

/// Tailles de l'interface (en points ; egui applique l'echelle Windows et la taille choisie).
pub mod sz {
    pub const UI: f32 = 15.0;
    pub const MONO: f32 = 14.0;
    pub const MONO_BIG: f32 = 24.0;
    pub const TITLE: f32 = 26.0;
    pub const CARD_TITLE: f32 = 16.0;
    pub const CAPS: f32 = 11.0;
}

fn load_font(files: &[&str]) -> Option<Vec<u8>> {
    let dir = std::env::var_os("WINDIR").map(std::path::PathBuf::from).unwrap_or_else(|| "C:\\Windows".into()).join("Fonts");
    files.iter().find_map(|f| std::fs::read(dir.join(f)).ok())
}

/// Segoe UI (texte), Segoe UI Semibold / Bold (titres) et Cascadia Mono / Consolas (valeurs).
/// Polices du systeme lues sur place : rien n'est embarque. Repli sur les polices d'egui.
pub fn install_fonts(ctx: &egui::Context) {
    let mut defs = FontDefinitions::default();
    let mut add = |name: &str, files: &[&str]| -> bool {
        match load_font(files) {
            Some(bytes) => {
                defs.font_data.insert(name.to_string(), Arc::new(FontData::from_owned(bytes)));
                true
            }
            None => false,
        }
    };
    let ui = add("segoe", &["segoeui.ttf"]);
    let semi = add("segoe-sb", &["seguisb.ttf", "segoeuib.ttf"]);
    let bold = add("segoe-b", &["segoeuib.ttf", "seguisb.ttf"]);
    let mono = add("mono", &["CascadiaMono.ttf", "consola.ttf"]);
    let sym = add("symbols", &["seguisym.ttf"]); // fleches, puces : repli
    let prop = defs.families.entry(FontFamily::Proportional).or_default();
    if ui {
        prop.insert(0, "segoe".into());
    }
    if sym {
        prop.push("symbols".into());
    }
    let base_prop = prop.clone();
    let mut fam = |name: &str, first: Option<&str>| {
        let mut v = Vec::new();
        if let Some(f) = first {
            v.push(f.to_string());
        }
        v.extend(base_prop.iter().cloned());
        defs.families.insert(FontFamily::Name(name.into()), v);
    };
    fam(SEMIBOLD, semi.then_some("segoe-sb"));
    fam(BOLD, bold.then_some("segoe-b"));
    let monos = defs.families.entry(FontFamily::Monospace).or_default();
    if mono {
        monos.insert(0, "mono".into());
    }
    if sym {
        monos.push("symbols".into());
    }
    ctx.set_fonts(defs);
}

/// Style egui (marges, arrondis, couleurs des widgets) pour la palette donnee.
pub fn apply_style(ctx: &egui::Context, p: &Palette) {
    let mut v = if p.light { Visuals::light() } else { Visuals::dark() };
    v.panel_fill = p.bg;
    v.window_fill = p.panel;
    v.extreme_bg_color = p.deep;
    v.faint_bg_color = p.panel_hi;
    v.window_stroke = Stroke::new(1.0, p.border);
    v.window_corner_radius = CornerRadius::same(10);
    v.menu_corner_radius = CornerRadius::same(8);
    v.override_text_color = Some(p.text);
    v.hyperlink_color = p.cyan;
    v.warn_fg_color = p.amber;
    v.error_fg_color = p.red;
    v.selection.bg_fill = alpha(p.green, 64);
    v.selection.stroke = Stroke::new(1.0, p.green);
    v.slider_trailing_fill = true;
    let r = CornerRadius::same(7);
    let w = &mut v.widgets;
    w.noninteractive.bg_fill = p.panel;
    w.noninteractive.weak_bg_fill = p.panel;
    w.noninteractive.bg_stroke = Stroke::new(1.0, p.border);
    w.noninteractive.fg_stroke = Stroke::new(1.0, p.text);
    w.noninteractive.corner_radius = r;
    for (st, bg) in [(&mut w.inactive, p.control), (&mut w.hovered, p.control_hover), (&mut w.active, p.control_active), (&mut w.open, p.control_active)] {
        st.bg_fill = bg;
        st.weak_bg_fill = bg;
        st.bg_stroke = Stroke::NONE;
        st.fg_stroke = Stroke::new(1.0, p.text_strong);
        st.corner_radius = r;
        st.expansion = 0.0;
    }
    w.hovered.fg_stroke = Stroke::new(1.0, p.text);
    ctx.set_visuals(v);

    ctx.all_styles_mut(|s| {
        s.spacing.item_spacing = egui::vec2(9.0, 8.0);
        s.spacing.button_padding = egui::vec2(11.0, 5.0);
        s.spacing.interact_size.y = 28.0;
        s.spacing.window_margin = Margin::same(14);
        s.spacing.menu_margin = Margin::same(8);
        s.spacing.scroll.bar_width = 9.0;
        s.spacing.scroll.floating = true;
        s.text_styles.insert(TextStyle::Body, f_ui(sz::UI));
        s.text_styles.insert(TextStyle::Button, f_ui(sz::UI));
        s.text_styles.insert(TextStyle::Small, f_ui(sz::CAPS));
        s.text_styles.insert(TextStyle::Monospace, f_mono(sz::MONO));
        s.text_styles.insert(TextStyle::Heading, f_bold(sz::TITLE));
        s.interaction.tooltip_delay = 0.25;
        s.visuals.popup_shadow = egui::epaint::Shadow { offset: [0, 4], blur: 16, spread: 0, color: alpha(Color32::BLACK, if p.light { 30 } else { 90 }) };
    });
}

/// Barre de titre Windows assortie au theme : mode sombre (Windows 10 2004+ / 11) et, sous
/// Windows 11, couleur de fond et de texte de la barre. Sans effet sur les versions qui l'ignorent.
pub fn apply_title_bar(hwnd: isize, p: &Palette) {
    use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
    use windows::Win32::Graphics::Dwm::DwmSetWindowAttribute;
    use windows::Win32::UI::Input::KeyboardAndMouse::GetActiveWindow;
    use windows::Win32::UI::WindowsAndMessaging::{SendMessageW, SetWindowPos, SWP_FRAMECHANGED, SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SWP_NOZORDER, WM_NCACTIVATE};
    if hwnd == 0 {
        return;
    }
    let h = HWND(hwnd as *mut _);
    let dark: i32 = if p.light { 0 } else { 1 };
    let bgr = |c: Color32| (c.r() as u32) | ((c.g() as u32) << 8) | ((c.b() as u32) << 16);
    let (cap, txt) = (bgr(p.side), bgr(p.text));
    unsafe {
        use windows::Win32::Graphics::Dwm::DWMWINDOWATTRIBUTE;
        if DwmSetWindowAttribute(h, DWMWINDOWATTRIBUTE(20), &dark as *const i32 as *const _, 4).is_err() {
            let _ = DwmSetWindowAttribute(h, DWMWINDOWATTRIBUTE(19), &dark as *const i32 as *const _, 4); // anciens Windows 10
        }
        let _ = DwmSetWindowAttribute(h, DWMWINDOWATTRIBUTE(35), &cap as *const u32 as *const _, 4); // DWMWA_CAPTION_COLOR
        let _ = DwmSetWindowAttribute(h, DWMWINDOWATTRIBUTE(36), &txt as *const u32 as *const _, 4); // DWMWA_TEXT_COLOR
        let _ = SetWindowPos(h, None, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        // Windows 10 ne repeint la barre de titre qu'a la prochaine (des)activation : on la provoque.
        let active = GetActiveWindow() == h;
        SendMessageW(h, WM_NCACTIVATE, WPARAM((!active) as usize), LPARAM(0));
        SendMessageW(h, WM_NCACTIVATE, WPARAM(active as usize), LPARAM(0));
    }
}
