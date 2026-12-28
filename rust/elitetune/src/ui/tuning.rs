//! Page « Réglage des sticks » (sticks et gâchettes) et éditeur de courbe.

use egui::{pos2, vec2, Align2, CornerRadius, Rect, Sense, Stroke, StrokeKind, Ui};
use et_core::engine::{
    apply_expo, compute_rc_info, denormalize_axis, expo_power, process_stick, process_trigger, Curve, Gate, RcFilterParams, RcStage, StickParams,
    TriggerParams, EXPO_MAX, EXPO_MIN,
};
use et_core::{magnitude, normalize_stick, Vec2};

use super::app::{default_stick, App};
use super::theme::{alpha, f_mono, f_semi, f_ui, pal, sz};
use super::widgets::*;
use crate::runtime::output::OutputState;
use crate::runtime::poller::PollerStatus;

fn pct_fmt(v: f32) -> String {
    format!("{v:.1} %")
}

/// Curseur en pourcentage sur un champ [0, 1].
fn pct_slider(ui: &mut Ui, label: &str, v: &mut f32, max_pct: f32, tip: &str) -> bool {
    let mut x = *v * 100.0;
    let r = thin_slider(ui, label, &mut x, 0.0, max_pct, pct_fmt, 120.0, 0.0);
    let changed = x != *v * 100.0;
    if changed {
        *v = x / 100.0;
    }
    if !tip.is_empty() {
        r.on_hover_text(tip);
    }
    changed
}

impl App {
    pub fn draw_tuning(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let gap = 12.0;
        let live = st.connected && self.have_sample;
        let os = self.output.status();
        let mut changed = false;

        card(ui, "Moteur de traitement", "", vec2(0.0, 0.0), |ui| {
            // Etat du moteur, a droite du titre. Meme mode des deux cotes : un seul libelle.
            let mode = |s: &StickParams| -> String {
                if s.bypassed() {
                    "Pure Raw · bypass".into()
                } else if s.pure_raw {
                    "Raw + Courbe + RC".into()
                } else if s.rc.enabled {
                    "Traitement · RC".into()
                } else {
                    "Traitement actif".into()
                }
            };
            let (ml, mr) = (mode(&self.engine.left), mode(&self.engine.right));
            let lbl = if !self.engine.enabled {
                "Pure Raw · bypass".to_string()
            } else if ml == mr {
                ml
            } else {
                format!("G : {ml}  ·  D : {mr}")
            };
            card_corner_badge(ui, &lbl, style_for(if self.engine.enabled { p.green } else { p.amber }, true));

            ui.horizontal_wrapped(|ui| {
                changed |= chip_check(ui, "Traitement actif", &mut self.engine.enabled).changed();
                ui.add_space(20.0);
                if chip(ui, "Stick gauche", !self.tune_triggers && self.tune_left).clicked() {
                    self.tune_triggers = false;
                    self.tune_left = true;
                }
                if chip(ui, "Stick droit", !self.tune_triggers && !self.tune_left).clicked() {
                    self.tune_triggers = false;
                    self.tune_left = false;
                }
                if chip(ui, "Gâchettes", self.tune_triggers).clicked() {
                    self.tune_triggers = true;
                }
                ui.add_space(20.0);
                let trig = self.tune_triggers;
                let link = if trig { &mut self.link_triggers } else { &mut self.link_sticks };
                let r = chip_check(ui, if trig { "Lier LT / RT" } else { "Lier gauche / droite" }, link);
                if r.changed() && *link {
                    changed = true;
                }
                r.on_hover_text(format!("Tant que c'est coché, chaque modification est recopiée sur l'autre {}.", if trig { "gâchette" } else { "stick" }));
                if button(ui, "Copier vers l'autre").on_hover_text(format!("Copie une fois les réglages affichés vers l'autre {}.", if trig { "gâchette" } else { "stick" })).clicked() {
                    if trig {
                        if self.tune_lt {
                            self.engine.rt = self.engine.lt;
                        } else {
                            self.engine.lt = self.engine.rt;
                        }
                    } else if self.tune_left {
                        self.engine.right = self.engine.left;
                    } else {
                        self.engine.left = self.engine.right;
                    }
                    changed = true;
                }
                ui.add_space(20.0);
                if button(ui, "Valeurs par défaut").on_hover_text("Sticks : Radial, 5 % / 2 %. Gâchettes : course inchangée.").clicked() {
                    self.engine.left = default_stick();
                    self.engine.right = default_stick();
                    self.engine.lt = TriggerParams::default();
                    self.engine.rt = TriggerParams::default();
                    changed = true;
                }
            });
            let applied = st.output.engine_version == self.engine_version;
            let out_active = os.state == OutputState::Active;
            let (col, msg) = if !self.engine.enabled {
                (p.text_faint, "Pure Raw : la manette virtuelle reçoit le brut, bit pour bit (aucune deadzone, courbe ni filtre).")
            } else if !out_active {
                (p.amber, "Aperçu seulement : la sortie virtuelle est inactive, les jeux reçoivent la manette native (non traitée).")
            } else if !applied {
                (p.amber, "Application en cours…")
            } else {
                (p.green, "Appliqué à la manette virtuelle, dans le même cycle que la lecture (1 kHz).")
            };
            wrapped(ui, msg, col);
            faint(
                ui,
                "Rien n'est écrit dans la manette. Réglages conservés automatiquement d'une session à l'autre ; pour les nommer, page Profils. \
                 Transformation de la position de chaque stick (et lissage RC si activé) : aucune macro, aucun anti-recul.",
            );
        });
        if changed {
            self.push_engine();
        }

        ui.add_space(gap - ui.spacing().item_spacing.y);
        let avail = vec2(ui.available_width(), self.avail_h(ui).max(520.0));
        if self.tune_triggers {
            self.draw_trigger_tuning(ui, live, avail);
            return;
        }
        let left_w = (avail.y * 0.92).clamp(300.0, avail.x * 0.48);
        let (rx, ry) = if self.tune_left { (self.latest.lx, self.latest.ly) } else { (self.latest.rx, self.latest.ry) };
        let raw = normalize_stick(rx, ry);
        let prm = *self.params_for(self.tune_left);
        let out = self.live_out(self.tune_left, raw, &prm);

        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            card(ui, if self.tune_left { "Stick gauche" } else { "Stick droit" }, "APERÇU", vec2(left_w, avail.y), |ui| {
                self.draw_layer_legend(ui, true);
                let inn = ui.available_size();
                let text_h = 3.2 * 20.0;
                let size = inn.x.min(inn.y - text_h).max(140.0);
                // Trainee traitee calculee ici avec les reglages affiches (meme moteur desactive : apercu).
                self.tune_trail.clear();
                let src = if self.tune_left { &self.trail_l } else { &self.trail_r };
                self.tune_trail.extend(src.iter().map(|v| process_stick(*v, &prm)));
                ui.horizontal(|ui| {
                    ui.add_space(((inn.x - size) * 0.5).max(0.0));
                    let ri = RadarInput {
                        raw,
                        out,
                        show_out: true, // apercu toujours visible ici, meme moteur desactive
                        trail: Some(src),
                        out_trail: Some(&self.tune_trail),
                        connected: live,
                        params: if prm.pure_raw { None } else { Some(&prm) }, // Pure Raw : aucune deadzone appliquee
                        layers: self.layers,
                        zoom: 1.0,
                        ..Default::default()
                    };
                    radar(ui, size, &ri);
                });
                let mono = f_mono(sz::MONO);
                ui.label(
                    egui::RichText::new(format!("brut    {:+7} {:+7}   {:6.2} %", if live { rx } else { 0 }, if live { ry } else { 0 }, if live { magnitude(raw) * 100.0 } else { 0.0 }))
                        .font(mono.clone())
                        .color(if live { p.cyan } else { p.text_faint }),
                );
                ui.label(
                    egui::RichText::new(format!(
                        "traité  {:+7} {:+7}   {:6.2} %",
                        if live { denormalize_axis(out.x) } else { 0 },
                        if live { denormalize_axis(out.y) } else { 0 },
                        if live { magnitude(out) * 100.0 } else { 0.0 }
                    ))
                    .font(mono)
                    .color(if live { p.green } else { p.text_faint }),
                );
                faint(
                    ui,
                    if prm.raw_mode_active() && self.engine.enabled {
                        "Raw + Courbe + RC : brut, filtre RC (si coché) et courbe, sans deadzone."
                    } else if prm.pure_raw {
                        "Pure Raw : brut et traité sont superposés."
                    } else if !self.engine.enabled {
                        "Aperçu : le traitement est désactivé (Pure Raw)."
                    } else if prm.rc.enabled {
                        "Point vert : sortie filtrée réelle ; traînée sans filtre RC."
                    } else {
                        "Ambre : deadzone et limite de saturation (espace d'entrée)."
                    },
                );
            });
            card(ui, "Réglages", "", vec2(ui.available_width(), avail.y), |ui| {
                // Zone defilante : Mode + Gate + Deadzones + Filtre RC + Courbe ne tiennent pas toujours
                // en hauteur ; la courbe garde une hauteur visible minimale.
                let view_h = ui.available_height();
                let mut ch = false;
                egui::ScrollArea::vertical().id_salt("stick_params").auto_shrink([false, false]).show(ui, |ui| {
                    let sp = if self.tune_left { &mut self.engine.left } else { &mut self.engine.right };
                    ch = stick_params_ui(ui, sp, raw, live, (view_h * 0.45).max(230.0));
                });
                if ch {
                    self.push_engine();
                }
            });
        });
    }

    fn draw_trigger_tuning(&mut self, ui: &mut Ui, live: bool, avail: egui::Vec2) {
        let p = pal();
        let gap = 12.0;
        let left_w = (avail.x * 0.42).clamp(300.0, avail.x * 0.48);
        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            card(ui, "Gâchettes", "BRUT → TRAITÉ", vec2(left_w, avail.y), |ui| {
                let block = |ui: &mut Ui, name: &str, raw_v: u8, tp: &TriggerParams, selected: bool| {
                    let out_v = process_trigger(raw_v, tp);
                    ui.add_space(8.0);
                    ui.label(egui::RichText::new(name).font(f_semi(sz::UI)).color(if selected { p.text } else { p.text_dim }));
                    let w = ui.available_width();
                    let h = 22.0;
                    let bar = |ui: &mut Ui, frac: f32, col: egui::Color32, zones: bool| {
                        let (r, _) = ui.allocate_exact_size(vec2(w, h), Sense::hover());
                        let pa = ui.painter();
                        let cr = CornerRadius::same(4);
                        pa.rect_filled(r, cr, p.deep);
                        if zones {
                            // debut ignore et fin de course deja a 100 %, en ambre
                            if tp.inner > 0.0 {
                                pa.rect_filled(Rect::from_min_max(r.min, pos2(r.left() + w * tp.inner, r.bottom())), cr, alpha(p.amber, 45));
                            }
                            if tp.outer > 0.0 {
                                pa.rect_filled(Rect::from_min_max(pos2(r.right() - w * tp.outer, r.top()), r.max), cr, alpha(p.amber, 45));
                            }
                        }
                        if frac > 0.0 {
                            pa.rect_filled(Rect::from_min_max(r.min, pos2(r.left() + w * frac, r.bottom())), cr, alpha(col, 200));
                        }
                        pa.rect_stroke(r, cr, Stroke::new(1.0, p.border), StrokeKind::Inside);
                    };
                    bar(ui, if live { raw_v as f32 / 255.0 } else { 0.0 }, if raw_v >= 255 { p.red } else { p.cyan }, true);
                    bar(ui, if live { out_v as f32 / 255.0 } else { 0.0 }, p.green, false);
                    ui.horizontal(|ui| {
                        let rv = if live { raw_v } else { 0 };
                        let ov = if live { out_v } else { 0 };
                        ui.label(egui::RichText::new(format!("brut   {rv:3}  {:5.1} %", rv as f32 / 2.55)).font(f_mono(sz::MONO)).color(if live { p.cyan } else { p.text_faint }));
                        ui.add_space(16.0);
                        ui.label(egui::RichText::new(format!("traité {ov:3}  {:5.1} %", ov as f32 / 2.55)).font(f_mono(sz::MONO)).color(if live { p.green } else { p.text_faint }));
                    });
                };
                block(ui, "LT", self.latest.lt, &self.engine.lt, self.tune_lt);
                block(ui, "RT", self.latest.rt, &self.engine.rt, !self.tune_lt);
                ui.add_space(10.0);
                faint(ui, "Barre du haut : course brute, zones ambre = début ignoré et fin de course déjà à 100 %. Barre du bas : valeur envoyée à la manette virtuelle.");
                ui.add_space(4.0);
                faint(ui, "Les crans de gâchette (trigger locks) de l'Elite agissent dans la manette, avant EliteTune. Vérifiez sur la barre brute la course réellement rapportée dans chaque position.");
                if !self.engine.enabled {
                    ui.add_space(4.0);
                    faint(ui, "Aperçu : le traitement est désactivé.");
                }
            });
            card(ui, "Réglages", "", vec2(ui.available_width(), avail.y), |ui| {
                ui.horizontal(|ui| {
                    if chip(ui, "LT (gauche)", self.tune_lt).clicked() {
                        self.tune_lt = true;
                    }
                    ui.add_space(10.0);
                    if chip(ui, "RT (droite)", !self.tune_lt).clicked() {
                        self.tune_lt = false;
                    }
                });
                let raw_v = if self.tune_lt { self.latest.lt } else { self.latest.rt };
                let tp = if self.tune_lt { &mut self.engine.lt } else { &mut self.engine.rt };
                let mut ch = false;
                ui.add_space(6.0);
                section_label(ui, "COURSE");
                ch |= pct_slider(ui, "Début ignoré", &mut tp.inner, 30.0, "Début de course sans effet : évite les pressions involontaires.");
                ch |= pct_slider(ui, "Fin à 100 %", &mut tp.outer, 30.0, "Fin de course où la sortie est déjà à 100 % : tir complet sans enfoncer à fond.");
                ch |= pct_slider(ui, "Anti-deadzone", &mut tp.anti_deadzone, 40.0, "Sortie minimale dès le début ignoré franchi, pour passer la deadzone de gâchette du jeu.");
                let x = raw_v as f32 / 255.0;
                let marker = if live && x > tp.inner { ((x - tp.inner) / (1.0 - tp.inner - tp.outer)).clamp(0.0, 1.0) } else { -1.0 };
                ch |= curve_section(ui, &mut tp.curve, marker, 0.0, 0.0);
                if ch {
                    self.push_engine();
                }
            });
        });
    }
}

/// Reglages d'un stick (mode, gate, deadzones, filtre RC, courbe exposant, courbe a points).
/// Renvoie true si quelque chose a change.
fn stick_params_ui(ui: &mut Ui, p: &mut StickParams, raw: Vec2, live: bool, curve_h: f32) -> bool {
    let pl = pal();
    let mut ch = false;
    section_label(ui, "MODE");
    let mode_raw_rc = p.pure_raw && p.raw_rc;
    ui.horizontal_wrapped(|ui| {
        if chip(ui, "Traitement", !p.pure_raw).on_hover_text("Gate, deadzones, filtre RC et courbe de réponse appliqués (réglages ci-dessous).").clicked() {
            p.pure_raw = false;
            p.raw_rc = false;
            ch = true;
        }
        if chip(ui, "Pure Raw", p.pure_raw && !p.raw_rc)
            .on_hover_text("Bypass complet : sortie = entrée brute, bit pour bit. Ni centre, ni deadzone, ni\nanti-deadzone, ni gate, ni courbe, ni filtre. Vos réglages sont conservés mais ignorés.")
            .clicked()
        {
            p.pure_raw = true;
            p.raw_rc = false;
            ch = true;
        }
        if chip(ui, "Raw + Courbe + RC", mode_raw_rc)
            .on_hover_text("Brut + courbe concave / convexe + filtre RC facultatif. Deadzones à 0 %, pas de gate,\npas de courbe à points : le jeu garde ses propres réglages.")
            .clicked()
        {
            p.pure_raw = true;
            p.raw_rc = true; // filtre RC laisse tel quel (desactive par defaut)
            ch = true;
        }
    });
    let mode_raw_rc = p.pure_raw && p.raw_rc;
    if p.pure_raw {
        // Badge et detail sur leur propre ligne : jamais coupes.
        let on = p.raw_mode_active();
        ui.horizontal_wrapped(|ui| {
            badge(ui, if on { "RAW + COURBE + RC ACTIF" } else { "PURE RAW ACTIF" }, style_for(pl.green, true));
            let d = if on && p.expo != 0.0 && p.rc.enabled {
                format!("courbe {:+.1} · RC {:.0} Hz {}", p.expo * 10.0, p.rc.cutoff_hz, if p.raw_stage == RcStage::PreCurve { "avant courbe" } else { "après courbe" })
            } else if on && p.expo != 0.0 {
                format!("courbe {:+.1} · RC désactivé", p.expo * 10.0)
            } else if on {
                format!("courbe linéaire · RC {:.0} Hz", p.rc.cutoff_hz)
            } else if mode_raw_rc {
                "courbe 0 et filtre décoché : brut tel quel".into()
            } else {
                "brut transmis tel quel".into()
            };
            colored(ui, &d, if mode_raw_rc && !on { pl.amber } else { pl.text_dim });
        });
    }
    // Raw + Courbe + RC : les blocs inactifs montrent les valeurs reellement appliquees (0 %, lineaire),
    // sans effacer les reglages enregistres (retrouves en revenant au mode Traitement).
    let mut g = *p;
    if mode_raw_rc {
        g.inner = 0.0;
        g.outer = 0.0;
        g.anti_deadzone = 0.0;
        g.center = Vec2::default();
        g.curve = Curve::linear();
    }
    let mut gch = false;
    ui.add_space(6.0);
    ui.add_enabled_ui(!p.pure_raw, |ui| {
        section_label(ui, "GATE");
        ui.horizontal(|ui| {
            for gate in [Gate::Radial, Gate::Square, Gate::RoundDiagonal] {
                if chip(ui, gate.name(), g.gate == gate).clicked() {
                    g.gate = gate;
                    gch = true;
                }
            }
        });
        faint(
            ui,
            match g.gate {
                Gate::Radial => "Deadzone ronde, angle conservé. Sortie en disque : en diagonale, chaque axe plafonne à 71 %.",
                Gate::Square => "Deadzone par axe (croix morte autour des axes). Diagonales à 100 % ; angle déformé près des axes.",
                Gate::RoundDiagonal => "Deadzone ronde puis projection disque → carré : diagonales à 100 % sans croix morte. Légère déformation d'angle entre axes et diagonales.",
            },
        );
        ui.add_space(6.0);
        section_label(ui, "DEADZONES");
        gch |= pct_slider(ui, "Intérieure", &mut g.inner, 30.0, "Zone centrale sans sortie : absorbe le bruit et le drift au repos.");
        gch |= pct_slider(ui, "Extérieure", &mut g.outer, 20.0, "Bord où la sortie est déjà à 100 % : garantit d'atteindre le maximum.");
        gch |= pct_slider(
            ui,
            "Anti-deadzone",
            &mut g.anti_deadzone,
            40.0,
            "Sortie minimale dès la sortie de la deadzone, pour franchir la deadzone du jeu.\nMieux : régler la deadzone du jeu au minimum plutôt que d'empiler les deux.",
        );
        if mode_raw_rc {
            faint(ui, "Raw + Courbe + RC : deadzones à 0 % et courbe à points linéaire, imposées. Vos réglages sont conservés et reviennent en mode Traitement.");
        }
    });

    ui.add_space(6.0);
    // Filtre RC : actif en mode Traitement et en Raw + Courbe + RC ; ignore en Pure Raw (bypass).
    ui.add_enabled_ui(!(p.pure_raw && !p.raw_rc), |ui| {
        section_label(ui, "FILTRE RC (PASSE-BAS 1ER ORDRE)");
        ui.horizontal(|ui| {
            ch |= chip_check(ui, "Filtre RC", &mut p.rc.enabled)
                .on_hover_text("Lisse le micro-jitter du capteur. Contrepartie : un retard, d'autant plus grand que\nla fréquence de coupure est basse. Calculé à 1 kHz avec le temps réel entre deux cycles.")
                .changed();
            ui.add_space(10.0);
            // Place du filtre : propre a chaque mode (Traitement : apres courbe par defaut ; Raw + Courbe
            // + RC : avant la courbe exposant par defaut, pour ne pas amplifier le bruit).
            let raw_mode = p.pure_raw;
            ui.add_enabled_ui(p.rc.enabled, |ui| {
                let stg = if raw_mode { &mut p.raw_stage } else { &mut p.rc.stage };
                let pre_tip = if raw_mode {
                    "Par défaut dans ce mode. Lisse le brut, puis applique la courbe : les micro-mouvements\nsont amplifiés, mais pas le micro-bruit déjà lissé."
                } else {
                    "Filtre la position après la deadzone, avant la courbe : le jitter est lissé avant\nd'être amplifié par une courbe raide. Retard ressenti variable selon la pente."
                };
                if chip(ui, "Avant courbe", *stg == RcStage::PreCurve).on_hover_text(pre_tip).clicked() {
                    *stg = RcStage::PreCurve;
                    ch = true;
                }
                let post_tip = if raw_mode {
                    "Applique la courbe au brut, puis lisse la sortie : retard égal partout, mais le bruit\nest amplifié par la courbe avant d'être lissé."
                } else {
                    "Par défaut. Filtre la sortie finale envoyée au jeu : retard égal partout."
                };
                if chip(ui, "Après courbe", *stg == RcStage::PostCurve).on_hover_text(post_tip).clicked() {
                    *stg = RcStage::PostCurve;
                    ch = true;
                }
            });
        });
        ui.add_enabled_ui(p.rc.enabled, |ui| {
            let mut fc = p.rc.cutoff_hz;
            thin_slider(ui, "Coupure", &mut fc, RcFilterParams::MIN_HZ, RcFilterParams::MAX_HZ, |v| format!("{v:.0} Hz"), 120.0, 0.0)
                .on_hover_text("Fréquence de coupure fc : au-dessus, les variations sont atténuées.\nLes mouvements volontaires du pouce restent en général sous 10-15 Hz.");
            if fc != p.rc.cutoff_hz {
                p.rc.cutoff_hz = fc;
                ch = true;
            }
            let inf = compute_rc_info(p.rc.cutoff_hz);
            wrapped(
                ui,
                &format!(
                    "Retard estimé : {:.1} ms (τ, mouvement lent) · {:.2} ms à {:.0} Hz (déphasage -45°) · 95 % d'un échelon en {:.1} ms.",
                    inf.tau_ms, inf.delay_at_fc_ms, p.rc.cutoff_hz, inf.settle95_ms
                ),
                if p.rc.enabled { pl.text_dim } else { pl.text_faint },
            );
        });
    });

    // Courbe exposant : separee du filtre RC, active en Traitement et en Raw + Courbe + RC.
    ui.add_space(6.0);
    ui.add_enabled_ui(!(p.pure_raw && !p.raw_rc), |ui| {
        section_label(ui, "COURBE CONCAVE / CONVEXE");
        // Affiche de -10 a +10 (pas de 0,1) ; enregistre de -1 a +1 (c = valeur / 10).
        let mut e = p.expo * 10.0;
        let before = e;
        thin_slider(ui, "Courbe", &mut e, EXPO_MIN * 10.0, EXPO_MAX * 10.0, |v| format!("{v:+.1}"), 120.0, 0.0)
            .on_hover_text("Négatif : concave, amplifie les petits mouvements au centre (y = x^p, p < 1).\n0 : linéaire. Positif : convexe, adoucit le centre (p > 1). Maj : réglage fin.");
        if e != before {
            let e = (e * 10.0).round() / 10.0;
            p.expo = if e.abs() < 0.05 { 0.0 } else { e / 10.0 }; // aimant sur 0 : lineaire exact
            ch = true;
        }
        let pw = expo_power(p.expo);
        let (y10, y25) = (apply_expo(0.10, p.expo), apply_expo(0.25, p.expo));
        let kind = if p.expo < 0.0 { "Concave" } else if p.expo > 0.0 { "Convexe" } else { "Linéaire" };
        wrapped(
            ui,
            &format!("{kind} · p = {pw:.3} · 10 % du stick → {:.1} % · 25 % → {:.1} % · 100 % → 100 %", y10 * 100.0, y25 * 100.0),
            if p.expo < 0.0 { pl.green } else if p.expo > 0.0 { pl.cyan } else { pl.text_dim },
        );
        if p.expo != 0.0 && button(ui, "Revenir au linéaire (0)").clicked() {
            p.expo = 0.0;
            ch = true;
        }
        if p.expo < 0.0 && p.pure_raw {
            wrapped(ui, "Sans deadzone, une courbe concave amplifie aussi le drift au repos : gardez une deadzone dans le jeu.", pl.amber);
        }
    });

    ui.add_space(6.0);
    let expo = if p.bypassed() { 0.0 } else { p.expo };
    ui.add_enabled_ui(!p.pure_raw, |ui| {
        let marker = if live {
            let v = Vec2::new(raw.x - g.center.x, raw.y - g.center.y);
            let r = if g.gate == Gate::Square { v.x.abs().max(v.y.abs()) } else { magnitude(v) };
            if r > g.inner { ((r - g.inner) / (1.0 - g.inner - g.outer)).clamp(0.0, 1.0) } else { -1.0 }
        } else {
            -1.0
        };
        gch |= curve_section(ui, &mut g.curve, marker, curve_h, expo);
    });
    if gch && !mode_raw_rc {
        p.gate = g.gate;
        p.inner = g.inner;
        p.outer = g.outer;
        p.anti_deadzone = g.anti_deadzone;
        p.curve = g.curve;
        ch = true;
    }
    ch
}

/// Presets, +/- point, graphe et saisie numerique des points (precision au dixieme de %).
pub fn curve_section(ui: &mut Ui, c: &mut Curve, marker: f32, min_h: f32, expo: f32) -> bool {
    let pl = pal();
    let mut ch = false;
    ui.add_space(6.0);
    section_label(ui, "COURBE DE RÉPONSE");
    ui.horizontal_wrapped(|ui| {
        for (name, mid) in [("Linéaire", 0.5), ("Précision", 0.36), ("Très précis", 0.25), ("Réactif", 0.64)] {
            if button(ui, name).clicked() {
                *c = if mid == 0.5 { Curve::linear() } else { Curve::three_point(mid) };
                ch = true;
            }
        }
        ui.add_space(12.0);
        if button(ui, "+ point").clicked() && c.count < Curve::MAX_POINTS {
            // Inserer au milieu du plus grand intervalle.
            let mut k = 0;
            for i in 1..c.count - 1 {
                if c.pts[i + 1].x - c.pts[i].x > c.pts[k + 1].x - c.pts[k].x {
                    k = i;
                }
            }
            let x = 0.5 * (c.pts[k].x + c.pts[k + 1].x);
            let y = c.eval(x);
            for i in (k + 2..=c.count).rev() {
                c.pts[i] = c.pts[i - 1];
            }
            c.pts[k + 1] = Vec2::new(x, y);
            c.count += 1;
            c.prepare();
            ch = true;
        }
        if button(ui, "- point").clicked() && c.count > 2 {
            // Retire le point interieur le plus proche de la droite qui relie ses voisins.
            let mut best = c.count - 2;
            let mut best_err = f32::MAX;
            for i in 1..c.count - 1 {
                let (a, b, m) = (c.pts[i - 1], c.pts[i + 1], c.pts[i]);
                let t = (m.x - a.x) / (b.x - a.x);
                let err = (a.y + t * (b.y - a.y) - m.y).abs();
                if err < best_err {
                    best_err = err;
                    best = i;
                }
            }
            for i in best..c.count - 1 {
                c.pts[i] = c.pts[i + 1];
            }
            c.count -= 1;
            c.prepare();
            ch = true;
        }
    });
    // Graphe a gauche, saisie numerique des points a droite.
    let rest_w = ui.available_width();
    let ah = ui.available_height();
    let h = if ah.is_finite() { (ah - 30.0).max(min_h).max(160.0) } else { min_h.max(160.0) };
    let list_w = 190.0;
    let plot_w = (rest_w - list_w - 12.0).min(h * 1.25).max(160.0);
    ui.horizontal_top(|ui| {
        ch |= curve_editor(ui, c, marker, vec2(plot_w, h), expo);
        ui.add_space(4.0);
        ui.vertical(|ui| {
            ui.set_width(list_w);
            section_label(ui, "POINTS  entrée → sortie");
            let mut edited = false;
            for i in 0..c.count {
                ui.horizontal(|ui| {
                    let mut x = c.pts[i].x * 100.0;
                    let mut y = c.pts[i].y * 100.0;
                    let enabled = i > 0; // origine imposee : pas de sortie au repos
                    let (lo, hi) = if i == 0 { (0.0, 0.0) } else { (c.pts[i - 1].x * 100.0 + 1.0, if i + 1 < c.count { c.pts[i + 1].x * 100.0 - 1.0 } else { 100.0 }) };
                    ui.add_enabled_ui(enabled, |ui| {
                        let rx = ui.add_sized(vec2(82.0, 24.0), egui::DragValue::new(&mut x).speed(0.1).range(lo..=hi.max(lo)).fixed_decimals(1));
                        let ry = ui.add_sized(vec2(82.0, 24.0), egui::DragValue::new(&mut y).speed(0.1).range(0.0..=100.0).fixed_decimals(1));
                        if enabled && (rx.changed() || ry.changed()) {
                            c.pts[i] = Vec2::new(x.clamp(lo, hi.max(lo)) / 100.0, y / 100.0);
                            edited = true;
                        }
                        rx.on_hover_text("Glisser, ou cliquer pour saisir une valeur (en %).");
                    });
                });
            }
            if edited {
                c.prepare();
                ch = true;
            }
        });
    });
    faint(ui, "Glisser les points ambre ou les saisir. Interpolation monotone : la sortie ne recule jamais.");
    let _ = pl;
    ch
}

/// Graphe entree / sortie de la courbe : diagonale, courbe resultante (verte), courbe a points seule
/// (ambre fin) si l'exposant est actif, marqueur de la position courante (cyan) et poignees ambre
/// deplacables.
fn curve_editor(ui: &mut Ui, c: &mut Curve, marker: f32, size: egui::Vec2, expo: f32) -> bool {
    let p = pal();
    let (rect, _) = ui.allocate_exact_size(size, Sense::hover());
    let enabled = ui.is_enabled();
    let mult = if enabled { 1.0 } else { 0.45 };
    let pa = ui.painter_at(rect);
    let plot = Rect::from_min_max(pos2(rect.left() + 38.0, rect.top() + 18.0), pos2(rect.right() - 10.0, rect.bottom() - 34.0));
    pa.rect_filled(plot, CornerRadius::same(6), p.deep);
    pa.rect_stroke(plot, CornerRadius::same(6), Stroke::new(1.0, p.border), StrokeKind::Inside);
    let to_s = |x: f32, y: f32| pos2(plot.left() + (x + 0.02) / 1.04 * plot.width(), plot.bottom() - (y + 0.02) / 1.04 * plot.height());
    let from_s = |q: egui::Pos2| ((q.x - plot.left()) / plot.width() * 1.04 - 0.02, (plot.bottom() - q.y) / plot.height() * 1.04 - 0.02);
    let tf = f_mono(sz::MONO * 0.78);
    for k in 0..=4 {
        let v = k as f32 / 4.0;
        let gs = Stroke::new(1.0, alpha(p.grid, 170));
        pa.line_segment([to_s(v, -0.02), to_s(v, 1.02)], gs);
        pa.line_segment([to_s(-0.02, v), to_s(1.02, v)], gs);
        let lbl = match k {
            0 => "0",
            1 => "0.25",
            2 => "0.5",
            3 => "0.75",
            _ => "1",
        };
        pa.text(pos2(to_s(v, 0.0).x, plot.bottom() + 4.0), Align2::CENTER_TOP, lbl, tf.clone(), p.text_dim);
        pa.text(pos2(plot.left() - 5.0, to_s(0.0, v).y), Align2::RIGHT_CENTER, lbl, tf.clone(), p.text_dim);
    }
    pa.text(pos2(plot.center().x, rect.bottom() - 2.0), Align2::CENTER_BOTTOM, "entrée (après deadzone)", f_ui(sz::CAPS + 1.0), p.text_dim);
    pa.text(pos2(plot.left(), rect.top() + 2.0), Align2::LEFT_TOP, "sortie", f_ui(sz::CAPS + 1.0), p.text_dim);
    // Diagonale (identite).
    pa.line_segment([to_s(0.0, 0.0), to_s(1.0, 1.0)], Stroke::new(1.0, p.text_faint));
    let pts_curve: Vec<egui::Pos2> = (0..=128).map(|i| i as f32 / 128.0).map(|x| to_s(x, c.eval(x))).collect();
    if expo != 0.0 {
        pa.add(egui::Shape::line(pts_curve, Stroke::new(1.0, p.amber.gamma_multiply(mult))));
    }
    let res: Vec<egui::Pos2> = (0..=128).map(|i| i as f32 / 128.0).map(|x| to_s(x, apply_expo(c.eval(x), expo))).collect();
    pa.add(egui::Shape::line(res, Stroke::new(2.0, p.green.gamma_multiply(mult))));
    if marker >= 0.0 {
        pa.circle_filled(to_s(marker, apply_expo(c.eval(marker), expo)), 5.0, p.cyan);
    }
    let mut ch = false;
    for i in 1..c.count {
        let pt = to_s(c.pts[i].x, c.pts[i].y);
        let hit = Rect::from_center_size(pt, vec2(18.0, 18.0));
        let resp = ui.interact(hit, ui.scope_id().with(("curve_pt", i)), Sense::drag());
        if enabled && resp.dragged() {
            if let Some(q) = resp.interact_pointer_pos() {
                let (x, y) = from_s(q);
                let last = i == c.count - 1;
                let lo = c.pts[i - 1].x + 0.01;
                let hi = if last { 1.0 } else { c.pts[i + 1].x - 0.01 };
                c.pts[i] = Vec2::new(x.clamp(lo, hi.max(lo)), y.clamp(0.0, 1.0));
                ch = true;
            }
        }
        let big = enabled && (resp.hovered() || resp.dragged());
        if big {
            ui.ctx().set_cursor_icon(egui::CursorIcon::Grab);
            pa.circle_filled(pt, 10.0, alpha(p.amber, 50));
        }
        pa.circle_filled(pt, if big { 6.5 } else { 5.0 }, p.amber.gamma_multiply(mult));
        resp.on_hover_text(format!("{:.1} % → {:.1} %", c.pts[i].x * 100.0, c.pts[i].y * 100.0));
    }
    if ch {
        c.prepare();
    }
    ch
}

#[allow(dead_code)]
fn _unused(t: &TriggerParams) -> u8 {
    process_trigger(0, t)
}
