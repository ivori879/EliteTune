//! Page « Tableau de bord ».
//!
//! Direction (unslop) : un banc de mesure. Le chrome reste graphite et calme ; les deux radars sont le
//! seul moment riche de l'ecran. Le vert citron marque ce qui est traite (et la page active), le cyan
//! ce qui est brut, l'ambre seulement ce qui demande attention. Signature : les graduations
//! d'instrument, autour des radars et sous les barres de gachette.

use egui::{pos2, vec2, Align2, Color32, CornerRadius, Sense, Stroke, Ui, UiBuilder};
use egui_plot::{Line, Plot, PlotBounds, PlotPoints};
use et_core::device::Transport;
use et_core::engine::{denormalize_axis, process_stick, process_trigger};
use et_core::{angle_deg, btn, magnitude, normalize_stick};

use super::app::{App, HIST_S};
use super::theme::{alpha, f_mono, f_semi, f_ui, pal, sz};
use super::widgets::*;
use crate::runtime::output::{OutputState, OutputStatus};
use crate::runtime::poller::PollerStatus;

/// Ecart entre cartes (grille de 4 px).
const GAP: f32 = 16.0;

impl App {
    pub fn draw_overview(&mut self, ui: &mut Ui, st: &PollerStatus) {
        self.draw_device_banner(ui, st);
        ui.add_space(GAP - ui.spacing().item_spacing.y);
        let avail = vec2(ui.available_width(), self.avail_h(ui));
        // Premier ecran compose en entier : radars un peu plus de la moitie, rangee du bas le reste.
        let top_h = ((avail.y - GAP) * 0.52).max(292.0);
        let half_w = (avail.x - GAP) * 0.5;
        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = GAP;
            self.draw_stick_card(ui, "Stick gauche", true, st, vec2(half_w, top_h));
            self.draw_stick_card(ui, "Stick droit", false, st, vec2(ui.available_width(), top_h));
        });
        ui.add_space(GAP - ui.spacing().item_spacing.y);
        let bot_h = self.avail_h(ui).max(272.0);
        let w_all = avail.x - 3.0 * GAP;
        let os = self.output.status();
        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = GAP;
            self.draw_time_series(ui, vec2(w_all * 0.30, bot_h), st.connected);
            self.draw_inputs_card(ui, vec2(w_all * 0.24, bot_h), st.connected);
            self.draw_rate_card(ui, vec2(w_all * 0.20, bot_h), st);
            self.draw_output_card(ui, vec2(ui.available_width(), bot_h), st, &os);
        });
    }

    fn draw_device_banner(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let tr = if st.connected { self.current_transport(st) } else { Transport::Unknown };
        let (md, _) = self.current_desc(st);
        let elite = st.connected && md.is_some_and(|d| d.is_elite2);
        let (meta, title, sub) = if !st.connected {
            ("XInput".to_string(), "En attente d'une manette".to_string(), "Branchez votre manette pour afficher les entrées en direct".to_string())
        } else {
            let title = if elite {
                "Elite Series 2".to_string()
            } else if let Some(d) = md {
                format!("{} (générique)", d.name)
            } else if st.device.vid_pid_known {
                format!("Manette {:04X}:{:04X} (générique)", st.device.vid, st.device.pid)
            } else {
                "Manette XInput (VID/PID inconnus)".to_string()
            };
            let sub = format!("{}{} · identification : {}", tr.name(), if elite { "" } else { " · le masquage HidHide ne s'applique qu'à l'Elite" }, st.device.id_method);
            (format!("XInput · slot {}", st.device.slot), title, sub)
        };
        card(ui, "", "", vec2(0.0, 80.0), |ui| {
            let r = ui.max_rect();
            // Titre et meta sur une ligne, detail dessous : pas de surtitre, pas de decor.
            ui.horizontal(|ui| {
                ui.label(egui::RichText::new(&title).font(f_semi(sz::CARD_TITLE * 1.2)).color(p.text));
                ui.add_space(4.0);
                ui.label(egui::RichText::new(&meta).font(f_mono(sz::CAPS)).color(p.text_faint));
            });
            ui.label(egui::RichText::new(&sub).color(p.text_dim));
            let (state, dot) = if !st.connected {
                ("Non connectée", p.amber)
            } else if elite {
                ("Connectée", p.green)
            } else {
                ("Connectée · générique", p.amber)
            };
            let bf = f_ui(sz::UI - 1.0);
            let bs = status_style(Some(dot));
            let bsz = badge_size(ui, state, &bf, true);
            let br = egui::Rect::from_min_size(pos2(r.right() - bsz.x, r.center().y - bsz.y * 0.5), bsz);
            paint_badge(ui, br, state, bs, &bf);
            if st.connected {
                ui.interact(r, ui.scope_id().with("banner_tip"), Sense::hover())
                    .on_hover_text(format!("Slot XInput {} · identification : {}", st.device.slot, st.device.id_method));
            }
        });
    }

    fn draw_stick_card(&mut self, ui: &mut Ui, title: &str, left: bool, st: &PollerStatus, size: egui::Vec2) {
        let p = pal();
        let live = st.connected && self.have_sample;
        card(ui, title, "", size, |ui| {
            // Calques du radar sur la ligne du titre, a droite.
            let tr = card_title_rect(ui).translate(vec2(0.0, -4.0));
            let mut legend_ui = ui.new_child(UiBuilder::new().max_rect(tr.expand2(vec2(0.0, 4.0))).layout(egui::Layout::left_to_right(egui::Align::Center)));
            self.draw_layer_legend(&mut legend_ui, self.engine.enabled, true);

            let inner = ui.available_size();
            let radar_size = inner.y.min(inner.x * 0.48).max(120.0);
            let (rx, ry) = if left { (self.latest.lx, self.latest.ly) } else { (self.latest.rx, self.latest.ry) };
            let raw = normalize_stick(rx, ry);
            // Meme fonction que le thread temps reel : l'affichage montre exactement ce qui est envoye.
            let prm = *self.params_for(left);
            let out = if self.engine.enabled { self.live_out(left, raw, &prm) } else { raw };
            ui.horizontal_top(|ui| {
                let ri = RadarInput {
                    raw,
                    out,
                    show_out: self.engine.enabled,
                    trail: Some(if left { &self.trail_l } else { &self.trail_r }),
                    out_trail: Some(if left { &self.out_trail_l } else { &self.out_trail_r }),
                    connected: live,
                    params: if self.engine.enabled && !prm.pure_raw { Some(&prm) } else { None },
                    layers: self.layers,
                    zoom: 1.0,
                    ..Default::default()
                };
                radar(ui, radar_size, &ri);
                ui.add_space(12.0);
                ui.vertical(|ui| {
                    ui.spacing_mut().item_spacing.y = 4.0;
                    let x0 = ui.cursor().left();
                    let col_w = ui.available_width().max(90.0);
                    ui.add_space(4.0);
                    let raw_col = if live { p.text } else { p.text_dim };
                    let raw_acc = if live { p.cyan } else { p.text_dim };
                    let row = |ui: &mut Ui, k: &str, v: &str, col: Color32| {
                        let kf = f_ui(sz::UI);
                        let h = text_size(ui, "Ag", &kf).y + 2.0;
                        let (r, _) = ui.allocate_exact_size(vec2(col_w, h), Sense::hover());
                        ui.painter().text(pos2(r.left(), r.center().y), Align2::LEFT_CENTER, k, kf, p.text_dim);
                        ui.painter().text(pos2(r.right(), r.center().y), Align2::RIGHT_CENTER, v, f_mono(sz::MONO), col);
                    };
                    section_label(ui, "Brut · int16");
                    row(ui, "X / Y", &format!("{:+}  /  {:+}", if live { rx } else { 0 }, if live { ry } else { 0 }), raw_acc);
                    rule(ui, x0, col_w);
                    section_label(ui, "Normalisé");
                    row(ui, "X / Y", &format!("{:+.4}  /  {:+.4}", if live { raw.x } else { 0.0 }, if live { raw.y } else { 0.0 }), raw_col);
                    let mag = if live { magnitude(raw) } else { 0.0 };
                    let sat = live && (rx.unsigned_abs() >= 32767 || ry.unsigned_abs() >= 32767);
                    row(ui, "Amplitude", &format!("{:.2} %", mag * 100.0), if sat { p.red } else { raw_col });
                    row(ui, "Angle", &format!("{:.1}°", if live { angle_deg(raw) } else { 0.0 }), raw_col);
                    if self.engine.enabled {
                        rule(ui, x0, col_w);
                        section_label(ui, "Sortie traitée");
                        let oc = if live { p.green } else { p.text_dim };
                        row(ui, "X / Y", &format!("{:+}  /  {:+}", if live { denormalize_axis(out.x) } else { 0 }, if live { denormalize_axis(out.y) } else { 0 }), oc);
                        row(ui, "Amplitude", &format!("{:.2} %", if live { magnitude(out) * 100.0 } else { 0.0 }), oc);
                        row(ui, "Gate", prm.gate.name(), p.text_dim);
                    }
                    if sat {
                        ui.add_space(4.0);
                        colored(ui, "Saturation d'axe", p.red);
                    }
                });
            });
        });
    }

    /// Legende cliquable des calques du radar. `align_right` : alignee a droite de la ligne.
    pub fn draw_layer_legend(&mut self, ui: &mut Ui, engine_on: bool, align_right: bool) {
        let p = pal();
        struct Item {
            label: &'static str,
            col: Color32,
            shape: u8,
            enabled: bool,
            tip: &'static str,
        }
        let items = [
            Item { label: "Brut", col: p.cyan, shape: 0, enabled: true, tip: "Position lue sur la manette, et sa traînée." },
            Item { label: if engine_on { "Traité" } else { "Traité (désactivé)" }, col: p.green, shape: 1, enabled: engine_on, tip: "Position envoyée à la manette virtuelle, calculée par le même moteur que la boucle 1 kHz." },
            Item { label: "Zones", col: p.amber, shape: 2, enabled: engine_on, tip: "Deadzone intérieure et limite de saturation, dessinées dans l'espace d'entrée." },
            Item { label: "Grille", col: p.green, shape: 3, enabled: engine_on, tip: "Où arrivent, après traitement, des cercles d'entrée (20 à 100 %) et des rayons tous les 15°." },
        ];
        let font = f_ui(sz::UI - 1.0);
        let h = 24.0;
        let gap = 4.0;
        let widths: Vec<f32> = items.iter().map(|it| 20.0 + 14.0 + text_size(ui, it.label, &font).x).collect();
        let total: f32 = widths.iter().sum::<f32>() + gap * (items.len() - 1) as f32;
        ui.horizontal(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            if align_right {
                ui.add_space((ui.available_width() - total).max(0.0));
            }
            for (i, it) in items.iter().enumerate() {
                let flag = match i {
                    0 => &mut self.layers.raw,
                    1 => &mut self.layers.out,
                    2 => &mut self.layers.zones,
                    _ => &mut self.layers.grid,
                };
                let (r, resp) = ui.allocate_exact_size(vec2(widths[i], h), Sense::click());
                if resp.clicked() && it.enabled {
                    *flag = !*flag;
                }
                let hov = resp.hovered();
                let on = it.enabled && *flag;
                ui.painter().rect_filled(r, CornerRadius::same(6), if hov && it.enabled { p.control_hover } else { p.control });
                let m = pos2(r.left() + 14.0, r.center().y);
                let c = alpha(it.col, if on { 255 } else { 70 });
                let rr = 4.0;
                match it.shape {
                    0 => {
                        ui.painter().circle_stroke(m, rr, Stroke::new(1.5, c));
                    }
                    1 => {
                        ui.painter().circle_filled(m, rr, c);
                    }
                    2 => {
                        ui.painter().rect_stroke(egui::Rect::from_center_size(m, vec2(2.0 * rr, 2.0 * rr)), CornerRadius::same(1), Stroke::new(1.5, c), egui::StrokeKind::Middle);
                    }
                    _ => {
                        ui.painter().circle_stroke(m, rr, Stroke::new(1.0, c));
                        ui.painter().line_segment([m - vec2(rr, 0.0), m + vec2(rr, 0.0)], Stroke::new(1.0, c));
                        ui.painter().line_segment([m - vec2(0.0, rr), m + vec2(0.0, rr)], Stroke::new(1.0, c));
                    }
                }
                ui.painter().text(pos2(r.left() + 24.0, r.center().y), Align2::LEFT_CENTER, it.label, font.clone(), if on { p.text_strong } else { p.text_faint });
                resp.on_hover_text(format!("{}{}", it.tip, if it.enabled { "\nClic : afficher / masquer." } else { "\nActivez le traitement." }));
            }
        });
    }

    fn draw_time_series(&mut self, ui: &mut Ui, size: egui::Vec2, connected: bool) {
        let p = pal();
        let eng = self.engine.enabled;
        card(ui, if eng { "Signaux" } else { "Signaux bruts" }, "3 s", size, |ui| {
            // Brut en cyan, traite en vert citron ; Y dans une teinte plus claire de la meme couleur.
            let y_tint = |c: Color32| alpha(c, 120);
            let series = [("X brut", 0usize, p.cyan, 1.2), ("Y brut", 1, y_tint(p.cyan), 1.2), ("X traité", 4, p.green, 1.8), ("Y traité", 5, y_tint(p.green), 1.8)];
            let shown = if eng { 4 } else { 2 };
            ui.horizontal(|ui| {
                if chip(ui, "Gauche", self.ts_left).clicked() {
                    self.ts_left = true;
                }
                if chip(ui, "Droit", !self.ts_left).clicked() {
                    self.ts_left = false;
                }
            });
            // Legende sur sa propre ligne, hors du trace : ne cache jamais les courbes.
            ui.horizontal_wrapped(|ui| {
                ui.spacing_mut().item_spacing = vec2(8.0, 2.0);
                let font = f_ui(sz::CAPS);
                for s in &series[..shown] {
                    let (r, _) = ui.allocate_exact_size(vec2(18.0 + text_size(ui, s.0, &font).x + 2.0, 20.0), Sense::hover());
                    ui.painter().line_segment([pos2(r.left(), r.center().y), pos2(r.left() + 12.0, r.center().y)], Stroke::new(2.0, s.2));
                    ui.painter().text(pos2(r.left() + 16.0, r.center().y), Align2::LEFT_CENTER, s.0, font.clone(), p.text_dim);
                }
            });
            let now = self.now_s();
            let mut latest = [0.0f32; 8];
            if self.have_sample {
                let (l, r) = (normalize_stick(self.latest.lx, self.latest.ly), normalize_stick(self.latest.rx, self.latest.ry));
                let (ol, or) = if eng { (process_stick(l, &self.engine.left), process_stick(r, &self.engine.right)) } else { (l, r) };
                latest = [l.x, l.y, r.x, r.y, ol.x, ol.y, or.x, or.y];
            }
            let base = if self.ts_left { 0 } else { 2 };
            let field = |h: &super::app::HistPoint, f: usize| [h.lx, h.ly, h.rx, h.ry, h.olx, h.oly, h.orx, h.ory][f];
            Plot::new(ui.scope_id().with("ts_plot"))
                .allow_drag(false)
                .allow_zoom(false)
                .allow_scroll(false)
                .allow_boxed_zoom(false)
                .allow_double_click_reset(false)
                .show_x(false)
                .show_y(false)
                .show(ui, |pu| {
                    pu.set_plot_bounds(PlotBounds::from_min_max([-HIST_S, -1.05], [0.0, 1.05]));
                    if !connected {
                        return;
                    }
                    for (name, f, col, w) in series[..shown].iter() {
                        let f = base + f;
                        // Le dernier point est prolonge jusqu'a « maintenant » (etat inchange = pas de paquet).
                        let mut pts: Vec<[f64; 2]> = self.history.iter().map(|h| [h.t - now, field(h, f) as f64]).collect();
                        if self.have_sample {
                            pts.push([0.0, latest[f] as f64]);
                        }
                        pu.line(Line::new(*name, PlotPoints::new(pts)).color(*col).width(*w));
                    }
                });
        });
    }

    fn draw_inputs_card(&mut self, ui: &mut Ui, size: egui::Vec2, connected: bool) {
        let p = pal();
        card(ui, "Gâchettes & boutons", "", size, |ui| {
            let bar = |ui: &mut Ui, label: &str, v: u8, app: &App| {
                let txt = if app.engine.enabled && connected {
                    let o = process_trigger(v, if label.starts_with('L') { &app.engine.lt } else { &app.engine.rt });
                    format!("{v:3} → {o:3}")
                } else {
                    format!("{v:3}")
                };
                let kf = f_ui(sz::UI);
                let h = text_size(ui, "Ag", &kf).y + 2.0;
                let (r, _) = ui.allocate_exact_size(vec2(ui.available_width(), h), Sense::hover());
                ui.painter().text(pos2(r.left(), r.center().y), Align2::LEFT_CENTER, label, kf, p.text_dim);
                ui.painter().text(pos2(r.right(), r.center().y), Align2::RIGHT_CENTER, txt, f_mono(sz::MONO), p.text);
                // Barre fine, puis graduations d'instrument tous les 10 %.
                let (br, _) = ui.allocate_exact_size(vec2(ui.available_width(), 8.0), Sense::hover());
                let bar_r = egui::Rect::from_min_size(br.min, vec2(br.width(), 3.0));
                ui.painter().rect_filled(bar_r, CornerRadius::same(2), p.control);
                if v > 0 {
                    let fr = egui::Rect::from_min_size(bar_r.min, vec2(bar_r.width() * v as f32 / 255.0, 3.0));
                    ui.painter().rect_filled(fr, CornerRadius::same(2), if v == 255 { p.red } else { p.cyan });
                }
                graduations(ui.painter(), br.left(), br.right(), br.top() + 4.0);
            };
            let (lt, rt) = if connected { (self.latest.lt, self.latest.rt) } else { (0, 0) };
            bar(ui, "LT", lt, self);
            bar(ui, "RT", rt, self);
            ui.add_space(4.0);
            // Boutons de face : pastilles rondes aux couleurs de la manette.
            ui.horizontal(|ui| {
                let d = 24.0;
                for (mask, name, col) in [(btn::A, "A", p.btn_a), (btn::B, "B", p.btn_b), (btn::X, "X", p.btn_x), (btn::Y, "Y", p.btn_y)] {
                    let (r, _) = ui.allocate_exact_size(vec2(d, d), Sense::hover());
                    let on = connected && self.latest.buttons & mask != 0;
                    ui.painter().circle_filled(r.center(), d * 0.5, if on { col } else { p.control });
                    ui.painter().text(r.center(), Align2::CENTER_CENTER, name, f_semi(sz::UI - 1.0), if on { p.on_accent } else { col });
                }
            });
            ui.horizontal_wrapped(|ui| {
                ui.spacing_mut().item_spacing = vec2(4.0, 4.0);
                for (mask, name) in [
                    (btn::LB, "LB"), (btn::RB, "RB"), (btn::LS, "LS"), (btn::RS, "RS"), (btn::VIEW, "View"),
                    (btn::MENU, "Menu"), (btn::DPAD_UP, "↑"), (btn::DPAD_DOWN, "↓"), (btn::DPAD_LEFT, "←"), (btn::DPAD_RIGHT, "→"),
                ] {
                    let on = connected && self.latest.buttons & mask != 0;
                    // Touches : petites touches de clavier, accent seulement quand elles sont pressees.
                    let bs = if on { BadgeStyle { fg: p.on_accent, bg: p.green, border: p.green, dot: false, dot_color: Color32::TRANSPARENT } } else { neutral_style() };
                    badge_font(ui, name, bs, f_mono(sz::CAPS));
                }
            });
            ui.add_space(4.0);
            faint(ui, "Palettes arrière : non lues par XInput").on_hover_text(
                "XInput n'expose pas les palettes arrière : assignez-les à des boutons standard dans l'app Xbox Accessoires.",
            );
        });
    }

    fn draw_rate_card(&mut self, ui: &mut Ui, size: egui::Vec2, st: &PollerStatus) {
        let p = pal();
        let r = st.rate;
        let bt = st.connected && self.current_transport(st) == Transport::Bluetooth;
        card(ui, "Taux de rapport", "", size, |ui| {
            let big = if st.connected && r.reliable {
                if r.at_poll_limit { "> 900 Hz".to_string() } else { format!("{:.0} Hz", r.estimated_hz) }
            } else {
                "- Hz".into()
            };
            let tip = "Nombre de rapports par seconde : 1000 / intervalle moyen entre deux changements d'état.\n\
                       La lecture se fait toutes les 1 ms : au-delà de ~900 Hz, la valeur exacte n'est pas mesurable.\n\
                       Délai manette → PC uniquement, résolution ~1 ms : ce n'est pas la latence de bout en bout.";
            ui.label(egui::RichText::new(big).font(f_mono(sz::MONO_BIG)).color(p.text)).on_hover_text(tip);
            let msg = if !st.connected {
                "Aucune manette"
            } else if !r.reliable {
                "Bougez un stick pour mesurer"
            } else if r.at_poll_limit {
                "Limite de la mesure atteinte"
            } else {
                "Mesure fiable"
            };
            wrapped(ui, msg, if st.connected && !r.reliable { p.amber } else { p.text_faint }).on_hover_text(tip);
            ui.add_space(4.0);
            let kw = 78.0;
            kv_row(ui, "États / s", &format!("{}", r.updates_last_second), p.text, true, kw);
            kv_row(ui, "Moyenne", &format!("{:.2} ms", r.mean_interval_ms), p.text, true, kw);
            kv_row(ui, "Médiane", &format!("{:.2} ms", r.median_interval_ms), p.text, true, kw);
            kv_row(ui, "Min / p95", &format!("{:.2} / {:.2} ms", r.min_interval_ms, r.p95_interval_ms), p.text, true, kw);
            kv_row(ui, "Gigue (σ)", &format!("{:.2} ms", r.jitter_ms), p.text, true, kw);
            kv_row(ui, "Échantillons", &format!("{}", r.interval_samples), p.text, true, kw);
            if bt {
                wrapped(ui, "Bluetooth : rapports moins réguliers qu'en USB", p.amber).on_hover_text(
                    "Rapports généralement moins fréquents et plus irréguliers qu'en USB, plus sensibles aux interférences \
                     (Wi-Fi 2,4 GHz, autres appareils). En compétition, le câble reste préférable. La latence radio n'est pas mesurable ici.",
                );
            }
        });
    }

    fn draw_output_card(&mut self, ui: &mut Ui, size: egui::Vec2, st: &PollerStatus, os: &OutputStatus) {
        let p = pal();
        let active = os.state == OutputState::Active;
        let busy = matches!(os.state, OutputState::Starting | OutputState::Stopping);
        card(ui, "Sortie virtuelle", "", size, |ui| {
            // Bouton principal.
            ui.add_enabled_ui(!busy, |ui| {
                if active {
                    if danger_button(ui, "Désactiver (manette native)", false).clicked() {
                        self.emergency_bypass();
                    }
                } else if primary_button(ui, if busy { os.state.name() } else { "Activer la sortie" }).clicked() {
                    self.output.request_enable(self.cloak_option);
                }
            });
            ui.add_enabled_ui(!(active || busy), |ui| {
                chip_check(ui, "Masquer l'Elite aux jeux (HidHide)", &mut self.cloak_option);
            });
            let x0 = ui.cursor().left();
            rule(ui, x0, ui.available_width());
            // Pilotes manquants.
            if !os.vigem_installed {
                wrapped(ui, "ViGEmBus non installé", p.amber);
            }
            if self.cloak_option && !os.hidhide_installed {
                wrapped(ui, "HidHide non installé : les jeux verraient deux manettes", p.amber);
            }
            let l = &st.output.latency_us;
            let kw = 86.0;
            if active && l.n > 0 {
                kv_row(ui, "Ajoutée", &format!("{:.0} / {:.0} µs", l.p50, l.p99), if l.p99 < 1000.0 { p.text } else { p.amber }, true, kw)
                    .on_hover_text("Latence ajoutée par EliteTune : médiane / 99e centile, de la lecture à l'envoi.");
                kv_row(ui, "Max", &format!("{:.0} µs", l.max), p.text, true, kw);
            } else {
                kv_row(ui, "Ajoutée", "-", p.text_faint, true, kw);
            }
            kv_row(ui, "Transmis", &format!("{}", st.output.submitted), p.text, true, kw);
            if st.output.failures > 0 {
                kv_row(ui, "Échecs", &format!("{}", st.output.failures), p.red, true, kw);
            }
            // Ce que voient les jeux (sonde garde-fou).
            if active && os.probe_valid {
                let good = os.virtual_visible_to_games && (!os.cloak_requested || !os.elite_visible_to_games);
                let col = if good { p.text_dim } else { p.amber };
                if !os.virtual_visible_to_games {
                    wrapped(ui, "Les jeux ne voient pas encore la manette virtuelle", col);
                } else if os.elite_visible_to_games {
                    wrapped(ui, if os.cloak_active { "Elite encore visible par les jeux : débranchez-la puis rebranchez-la" } else { "Les jeux voient l'Elite et la virtuelle" }, col);
                } else if os.other_visible_to_games == 0 {
                    wrapped(ui, "Les jeux ne voient que la manette virtuelle", col);
                }
                if os.virtual_visible_to_games && os.other_visible_to_games > 0 {
                    wrapped(ui, &format!("Les jeux voient aussi {} autre(s) manette(s), non Elite et non masquée(s)", os.other_visible_to_games), p.amber);
                }
            }
            if !os.message.is_empty() {
                wrapped(ui, &os.message, if os.message_is_error { p.red } else { p.text_faint });
            }
            if os.needs_elevation && !os.elevated && button(ui, "Relancer en administrateur").clicked() {
                self.exit.lock().unwrap().relaunch_admin = true;
                self.request_close(ui.ctx());
            }
        });
    }
}
