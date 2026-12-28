//! Widgets maison : pastilles, cartes, boutons de choix, cases, curseurs fins, lignes cle / valeur,
//! radar de joystick. Tout est dessine avec la palette courante (`pal()`).

use std::collections::VecDeque;

use egui::{pos2, vec2, Align2, Color32, CornerRadius, FontId, Pos2, Rect, Response, Sense, Shape, Stroke, StrokeKind, Ui, UiBuilder, Vec2 as EVec2};
use et_core::engine::{process_stick, Gate, StickParams};
use et_core::Vec2;

use super::theme::{alpha, f_mono, f_semi, f_ui, pal, sz};

pub fn text_size(ui: &Ui, text: &str, font: &FontId) -> EVec2 {
    ui.painter().layout_no_wrap(text.to_string(), font.clone(), Color32::WHITE).size()
}

// --- Pastilles ---------------------------------------------------------------------

#[derive(Clone, Copy)]
pub struct BadgeStyle {
    pub fg: Color32,
    pub bg: Color32,
    pub border: Color32,
    pub dot: bool,
    pub dot_color: Color32,
}

pub fn style_for(accent: Color32, dot: bool) -> BadgeStyle {
    BadgeStyle { fg: accent, bg: alpha(accent, 30), border: alpha(accent, 30), dot, dot_color: accent }
}

/// Pastille d'etat neutre : fond de controle, texte normal, point colore seulement pour le sens
/// (vert = en service, ambre = a surveiller, rouge = erreur). La couleur reste dans le point.
pub fn status_style(dot: Option<Color32>) -> BadgeStyle {
    let p = pal();
    BadgeStyle { fg: p.text_strong, bg: p.control, border: p.control, dot: dot.is_some(), dot_color: dot.unwrap_or(Color32::TRANSPARENT) }
}

/// Graduations d'instrument (signature d'EliteTune) : un trait tous les 10 %, plus long a 50 et 100 %.
pub fn graduations(painter: &egui::Painter, x0: f32, x1: f32, y: f32) {
    let p = pal();
    for k in 0..=10 {
        let x = x0 + (x1 - x0) * k as f32 / 10.0;
        let major = k % 5 == 0;
        painter.line_segment([pos2(x, y), pos2(x, y + if major { 5.0 } else { 3.0 })], Stroke::new(1.0, if major { p.radar_ring } else { p.grid }));
    }
}

/// Rectangle de la ligne de titre d'une carte (pour y placer une legende ou un etat a droite).
pub fn card_title_rect(ui: &Ui) -> Rect {
    let title_h = text_size(ui, "Ag", &f_semi(sz::CARD_TITLE)).y;
    let r = ui.max_rect();
    Rect::from_min_size(r.min, vec2(r.width(), title_h))
}

pub fn neutral_style() -> BadgeStyle {
    let p = pal();
    BadgeStyle { fg: p.text_strong, bg: p.control, border: p.control, dot: false, dot_color: Color32::TRANSPARENT }
}

pub fn badge_size(ui: &Ui, text: &str, font: &FontId, dot: bool) -> EVec2 {
    let ts = text_size(ui, text, font);
    vec2(ts.x + 22.0 + if dot { ts.y * 0.9 } else { 0.0 }, ts.y + 8.0)
}

pub fn badge(ui: &mut Ui, text: &str, st: BadgeStyle) -> Response {
    badge_font(ui, text, st, f_ui(sz::UI - 1.0))
}

pub fn badge_font(ui: &mut Ui, text: &str, st: BadgeStyle, font: FontId) -> Response {
    let size = badge_size(ui, text, &font, st.dot);
    let (rect, resp) = ui.allocate_exact_size(size, Sense::hover());
    paint_badge(ui, rect, text, st, &font);
    resp
}

pub fn paint_badge(ui: &Ui, rect: Rect, text: &str, st: BadgeStyle, font: &FontId) {
    let p = ui.painter();
    p.rect_filled(rect, CornerRadius::same(8), st.bg);
    p.rect_stroke(rect, CornerRadius::same(8), Stroke::new(1.0, st.border), StrokeKind::Inside);
    let ts = text_size(ui, text, font);
    let mut x = rect.left() + 11.0;
    if st.dot {
        let r = ts.y * 0.22;
        p.circle_filled(pos2(x + r, rect.center().y), r, st.dot_color);
        x += ts.y * 0.9;
    }
    p.text(pos2(x, rect.center().y), Align2::LEFT_CENTER, text, font.clone(), st.fg);
}

// --- Cartes --------------------------------------------------------------------------

pub const CARD_PAD: EVec2 = vec2(20.0, 16.0);

/// Carte : fond, bordure, relief discret, titre (et etiquette en pastille a droite).
/// `size.x == 0` : toute la largeur ; `size.y == 0` : hauteur selon le contenu.
pub fn card<R>(ui: &mut Ui, title: &str, tag: &str, size: EVec2, add: impl FnOnce(&mut Ui) -> R) -> R {
    let p = pal();
    let w = if size.x > 0.0 { size.x } else { ui.available_width() };
    let radius = CornerRadius::same(12);
    let header = |ui: &mut Ui| {
        if title.is_empty() {
            return;
        }
        let font = f_semi(sz::CARD_TITLE);
        let r = ui.available_rect_before_wrap();
        let ts = text_size(ui, title, &font);
        ui.painter().text(r.left_top(), Align2::LEFT_TOP, title, font, p.text);
        if !tag.is_empty() {
            // Etiquette discrete, a droite du titre : meta en texte attenue, pas de pastille.
            ui.painter().text(pos2(r.right(), r.top() + ts.y * 0.5), Align2::RIGHT_CENTER, tag, f_mono(sz::CAPS), p.text_faint);
        }
        ui.add_space(ts.y + 8.0);
    };
    if size.y > 0.0 {
        let (rect, _) = ui.allocate_exact_size(vec2(w, size.y), Sense::hover());
        paint_card_bg(ui, rect, radius);
        let inner = rect.shrink2(CARD_PAD);
        let mut child = ui.new_child(UiBuilder::new().max_rect(inner).layout(egui::Layout::top_down(egui::Align::Min)));
        child.set_clip_rect(rect.shrink(1.0).intersect(ui.clip_rect()));
        header(&mut child);
        add(&mut child)
    } else {
        let frame = egui::Frame::new()
            .fill(p.panel)
            .stroke(Stroke::new(1.0, p.border))
            .corner_radius(radius)
            .inner_margin(egui::Margin::symmetric(CARD_PAD.x as i8, CARD_PAD.y as i8));
        let resp = frame.show(ui, |ui| {
            ui.set_width(w - CARD_PAD.x * 2.0 - 2.0);
            // Contenu toujours empile, meme si la carte est placee dans une rangee horizontale.
            ui.with_layout(egui::Layout::top_down(egui::Align::Min), |ui| {
                header(ui);
                add(ui)
            })
            .inner
        });
        let r = resp.response.rect;
        if !p.light {
            ui.painter().line_segment([pos2(r.left() + 12.0, r.top() + 1.0), pos2(r.right() - 12.0, r.top() + 1.0)], Stroke::new(1.0, Color32::from_white_alpha(10)));
        }
        resp.inner
    }
}

fn paint_card_bg(ui: &Ui, rect: Rect, radius: CornerRadius) {
    let p = pal();
    if p.light {
        ui.painter().rect_filled(rect.translate(vec2(0.0, 2.0)), radius, Color32::from_rgba_unmultiplied(15, 23, 42, 10));
    }
    ui.painter().rect_filled(rect, radius, p.panel);
    ui.painter().rect_stroke(rect, radius, Stroke::new(1.0, p.border), StrokeKind::Inside);
    if !p.light {
        // Relief discret : lisere clair en haut de la carte.
        ui.painter().line_segment([pos2(rect.left() + 12.0, rect.top() + 1.0), pos2(rect.right() - 12.0, rect.top() + 1.0)], Stroke::new(1.0, Color32::from_white_alpha(10)));
    }
}

/// Pastille alignee a droite sur la ligne du titre de la carte (a appeler en tete du contenu).
pub fn card_corner_badge(ui: &Ui, text: &str, st: BadgeStyle) {
    let font = f_ui(sz::UI - 1.0);
    let title_h = text_size(ui, "Ag", &f_semi(sz::CARD_TITLE)).y;
    let size = badge_size(ui, text, &font, st.dot);
    let r = ui.max_rect();
    let cy = r.top() + title_h * 0.5;
    let rect = Rect::from_min_size(pos2(r.right() - size.x, cy - size.y * 0.5), size);
    paint_badge(ui, rect, text, st, &font);
}

// --- Textes ------------------------------------------------------------------------------

/// Surtitre en petites capitales.
pub fn overline(ui: &mut Ui, text: &str, color: Color32) {
    ui.label(egui::RichText::new(text).font(f_semi(sz::CAPS)).color(color));
}

pub fn section_label(ui: &mut Ui, text: &str) {
    overline(ui, text, pal().text_dim);
}

pub fn colored(ui: &mut Ui, text: &str, color: Color32) -> Response {
    ui.label(egui::RichText::new(text).color(color))
}

/// Texte qui passe a la ligne, dans la couleur donnee.
pub fn wrapped(ui: &mut Ui, text: &str, color: Color32) -> Response {
    ui.add(egui::Label::new(egui::RichText::new(text).color(color)).wrap_mode(egui::TextWrapMode::Wrap))
}

pub fn faint(ui: &mut Ui, text: &str) -> Response {
    wrapped(ui, text, pal().text_faint)
}

// --- Boutons -------------------------------------------------------------------------------

fn button_rect(ui: &mut Ui, label: &str, font: &FontId, extra: f32, min: EVec2) -> (Rect, Response) {
    let ts = text_size(ui, label, font);
    let h = ui.spacing().interact_size.y.max(ts.y + 10.0);
    let size = vec2((ts.x + 22.0 + extra).max(min.x), h.max(min.y));
    ui.allocate_exact_size(size, Sense::click())
}

/// Bouton de selection (onglet, choix exclusif) : accent quand selectionne.
pub fn chip(ui: &mut Ui, label: &str, selected: bool) -> Response {
    chip_sized(ui, label, selected, EVec2::ZERO)
}

pub fn chip_sized(ui: &mut Ui, label: &str, selected: bool, min: EVec2) -> Response {
    let p = pal();
    let font = f_ui(sz::UI);
    let (rect, resp) = button_rect(ui, label, &font, 0.0, min);
    let enabled = ui.is_enabled();
    let hov = resp.hovered() && enabled;
    let (bg, fg) = if selected {
        (alpha(p.green, if resp.is_pointer_button_down_on() { 72 } else if hov { 56 } else if p.light { 33 } else { 38 }), p.green)
    } else {
        (if resp.is_pointer_button_down_on() { p.control_active } else if hov { p.control_hover } else { p.control }, p.text_strong)
    };
    let r = CornerRadius::same(8);
    let painter = ui.painter();
    let mult = if enabled { 1.0 } else { 0.45 };
    painter.rect_filled(rect, r, bg.gamma_multiply(mult));
    if selected {
        // Contour accent : l'etat choisi se lit sans dependre de la seule couleur de fond.
        painter.rect_stroke(rect, r, Stroke::new(1.0, alpha(p.green, 110).gamma_multiply(mult)), StrokeKind::Inside);
    }
    painter.text(rect.center(), Align2::CENTER_CENTER, label, font, fg.gamma_multiply(mult));
    resp
}

/// Bouton ordinaire, au style de l'application.
pub fn button(ui: &mut Ui, label: &str) -> Response {
    chip(ui, label, false)
}

/// Case a cocher en forme de bouton ; renvoie la reponse (`changed()` si basculee).
pub fn chip_check(ui: &mut Ui, label: &str, v: &mut bool) -> Response {
    let p = pal();
    let font = f_ui(sz::UI);
    let bx = 13.0;
    let (rect, mut resp) = button_rect(ui, label, &font, bx + 8.0, EVec2::ZERO);
    let enabled = ui.is_enabled();
    if resp.clicked() && enabled {
        *v = !*v;
        resp.mark_changed();
    }
    let hov = resp.hovered() && enabled;
    let act = resp.is_pointer_button_down_on();
    let mult = if enabled { 1.0 } else { 0.45 };
    let bg = if *v { alpha(p.green, if act { 70 } else if hov { 54 } else { 38 }) } else if act { p.control_active } else if hov { p.control_hover } else { p.control };
    let r = CornerRadius::same(8);
    let painter = ui.painter();
    painter.rect_filled(rect, r, bg.gamma_multiply(mult));
    if *v {
        painter.rect_stroke(rect, r, Stroke::new(1.0, alpha(p.green, 110).gamma_multiply(mult)), StrokeKind::Inside);
    }
    let fg = if *v { p.green } else { p.text_strong }.gamma_multiply(mult);
    let b0 = pos2(rect.left() + 11.0, rect.center().y - bx * 0.5);
    let brect = Rect::from_min_size(b0, vec2(bx, bx));
    if *v {
        painter.rect_filled(brect, CornerRadius::same(3), p.green.gamma_multiply(mult));
        let tick = Stroke::new(1.8, p.on_accent);
        let at = |x: f32, y: f32| pos2(b0.x + bx * x, b0.y + bx * y);
        painter.line_segment([at(0.24, 0.53), at(0.43, 0.72)], tick);
        painter.line_segment([at(0.43, 0.72), at(0.78, 0.30)], tick);
    } else {
        painter.rect_stroke(brect, CornerRadius::same(3), Stroke::new(1.3, p.text_faint.gamma_multiply(mult)), StrokeKind::Inside);
    }
    painter.text(pos2(brect.right() + 8.0, rect.center().y), Align2::LEFT_CENTER, label, font, fg);
    resp
}

/// Action principale (fond accent).
pub fn primary_button(ui: &mut Ui, label: &str) -> Response {
    let p = pal();
    let font = f_semi(sz::UI);
    let (rect, resp) = button_rect(ui, label, &font, 6.0, EVec2::ZERO);
    let enabled = ui.is_enabled();
    // Action principale en blanc casse sur sombre (encre sur clair) : le vert reste reserve a ce qui
    // est traite et a la selection.
    let bg = if !enabled {
        p.text.gamma_multiply(0.35)
    } else if resp.is_pointer_button_down_on() {
        p.text_dim
    } else if resp.hovered() {
        p.text_strong
    } else {
        p.text
    };
    ui.painter().rect_filled(rect, CornerRadius::same(8), bg);
    ui.painter().text(rect.center(), Align2::CENTER_CENTER, label, font, p.bg);
    resp
}

/// Bouton « danger » (fond rouge translucide).
pub fn danger_button(ui: &mut Ui, label: &str, full_width: bool) -> Response {
    let p = pal();
    let font = f_semi(sz::UI);
    let min = if full_width { vec2(ui.available_width(), 0.0) } else { EVec2::ZERO };
    let (rect, resp) = button_rect(ui, label, &font, 0.0, min);
    let a = if resp.hovered() { 76 } else { 46 };
    ui.painter().rect_filled(rect, CornerRadius::same(8), alpha(p.red, a));
    ui.painter().text(rect.center(), Align2::CENTER_CENTER, label, font, p.red);
    resp
}

// --- Curseur fin ---------------------------------------------------------------------------

/// Libelle a gauche (largeur label_w), rail accent, valeur a droite. Glisser ou cliquer sur le rail ;
/// Maj enfoncee : reglage fin. width = 0 : toute la largeur disponible. Renvoie la reponse du rail.
pub fn thin_slider(ui: &mut Ui, label: &str, v: &mut f32, vmin: f32, vmax: f32, fmt: impl Fn(f32) -> String, label_w: f32, width: f32) -> Response {
    let p = pal();
    let h = ui.spacing().interact_size.y;
    let w = if width > 0.0 { width } else { ui.available_width() };
    let (rect, _) = ui.allocate_exact_size(vec2(w, h), Sense::hover());
    let enabled = ui.is_enabled();
    let mult = if enabled { 1.0 } else { 0.45 };
    let painter = ui.painter().clone();
    painter.text(pos2(rect.left(), rect.center().y), Align2::LEFT_CENTER, label, f_ui(sz::UI), p.text_strong.gamma_multiply(mult));
    let val = fmt(*v);
    let mf = f_mono(sz::MONO);
    let val_w = text_size(ui, "100.0 %", &mf).x.max(text_size(ui, &val, &mf).x);
    let r = 6.0;
    let (x0, x1) = (rect.left() + label_w + r, rect.right() - val_w - 14.0 - r);
    let cy = rect.center().y;
    let rail = Rect::from_min_max(pos2(x0 - r, rect.top()), pos2(x1 + r, rect.bottom()));
    let id = ui.scope_id().with(("thin_slider", label));
    let resp = ui.interact(rail, id, Sense::click_and_drag());
    if x1 > x0 + 4.0 {
        if enabled && (resp.dragged() || resp.clicked()) {
            let fine = ui.input(|i| i.modifiers.shift);
            let span = x1 - x0;
            let nv = if fine && resp.dragged() {
                *v + resp.drag_delta().x / span * (vmax - vmin) * 0.1
            } else if let Some(pos) = resp.interact_pointer_pos() {
                vmin + ((pos.x - x0) / span).clamp(0.0, 1.0) * (vmax - vmin)
            } else {
                *v
            };
            let nv = nv.clamp(vmin, vmax);
            if nv != *v {
                *v = nv;
            }
        }
        let t = if vmax > vmin { ((*v - vmin) / (vmax - vmin)).clamp(0.0, 1.0) } else { 0.0 };
        let th = 4.0;
        painter.rect_filled(Rect::from_min_max(pos2(x0, cy - th * 0.5), pos2(x1, cy + th * 0.5)), CornerRadius::same(2), p.control_active.gamma_multiply(mult));
        let gx = x0 + (x1 - x0) * t;
        painter.rect_filled(Rect::from_min_max(pos2(x0, cy - th * 0.5), pos2(gx, cy + th * 0.5)), CornerRadius::same(2), p.text_dim.gamma_multiply(mult));
        let hov = resp.hovered() || resp.dragged();
        let kr = r + if hov && enabled { 1.5 } else { 0.0 };
        if hov && enabled {
            painter.circle_filled(pos2(gx, cy), kr + 5.0, alpha(p.text, 24));
        }
        painter.circle_filled(pos2(gx, cy), kr, p.text.gamma_multiply(mult));
        painter.circle_filled(pos2(gx, cy), kr * 0.42, if p.light { alpha(Color32::WHITE, 200) } else { alpha(p.on_accent, 200) });
    }
    painter.text(pos2(rect.right(), cy), Align2::RIGHT_CENTER, fmt(*v), mf, p.text.gamma_multiply(mult));
    resp
}

// --- Lignes cle / valeur ---------------------------------------------------------------------

/// Ligne « cle ......... valeur » sur toute la largeur ; valeur alignee a droite (texte trop long :
/// commence a key_w). mono : valeur en police a chasse fixe.
pub fn kv_row(ui: &mut Ui, key: &str, value: &str, color: Color32, mono: bool, key_w: f32) -> Response {
    let p = pal();
    let kf = f_ui(sz::UI - 0.5);
    let vf = if mono { f_mono(sz::MONO) } else { f_ui(sz::UI - 0.5) };
    let h = text_size(ui, "Ag", &kf).y.max(text_size(ui, "0", &vf).y) + 4.0;
    let (rect, resp) = ui.allocate_exact_size(vec2(ui.available_width(), h), Sense::hover());
    let painter = ui.painter();
    painter.text(pos2(rect.left(), rect.center().y), Align2::LEFT_CENTER, key, kf, p.text_dim);
    let vw = text_size(ui, value, &vf).x;
    if vw <= rect.width() - key_w {
        painter.text(pos2(rect.right(), rect.center().y), Align2::RIGHT_CENTER, value, vf, color);
    } else {
        let clip = Rect::from_min_max(pos2(rect.left() + key_w, rect.top()), rect.max);
        painter.with_clip_rect(clip).text(pos2(rect.left() + key_w, rect.center().y), Align2::LEFT_CENTER, value, vf, color);
    }
    resp
}

/// Filet horizontal.
pub fn rule(ui: &mut Ui, x0: f32, w: f32) {
    let y = ui.cursor().top() + 2.0;
    ui.painter().line_segment([pos2(x0, y), pos2(x0 + w, y)], Stroke::new(1.0, pal().border));
    ui.add_space(8.0);
}

// --- Radar -------------------------------------------------------------------------------------

/// Calques affichables, commutables depuis la legende des cartes.
#[derive(Clone, Copy, Debug)]
pub struct RadarLayers {
    /// Curseur et trainee bruts (cyan).
    pub raw: bool,
    /// Curseur et trainee traites (vert).
    pub out: bool,
    /// Deadzone et limite de saturation (ambre, espace d'entree).
    pub zones: bool,
    /// Grille deformee : image des cercles et rayons d'entree par le moteur.
    pub grid: bool,
}

impl Default for RadarLayers {
    fn default() -> Self {
        Self { raw: true, out: true, zones: true, grid: false }
    }
}

#[derive(Default)]
pub struct RadarInput<'a> {
    /// Position brute normalisee.
    pub raw: Vec2,
    /// Position traitee (si show_out).
    pub out: Vec2,
    pub show_out: bool,
    pub trail: Option<&'a VecDeque<Vec2>>,
    pub out_trail: Option<&'a VecDeque<Vec2>>,
    pub connected: bool,
    /// Si present : zones et grille disponibles.
    pub params: Option<&'a StickParams>,
    pub layers: RadarLayers,
    /// Agrandissement du centre (x1 a x20).
    pub zoom: f32,
    /// Points releves (croix ambre).
    pub marks: Option<&'a [Vec2]>,
    /// Centre mesure (croix rouge).
    pub mean: Option<Vec2>,
    /// Deadzone suggeree, cercle vert pointille autour de suggest_center.
    pub suggest_radius: f32,
    pub suggest_center: Vec2,
    /// Circularite : rayon maximal par secteur (0 = non couvert).
    pub radii: Option<&'a [f32]>,
}

/// Radar 2D : grille polaire 0/25/50/75/100 %, plage XInput carree en pointilles, curseur brut
/// (cercle fin cyan) et sortie traitee (point plein vert). Avec params : deadzone interieure ombree
/// (disque, ou croix pour Square Gate) et limite de saturation (cercle, ou carre) en ambre.
pub fn radar(ui: &mut Ui, size: f32, inp: &RadarInput) -> Response {
    let p = pal();
    let (rect, resp) = ui.allocate_exact_size(vec2(size, size), Sense::hover());
    let painter = ui.painter().with_clip_rect(rect.intersect(ui.clip_rect()));
    let c = rect.center();
    let zoom = if inp.zoom > 0.0 { inp.zoom.clamp(1.0, 50.0) } else { 1.0 };
    let rv = size * 0.5 * 0.86; // rayon visible des anneaux
    let big_r = rv * zoom; // echelle : 1.0 normalise -> big_r pixels
    let to_screen = |v: Vec2| pos2(c.x + v.x * big_r, c.y - v.y * big_r);
    painter.rect_filled(rect, CornerRadius::same(8), p.deep);

    // Plage XInput (carre +-1) en pointilles : les diagonales brutes peuvent depasser le cercle.
    {
        let a = c - vec2(big_r, big_r);
        let b = c + vec2(big_r, big_r);
        let corners = [a, pos2(b.x, a.y), b, pos2(a.x, b.y), a];
        for k in 0..4 {
            let (u, w) = (corners[k], corners[k + 1]);
            let len = (w - u).length();
            let dashes = (len / 8.0) as i32;
            let mut d = 0;
            while d < dashes {
                let t0 = d as f32 / dashes as f32;
                let t1 = (d + 1) as f32 / dashes as f32;
                painter.line_segment([u.lerp(w, t0), u.lerp(w, t1)], Stroke::new(1.0, alpha(p.grid, 140)));
                d += 2;
            }
        }
    }
    // Grille polaire.
    for k in 0..8 {
        let a = k as f32 * std::f32::consts::FRAC_PI_4;
        painter.line_segment([c, c + vec2(a.cos() * rv, a.sin() * rv)], Stroke::new(1.0, alpha(p.grid, 120)));
    }
    let lf = f_mono(sz::MONO * 0.74);
    for i in 1..=4 {
        let outer = i == 4 && zoom == 1.0;
        painter.circle_stroke(c, rv * i as f32 / 4.0, Stroke::new(if outer { 1.5 } else { 1.0 }, if outer { p.radar_ring } else { p.grid }));
        let v = i as f64 * 25.0 / zoom as f64;
        let lbl = if (v - v.round()).abs() < 1e-6 { format!("{}", v.round() as i64) } else { format!("{:.3}", v).trim_end_matches('0').to_string() };
        let lbl = if lbl.len() > 4 { format!("{:.3}", v)[..4].trim_end_matches('.').to_string() } else { lbl };
        // A l'interieur de chaque anneau, juste sous l'axe : jamais coupe par le bord du radar.
        painter.text(pos2(c.x + rv * i as f32 / 4.0 - 3.0, c.y + 2.0), Align2::RIGHT_TOP, lbl, lf.clone(), p.text_faint);
    }
    // Graduations exterieures tous les 10 degres (plus longues tous les 45).
    if zoom == 1.0 {
        for k in 0..72 {
            let major = k % 9 == 0;
            if k % 2 == 1 && !major {
                continue;
            }
            let a = k as f32 * std::f32::consts::PI / 36.0;
            let d = vec2(a.cos(), a.sin());
            painter.line_segment([c + d * (rv * 1.04), c + d * (rv * if major { 1.09 } else { 1.065 })], Stroke::new(1.0, alpha(p.grid, if major { 255 } else { 170 })));
        }
    }
    if zoom > 1.0 {
        painter.text(rect.left_top() + vec2(8.0, 6.0), Align2::LEFT_TOP, format!("zoom x{}", zoom.round()), f_mono(sz::CAPS), p.text_faint);
    }

    // --- Calques de diagnostic ---
    if let Some(radii) = inp.radii.filter(|r| r.len() > 2) {
        let tau = std::f32::consts::TAU;
        let n = radii.len() as f32;
        for (k, &r) in radii.iter().enumerate() {
            if r <= 0.0 {
                continue;
            }
            let (a0, a1) = (tau * k as f32 / n, tau * (k + 1) as f32 / n);
            // Secteur couvert : arc au rayon atteint ; vert si proche de 100 %, ambre sinon, rouge si clippe.
            let col = if r >= 1.2 { p.red } else if (r - 1.0).abs() <= 0.05 { p.green } else { p.amber };
            let (q0, q1) = (to_screen(Vec2::new(r * a0.cos(), r * a0.sin())), to_screen(Vec2::new(r * a1.cos(), r * a1.sin())));
            painter.add(Shape::convex_polygon(vec![c, q0, q1], alpha(col, 40), Stroke::NONE));
            painter.line_segment([q0, q1], Stroke::new(2.0, alpha(col, 220)));
        }
    }
    if inp.suggest_radius > 0.0 {
        let sc = to_screen(inp.suggest_center);
        let rr = inp.suggest_radius * big_r;
        let seg = 64;
        let mut k = 0;
        while k < seg {
            let (a0, a1) = (std::f32::consts::TAU * k as f32 / seg as f32, std::f32::consts::TAU * (k + 1) as f32 / seg as f32);
            painter.line_segment([sc + vec2(a0.cos(), a0.sin()) * rr, sc + vec2(a1.cos(), a1.sin()) * rr], Stroke::new(1.5, alpha(p.green, 220)));
            k += 2;
        }
    }
    if let Some(marks) = inp.marks {
        for m in marks {
            let s = to_screen(*m);
            painter.line_segment([s - vec2(4.0, 4.0), s + vec2(4.0, 4.0)], Stroke::new(1.5, p.amber));
            painter.line_segment([s - vec2(4.0, -4.0), s + vec2(4.0, -4.0)], Stroke::new(1.5, p.amber));
        }
    }
    if let Some(m) = inp.mean {
        let s = to_screen(m);
        painter.line_segment([s - vec2(7.0, 0.0), s + vec2(7.0, 0.0)], Stroke::new(2.0, p.red));
        painter.line_segment([s - vec2(0.0, 7.0), s + vec2(0.0, 7.0)], Stroke::new(2.0, p.red));
    }

    // Grille deformee : cercles (20 a 100 %) et rayons (tous les 15 degres) de l'espace d'entree
    // passes dans le moteur, dessines la ou ils arrivent en sortie.
    if let (Some(prm), true) = (inp.params, inp.layers.grid) {
        let gc = Stroke::new(1.0, alpha(p.green, 70));
        let tau = std::f32::consts::TAU;
        for ring in 1..=5 {
            let r = ring as f32 * 0.2;
            let pts: Vec<Pos2> = (0..=96)
                .map(|k| {
                    let a = tau * k as f32 / 96.0;
                    to_screen(process_stick(Vec2::new(prm.center.x + r * a.cos(), prm.center.y + r * a.sin()), prm))
                })
                .collect();
            painter.add(Shape::line(pts, Stroke::new(if ring == 5 { 1.4 } else { 1.0 }, gc.color)));
        }
        for sct in 0..24 {
            let a = tau * sct as f32 / 24.0;
            let pts: Vec<Pos2> = (0..=32)
                .map(|k| {
                    let r = k as f32 / 32.0;
                    to_screen(process_stick(Vec2::new(prm.center.x + r * a.cos(), prm.center.y + r * a.sin()), prm))
                })
                .collect();
            painter.add(Shape::line(pts, gc));
        }
    }

    if let (Some(prm), true) = (inp.params, inp.layers.zones) {
        let zone = alpha(p.amber, 34);
        let edge = Stroke::new(1.0, alpha(p.amber, 110));
        let cc = c + vec2(prm.center.x * big_r, -prm.center.y * big_r); // deadzones centrees sur le centre corrige
        if prm.gate == Gate::Square {
            let w = prm.inner * big_r;
            if w > 0.5 {
                painter.rect_filled(Rect::from_min_max(pos2(cc.x - w, c.y - big_r), pos2(cc.x + w, c.y + big_r)), CornerRadius::ZERO, zone);
                painter.rect_filled(Rect::from_min_max(pos2(c.x - big_r, cc.y - w), pos2(c.x + big_r, cc.y + w)), CornerRadius::ZERO, zone);
            }
            let l = (1.0 - prm.outer) * big_r;
            painter.rect_stroke(Rect::from_center_size(cc, vec2(2.0 * l, 2.0 * l)), CornerRadius::ZERO, edge, StrokeKind::Middle);
        } else {
            if prm.inner > 0.0 {
                painter.circle_filled(cc, prm.inner * big_r, zone);
                painter.circle_stroke(cc, prm.inner * big_r, Stroke::new(1.0, alpha(p.amber, 90)));
            }
            painter.circle_stroke(cc, (1.0 - prm.outer) * big_r, edge);
        }
    }

    if inp.connected {
        // Trainees recentes (fondu) : brute en cyan, traitee en vert.
        let trail = |t: Option<&VecDeque<Vec2>>, col: Color32| {
            let Some(t) = t else { return };
            let n = t.len().max(1) as f32;
            for (i, v) in t.iter().enumerate() {
                let age = i as f32 / n;
                painter.circle_filled(to_screen(*v), 1.7, alpha(col, (20.0 + 90.0 * age) as u8));
            }
        };
        let show_out = inp.show_out && inp.layers.out;
        if inp.layers.raw {
            trail(inp.trail, p.cyan);
        }
        if show_out {
            trail(inp.out_trail, p.green);
        }
        let pr = to_screen(inp.raw);
        if show_out {
            let po = to_screen(inp.out);
            if inp.layers.raw && (po - pr).length_sq() > 2.0 {
                painter.line_segment([pr, po], Stroke::new(1.0, alpha(p.text_dim, 150)));
            }
            painter.circle_filled(po, 5.5, p.green);
        }
        if inp.layers.raw {
            let clipping = inp.raw.x.abs() >= 0.999 || inp.raw.y.abs() >= 0.999;
            let col = if clipping { p.red } else { p.cyan };
            painter.circle_stroke(pr, 7.5, Stroke::new(1.8, col));
            painter.circle_filled(pr, 1.8, col);
        }
    } else {
        // Repere de centre en attente d'une manette.
        let g = alpha(p.green, 200);
        painter.circle_stroke(c, 6.0, Stroke::new(1.2, g));
        painter.line_segment([c - vec2(4.0, 0.0), c + vec2(4.0, 0.0)], Stroke::new(1.0, g));
        painter.line_segment([c - vec2(0.0, 4.0), c + vec2(0.0, 4.0)], Stroke::new(1.0, g));
    }
    resp
}
