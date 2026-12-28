//! Page « Tests & diagnostic » : mesures du brut, avant traitement. Rien n'est applique
//! automatiquement : une suggestion ne s'applique que sur un clic.

use egui::{vec2, Ui};
use et_core::diagnostics::{AxisResolution, CircularityAnalyzer};
use et_core::{magnitude, normalize_stick, Vec2};

use super::app::{App, DiagTest, RETURN_TARGET};
use super::theme::{f_mono, pal, sz};
use super::widgets::*;
use crate::runtime::poller::PollerStatus;

impl App {
    fn diag_start(&mut self) {
        self.rest.reset();
        self.ret.reset();
        self.circ.reset();
        self.res.reset();
        self.diag_running = true;
        self.diag_start = self.now_s();
    }

    fn diag_apply(&mut self, what: &str, inner: f32, center: Option<Vec2>, outer: f32) {
        let p = if self.diag_left { &mut self.engine.left } else { &mut self.engine.right };
        if inner >= 0.0 {
            p.inner = inner;
        }
        if let Some(c) = center {
            p.center = c;
        }
        if outer >= 0.0 {
            p.outer = outer;
        }
        self.tune_left = self.diag_left; // si les sticks sont lies, la copie part de celui qu'on vient de regler
        self.tune_triggers = false;
        self.push_engine();
        self.diag_msg = format!(
            "{what} appliqué au stick {} (réglage logiciel).{}",
            if self.diag_left { "gauche" } else { "droit" },
            if self.engine.enabled { "" } else { " Cochez « Traitement actif » pour l'envoyer aux jeux." }
        );
        self.diag_msg_t = self.now_s();
    }

    pub fn draw_diagnostics(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let gap = 12.0;
        let live = st.connected && self.have_sample;
        let now = self.now_s();
        if self.diag_running && !live {
            self.diag_running = false;
        }
        let cur = if self.diag_left { normalize_stick(self.latest.lx, self.latest.ly) } else { normalize_stick(self.latest.rx, self.latest.ry) };
        // Repos et retour : echantillonnes a chaque image (la manette n'envoie rien tant que rien ne
        // bouge, l'horloge doit pourtant avancer).
        if self.diag_running {
            match self.diag_test {
                DiagTest::Rest => {
                    self.rest.add(cur);
                    if now - self.diag_start >= self.diag_rest_secs as f64 {
                        self.diag_running = false;
                    }
                }
                DiagTest::Return => {
                    self.ret.add(now, cur);
                    if self.ret.points().len() >= RETURN_TARGET {
                        self.diag_running = false;
                    }
                }
                _ => {}
            }
        }

        card(ui, "Choisir un test", "Signal brut", vec2(0.0, 0.0), |ui| {
            ui.horizontal_wrapped(|ui| {
                let running = self.diag_running;
                ui.add_enabled_ui(!running, |ui| {
                    for (t, name) in [(DiagTest::Rest, "Repos (drift)"), (DiagTest::Return, "Retour au centre"), (DiagTest::Circularity, "Circularité"), (DiagTest::Resolution, "Résolution")] {
                        if chip(ui, name, self.diag_test == t).clicked() {
                            self.diag_test = t;
                            self.diag_zoom = if matches!(t, DiagTest::Rest | DiagTest::Return) { 8.0 } else { 1.0 };
                        }
                    }
                    ui.add_space(20.0);
                    if chip(ui, "Stick gauche", self.diag_left).clicked() {
                        self.diag_left = true;
                    }
                    if chip(ui, "Stick droit", !self.diag_left).clicked() {
                        self.diag_left = false;
                    }
                    if self.diag_test == DiagTest::Rest {
                        ui.add_space(20.0);
                        thin_slider(ui, "Durée", &mut self.diag_rest_secs, 2.0, 15.0, |v| format!("{v:.0} s"), 52.0, 210.0);
                    }
                });
                ui.add_space(20.0);
                if !self.diag_running {
                    let r = ui.add_enabled_ui(live, |ui| primary_button(ui, "Démarrer")).inner;
                    if r.clicked() {
                        self.diag_start();
                    }
                } else if danger_button(ui, "Arrêter", false).clicked() {
                    self.diag_running = false;
                }
            });
            let how = match self.diag_test {
                DiagTest::Rest => "Posez la manette à plat sans toucher les sticks, puis Démarrer. Mesure le décalage moyen (drift) et le bruit au repos.",
                DiagTest::Return => "Poussez le stick à fond puis lâchez-le d'un coup, dans des directions variées. Chaque position de repos est relevée automatiquement (8 lâchers).",
                DiagTest::Circularity => "Faites tourner le stick lentement contre le bord, plusieurs tours dans les deux sens. Le contour montre le rayon atteint dans chaque direction.",
                DiagTest::Resolution => "Balayez lentement toute la course des deux axes. Compte les valeurs distinctes rapportées et en déduit le pas.",
            };
            wrapped(ui, how, p.text_dim);
            let (scol, status) = if !live {
                (p.text_faint, "Aucune manette : branchez-la pour mesurer.".to_string())
            } else if self.diag_running {
                let s = match self.diag_test {
                    DiagTest::Rest => format!("Mesure en cours… {:.1} / {:.0} s", now - self.diag_start, self.diag_rest_secs),
                    DiagTest::Return => format!("Mesure en cours… {} / {RETURN_TARGET} lâchers{}", self.ret.points().len(), if self.ret.armed() { "  (lâchez le stick)" } else { "" }),
                    _ => "Mesure en cours… Arrêter quand c'est fini.".into(),
                };
                (p.amber, s)
            } else {
                (p.text_faint, "Prêt. Rien n'est écrit dans la manette ; une suggestion ne s'applique que si vous cliquez dessus.".into())
            };
            colored(ui, &status, scol);
        });

        ui.add_space(gap - ui.spacing().item_spacing.y);
        let avail = vec2(ui.available_width(), self.avail_h(ui).max(460.0));
        let left_w = (avail.y * 0.92).clamp(300.0, avail.x * 0.5);
        let rs = self.rest.compute();
        let rt = self.ret.compute();
        let cs = self.circ.compute();

        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            card(ui, if self.diag_left { "Stick gauche" } else { "Stick droit" }, "Brut", vec2(left_w, avail.y), |ui| {
                thin_slider(ui, "Zoom", &mut self.diag_zoom, 1.0, 20.0, |v| format!("x{v:.0}"), 48.0, 240.0);
                let inn = ui.available_size();
                let size = inn.x.min(inn.y - 52.0).max(140.0);
                let marks: Vec<Vec2> = self.ret.points().iter().map(|q| q.rest).collect();
                let mut ri = RadarInput {
                    raw: cur,
                    trail: Some(if self.diag_left { &self.trail_l } else { &self.trail_r }),
                    connected: live,
                    zoom: self.diag_zoom,
                    layers: RadarLayers { raw: true, out: false, zones: false, grid: false },
                    ..Default::default()
                };
                match self.diag_test {
                    DiagTest::Rest if rs.n > 0 => {
                        ri.mean = Some(rs.mean);
                        ri.suggest_center = rs.mean;
                        ri.suggest_radius = rs.suggested_inner_centered;
                    }
                    DiagTest::Return if rt.n > 0 => {
                        ri.marks = Some(&marks);
                        ri.mean = Some(rt.mean);
                        ri.suggest_radius = rt.suggested_inner_raw; // autour du zero : couvre tous les retours
                    }
                    DiagTest::Circularity => ri.radii = Some(self.circ.radii()),
                    _ => {}
                }
                ui.horizontal(|ui| {
                    ui.add_space(((inn.x - size) * 0.5).max(0.0));
                    radar(ui, size, &ri);
                });
                faint(
                    ui,
                    if self.diag_test == DiagTest::Circularity {
                        "Contour : vert = 100 % (±5), ambre = écart, rouge = au-delà de 120 % (plage carrée)."
                    } else {
                        "Croix rouge : centre mesuré. Cercle vert pointillé : deadzone suggérée. Croix ambre : positions de retour."
                    },
                );
            });

            card(ui, "Résultats", "", vec2(ui.available_width(), avail.y), |ui| {
                let kw = 230.0;
                let row = |ui: &mut Ui, k: &str, v: &str, col: egui::Color32| {
                    kv_row(ui, k, v, col, true, kw);
                };
                let pctc = |f: f32| format!("{:+6.2} %  ({:+})", f * 100.0, (f * 32767.0).round() as i32);
                let verdict = |ui: &mut Ui, off: f32| {
                    let (col, t) = if off < 0.02 {
                        (p.green, "Centre sain (< 2 %)")
                    } else if off < 0.06 {
                        (p.amber, "Léger décalage (2 à 6 %)")
                    } else {
                        (p.red, "Décalage marqué (> 6 %)")
                    };
                    kv_row(ui, "Verdict (indicatif)", t, col, false, kw);
                };
                let cp = *self.params_for(self.diag_left);
                section_label(ui, "Réglage actuel");
                row(ui, "Deadzone intérieure", &format!("{:.1} %", cp.inner * 100.0).replace('.', ","), p.text_dim);
                row(ui, "Deadzone extérieure", &format!("{:.1} %", cp.outer * 100.0).replace('.', ","), p.text_dim);
                row(ui, "Centre X / Y", &format!("{:+.2} / {:+.2} %", cp.center.x * 100.0, cp.center.y * 100.0).replace('.', ","), p.text_dim);
                ui.add_space(6.0);
                let running = self.diag_running;
                let mut apply: Option<(&str, f32, Option<Vec2>, f32)> = None;
                match self.diag_test {
                    DiagTest::Rest => {
                        if rs.n == 0 {
                            faint(ui, "Pas encore de mesure.");
                        } else {
                            section_label(ui, "Mesure");
                            row(ui, "Échantillons", &format!("{}", rs.n), p.text);
                            row(ui, "Décalage moyen X", &pctc(rs.mean.x), p.text);
                            row(ui, "Décalage moyen Y", &pctc(rs.mean.y), p.text);
                            row(ui, "Décalage |v|", &pctc(magnitude(rs.mean)), p.text);
                            row(ui, "Bruit (σ)", &pctc(rs.sigma), p.text);
                            row(ui, "Écart max au centre mesuré", &pctc(rs.max_dev), p.text);
                            row(ui, "Écart max au zéro", &pctc(rs.max_abs), p.text);
                            verdict(ui, magnitude(rs.mean));
                            ui.add_space(8.0);
                            section_label(ui, "Suggestions");
                            ui.add_enabled_ui(!running && rs.n >= 30, |ui| {
                                ui.horizontal_wrapped(|ui| {
                                    if button(ui, &format!("Deadzone intérieure {:.1} %", rs.suggested_inner_raw * 100.0))
                                        .on_hover_text("Couvre l'écart maximal au zéro + 25 % de marge. Remet le centre à zéro.")
                                        .clicked()
                                    {
                                        apply = Some(("Deadzone", rs.suggested_inner_raw, Some(Vec2::default()), -1.0));
                                    }
                                    if button(ui, &format!("Centre corrigé + deadzone {:.1} %", rs.suggested_inner_centered * 100.0))
                                        .on_hover_text("Décale le centre logiciel sur le repos mesuré : la deadzone n'a plus\nqu'à absorber le bruit, elle peut être plus petite.")
                                        .clicked()
                                    {
                                        apply = Some(("Centre et deadzone", rs.suggested_inner_centered, Some(rs.mean), -1.0));
                                    }
                                });
                            });
                            faint(ui, "La deadzone du jeu s'ajoute à celle d'EliteTune : réglez-la au minimum dans le jeu.");
                        }
                    }
                    DiagTest::Return => {
                        if rt.n == 0 {
                            faint(ui, "Pas encore de lâcher enregistré.");
                        } else {
                            section_label(ui, "Retours");
                            for q in self.ret.points() {
                                ui.label(
                                    egui::RichText::new(format!(
                                        "depuis {:4.0}°   x {:+6.2} %  y {:+6.2} %   |v| {:5.2} %",
                                        q.from_angle_deg,
                                        q.rest.x * 100.0,
                                        q.rest.y * 100.0,
                                        magnitude(q.rest) * 100.0
                                    ))
                                    .font(f_mono(sz::MONO))
                                    .color(p.amber),
                                );
                            }
                            ui.add_space(4.0);
                            row(ui, "Centre moyen X", &pctc(rt.mean.x), p.text);
                            row(ui, "Centre moyen Y", &pctc(rt.mean.y), p.text);
                            row(ui, "Pire retour", &pctc(rt.max_abs), p.text);
                            row(ui, "Dispersion", &pctc(rt.spread), p.text);
                            verdict(ui, rt.max_abs);
                            ui.add_space(8.0);
                            section_label(ui, "Suggestion");
                            ui.add_enabled_ui(!running && rt.n >= 3, |ui| {
                                if button(ui, &format!("Deadzone intérieure {:.1} %", rt.suggested_inner_raw * 100.0))
                                    .on_hover_text("Couvre tous les retours mesurés + 25 % de marge : le stick lâché ne\nproduit plus de mouvement. Remet le centre à zéro.")
                                    .clicked()
                                {
                                    apply = Some(("Deadzone", rt.suggested_inner_raw, Some(Vec2::default()), -1.0));
                                }
                            });
                            faint(
                                ui,
                                "Le retour au centre varie d'un lâcher à l'autre (frottement du mécanisme) : c'est ce test, plus que le repos, qui fixe la deadzone utile. Au moins 3 lâchers pour une suggestion.",
                            );
                        }
                    }
                    DiagTest::Circularity => {
                        if cs.filled == 0 {
                            faint(ui, "Pas encore de mesure.");
                        } else {
                            section_label(ui, "Contour");
                            row(ui, "Couverture", &format!("{:.0} %  ({} / {} secteurs de 5°)", cs.coverage * 100.0, cs.filled, CircularityAnalyzer::BINS), if cs.coverage >= 0.95 { p.green } else { p.amber });
                            row(ui, "Rayon moyen", &format!("{:.1} %", cs.mean_radius * 100.0), p.text);
                            row(ui, "Rayon min / max", &format!("{:.1} %  /  {:.1} %", cs.min_radius * 100.0, cs.max_radius * 100.0), p.text);
                            row(ui, "Erreur moyenne |r - 100 %|", &format!("{:.1} %", cs.mean_error * 100.0), if cs.mean_error < 0.05 { p.green } else { p.amber });
                            ui.add_space(6.0);
                            if cs.coverage < 0.95 {
                                faint(ui, "Continuez à tourner : certaines directions ne sont pas encore couvertes.");
                            }
                            if cs.max_radius > 1.05 {
                                faint(ui, "Rayon supérieur à 100 % : la plage XInput est carrée, les diagonales peuvent dépasser le cercle. Les gates Radial et Round Diagonal ramènent la sortie dans les limites.");
                            }
                            if cs.min_radius < 0.85 {
                                wrapped(
                                    ui,
                                    &format!(
                                        "Certaines directions n'ont pas atteint le bord (minimum {:.0} %) : continuez à tourner contre le bord. Pas de suggestion tant que le contour est incomplet.",
                                        cs.min_radius * 100.0
                                    ),
                                    p.amber,
                                );
                            } else if cs.min_radius < 0.99 && cs.coverage >= 0.95 {
                                let outer = (1.0 - cs.min_radius + 0.01).clamp(0.0, 0.5);
                                section_label(ui, "Suggestion");
                                ui.add_enabled_ui(!running, |ui| {
                                    if button(ui, &format!("Deadzone extérieure {:.1} %", outer * 100.0)).clicked() {
                                        apply = Some(("Deadzone extérieure", -1.0, None, outer));
                                    }
                                });
                                faint(ui, "Dans la direction la plus faible, le stick n'atteint pas 100 % : avec cette deadzone extérieure, la sortie atteint 100 % dans toutes les directions (gates Radial et Round Diagonal).");
                            }
                        }
                    }
                    DiagTest::Resolution => {
                        let (ax, ay) = (self.res.x(), self.res.y());
                        section_label(ui, "Par axe");
                        let axis = |ui: &mut Ui, name: &str, a: &AxisResolution| {
                            let v = if a.step > 0 { format!("{:6} valeurs   pas {}   ~{:.1} bits", a.distinct, a.step, a.bits) } else { format!("{:6} valeurs   (balayez davantage)", a.distinct) };
                            kv_row(ui, name, &v, if a.step > 0 { p.text } else { p.text_faint }, true, kw);
                        };
                        axis(ui, "Axe X", &ax);
                        axis(ui, "Axe Y", &ay);
                        ui.add_space(6.0);
                        faint(
                            ui,
                            "XInput rapporte des valeurs sur 16 bits. Un pas de 1 ne prouve pas 16 bits réels : le bruit du capteur remplit aussi les valeurs intermédiaires. \
                             Un pas supérieur à 1 révèle une quantification (par exemple 256 → 8 bits). Les butées (±32767) sont exclues du calcul.",
                        );
                    }
                }
                if let Some((what, inner, center, outer)) = apply {
                    self.diag_apply(what, inner, center, outer);
                }
                if !self.diag_msg.is_empty() && now - self.diag_msg_t < 6.0 {
                    ui.add_space(6.0);
                    wrapped(ui, &self.diag_msg.clone(), p.green);
                }
            });
        });
    }
}
