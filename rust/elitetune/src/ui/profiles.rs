//! Page « Profils & comparateur ».

use egui::{vec2, Ui};
use egui_plot::{Corner, Legend, Line, Plot, PlotBounds, PlotPoints};
use et_core::engine::{process_stick, process_trigger_norm, Curve, EngineConfig, Gate, TriggerParams};
use et_core::profile::{safe_file_name, same_settings, to_json};
use et_core::{magnitude, Vec2};

use super::app::{default_stick, App};
use super::theme::{f_mono, f_semi, pal, sz};
use super::widgets::*;
use crate::runtime::log;
use crate::runtime::profile_store::{self, ProfileEntry};
use crate::sys::dialogs::{move_to_recycle_bin, profile_file_dialog};
use crate::sys::util::shell_open;

fn file_name(p: &std::path::Path) -> String {
    p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()
}

impl App {
    pub fn refresh_profiles(&mut self) {
        let sel = self.sel_idx.and_then(|i| self.profiles.get(i)).map(|e| e.path.clone());
        let cmp = self.cmp_idx.and_then(|i| self.profiles.get(i)).map(|e| e.path.clone());
        self.profiles = profile_store::list();
        self.profiles_loaded = true;
        self.sel_idx = sel.and_then(|s| self.profiles.iter().position(|e| e.path == s));
        self.cmp_idx = cmp.and_then(|s| self.profiles.iter().position(|e| e.path == s));
    }

    fn prof_msg(&mut self, m: String, col: egui::Color32) {
        if col == pal().red {
            log::warn(m.clone());
        } else {
            log::info(m.clone());
        }
        self.prof_msg = m;
        self.prof_msg_col = col;
        self.prof_msg_t = self.now_s();
    }

    fn load_into_working(&mut self, e: &ProfileEntry) {
        let en = self.engine.enabled; // charger un profil ne change pas « Traitement actif »
        self.engine = e.p.cfg;
        self.engine.enabled = en;
        self.name_buf = e.p.name.chars().take(63).collect();
        self.game_buf = e.p.game.chars().take(63).collect();
        self.notes_buf = e.p.notes.chars().take(511).collect();
        self.has_active = true;
        self.active_path = e.path.clone();
        self.active_saved = self.working_profile(); // reference = ce qui est maintenant affiche
        self.link_sticks = false; // un lien actif recopierait un stick sur l'autre a la prochaine retouche
        self.link_triggers = false;
        self.push_engine();
        let extra = if e.warnings.is_empty() { ".".to_string() } else { format!(" ({} correction(s), voir les logs).", e.warnings.len()) };
        self.prof_msg(format!("Profil « {} » chargé{extra}", e.p.name), pal().green);
        for w in &e.warnings {
            log::warn(format!("Profil {} : {w}", e.p.name));
        }
    }

    fn save_working_to(&mut self, file: &std::path::Path) -> bool {
        let p = self.working_profile();
        if let Err(err) = profile_store::save(file, &p) {
            self.prof_msg(err, pal().red);
            return false;
        }
        self.has_active = true;
        self.active_path = file.to_path_buf();
        self.active_saved = p.clone();
        self.session_dirty = true;
        self.refresh_profiles();
        self.sel_idx = self.profiles.iter().position(|e| e.path == file);
        self.prof_msg(format!("Profil « {} » enregistré : {}", p.name, file.display()), pal().green);
        true
    }

    fn import_profile(&mut self) {
        let Some(src) = profile_file_dialog(false, "") else { return };
        let mut e = profile_store::load(&src);
        if !e.ok {
            self.prof_msg(format!("Import refusé : {}", e.error), pal().red);
            return;
        }
        // Nom libre dans le dossier des profils : jamais d'ecrasement silencieux.
        let name = if e.p.name.is_empty() { src.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default() } else { e.p.name.clone() };
        let mut dst = profile_store::path_for(&name);
        let mut k = 2;
        while dst.exists() && k < 100 {
            dst = profile_store::path_for(&format!("{name} ({k})"));
            k += 1;
        }
        if dst.exists() {
            self.prof_msg("Import refusé : trop de profils de ce nom.".into(), pal().red);
            return;
        }
        if dst.file_stem() != profile_store::path_for(&name).file_stem() {
            e.p.name = dst.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        }
        match profile_store::save(&dst, &e.p) {
            Ok(()) => {
                self.refresh_profiles();
                self.sel_idx = self.profiles.iter().position(|x| x.path == dst);
                let extra = if e.warnings.is_empty() { String::new() } else { format!(" avec {} correction(s) (voir les logs)", e.warnings.len()) };
                self.prof_msg(format!("Importé « {} »{extra}. Pas encore chargé.", e.p.name), pal().green);
                for w in &e.warnings {
                    log::warn(format!("Import {} : {w}", e.p.name));
                }
            }
            Err(err) => self.prof_msg(err, pal().red),
        }
    }

    pub fn draw_profiles(&mut self, ui: &mut Ui) {
        if !self.profiles_loaded {
            self.refresh_profiles();
        }
        let p = pal();
        let gap = 12.0;
        let avail = vec2(ui.available_width(), self.avail_h(ui).max(560.0));
        let left_w = (avail.x * 0.34).clamp(280.0, 420.0);
        let n = self.profiles.len();

        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            // --- Liste ---
            card(ui, "Profils enregistrés", "", vec2(left_w, avail.y), |ui| {
                let btn_h = ui.spacing().interact_size.y * 3.4;
                let list_h = (ui.available_height() - btn_h).max(120.0);
                egui::Frame::new().fill(p.deep).stroke(egui::Stroke::new(1.0, p.border)).corner_radius(egui::CornerRadius::same(8)).inner_margin(egui::Margin::same(6)).show(ui, |ui| {
                    ui.set_width(ui.available_width());
                    ui.set_height(list_h - 14.0);
                    egui::ScrollArea::vertical().id_salt("plist").auto_shrink([false, false]).show(ui, |ui| {
                        if n == 0 {
                            ui.add_space((list_h * 0.35).max(8.0));
                            ui.vertical_centered(|ui| {
                                ui.label(egui::RichText::new("Aucun profil enregistré").font(f_semi(sz::CARD_TITLE)).color(p.text));
                                colored(ui, "Nommez les réglages en cours pour les enregistrer", p.text_dim);
                            });
                        }
                        let modified = self.working_modified();
                        for i in 0..n {
                            let e = &self.profiles[i];
                            let active = self.has_active && e.path == self.active_path;
                            let label = if e.ok { e.p.name.clone() } else { file_name(&e.path) };
                            let col = if !e.ok { p.red } else if active { p.green } else { p.text };
                            let mut txt = egui::text::LayoutJob::default();
                            txt.append(&label, 0.0, egui::TextFormat { font_id: super::theme::f_ui(sz::UI), color: col, ..Default::default() });
                            if e.ok && (!e.p.game.is_empty() || active) {
                                let extra = format!(
                                    "   {}{}{}",
                                    e.p.game,
                                    if !e.p.game.is_empty() && active { " · " } else { "" },
                                    if active { if modified { "chargé, modifié" } else { "chargé" } } else { "" }
                                );
                                txt.append(&extra, 0.0, egui::TextFormat { font_id: super::theme::f_ui(sz::UI - 1.0), color: p.text_faint, ..Default::default() });
                            }
                            let tip = if e.ok { format!("{}\nDouble-clic pour charger.", e.path.display()) } else { format!("Illisible : {}\n{}", e.error, e.path.display()) };
                            let ok = e.ok;
                            let r = ui.add_sized(vec2(ui.available_width(), 28.0), egui::Button::selectable(self.sel_idx == Some(i), txt)).on_hover_text(tip);
                            if r.clicked() {
                                self.sel_idx = Some(i);
                            }
                            if r.double_clicked() && ok {
                                self.pending_load = Some(i);
                            }
                        }
                    });
                });
                let sel_ok = self.sel_idx.is_some_and(|i| self.profiles.get(i).is_some_and(|e| e.ok));
                let sel = self.sel_idx.is_some_and(|i| i < n);
                ui.horizontal_wrapped(|ui| {
                    ui.add_enabled_ui(sel_ok, |ui| {
                        if button(ui, "Charger").clicked() {
                            self.pending_load = self.sel_idx;
                        }
                        if button(ui, "Comparer").clicked() {
                            self.cmp_idx = self.sel_idx;
                        }
                        if button(ui, "Exporter…").clicked() {
                            if let Some(e) = self.sel_idx.and_then(|i| self.profiles.get(i)).cloned() {
                                if let Some(dst) = profile_file_dialog(true, &file_name(&e.path)) {
                                    match profile_store::save(&dst, &e.p) {
                                        Ok(()) => self.prof_msg(format!("Exporté : {}", dst.display()), pal().green),
                                        Err(err) => self.prof_msg(err, pal().red),
                                    }
                                }
                            }
                        }
                    });
                    ui.add_enabled_ui(sel, |ui| {
                        if button(ui, "Supprimer").clicked() {
                            self.pending_delete = self.sel_idx;
                        }
                    });
                });
                ui.horizontal_wrapped(|ui| {
                    if button(ui, "Importer…").clicked() {
                        self.import_profile();
                    }
                    if button(ui, "Ouvrir le dossier").clicked() {
                        shell_open(profile_store::dir());
                    }
                    if button(ui, "Actualiser").clicked() {
                        self.refresh_profiles();
                    }
                });
                faint(ui, "Fichiers JSON lisibles et modifiables à la main");
            });

            // --- Profil en cours + comparateur ---
            ui.vertical(|ui| {
                let w = ui.available_width();
                card(ui, "Réglages en cours", "", vec2(w, 0.0), |ui| {
                    let lw = 84.0;
                    let field = |ui: &mut Ui, label: &str, buf: &mut String, hint: &str, multi: bool, limit: usize| -> bool {
                        ui.horizontal_top(|ui| {
                            let (r, _) = ui.allocate_exact_size(vec2(lw, ui.spacing().interact_size.y), egui::Sense::hover());
                            ui.painter().text(egui::pos2(r.left(), r.center().y), egui::Align2::LEFT_CENTER, label, super::theme::f_ui(sz::UI), pal().text_strong);
                            let te = if multi { egui::TextEdit::multiline(buf).desired_rows(3) } else { egui::TextEdit::singleline(buf) };
                            ui.add(te.hint_text(hint).desired_width(f32::INFINITY).char_limit(limit)).changed()
                        })
                        .inner
                    };
                    let mut dirty = false;
                    dirty |= field(ui, "Nom", &mut self.name_buf, "Ex. Warzone précis", false, 63);
                    dirty |= field(ui, "Jeu", &mut self.game_buf, "Facultatif", false, 63);
                    dirty |= field(ui, "Notes", &mut self.notes_buf, "", true, 511);
                    if dirty {
                        self.session_dirty = true;
                    }
                    let modified = self.working_modified();
                    let (scol, status) = if !self.has_active {
                        (p.text_faint, "Non enregistrés dans un profil, conservés automatiquement d'une session à l'autre".to_string())
                    } else if modified {
                        (p.amber, format!("Modifiés depuis le chargement de « {} »", self.active_saved.name))
                    } else {
                        (p.text_dim, format!("Identiques au profil « {} »", self.active_saved.name))
                    };
                    wrapped(ui, &status, scol);
                    let named = !self.name_buf.trim().is_empty() && (safe_file_name(&self.name_buf) != "profil" || self.name_buf == "profil");
                    ui.horizontal_wrapped(|ui| {
                        let r = ui.add_enabled_ui(named, |ui| primary_button(ui, "Enregistrer")).inner;
                        if r.clicked() {
                            let dst = profile_store::path_for(&self.name_buf);
                            // Fichier existant qui n'est pas le profil charge : on demande avant d'ecraser.
                            if dst.exists() && !(self.has_active && dst == self.active_path) {
                                self.pending_overwrite = Some(dst);
                            } else {
                                self.save_working_to(&dst);
                            }
                        }
                        if !named {
                            r.on_disabled_hover_text("Donnez d'abord un nom au profil.");
                        }
                        let r = ui.add_enabled_ui(modified, |ui| button(ui, "Annuler les modifications")).inner;
                        if r.clicked() {
                            let e = ProfileEntry { ok: true, path: self.active_path.clone(), p: self.active_saved.clone(), ..Default::default() };
                            self.load_into_working(&e);
                        }
                        if button(ui, "Nouveau (valeurs par défaut)").clicked() {
                            self.engine.left = default_stick();
                            self.engine.right = default_stick();
                            self.engine.lt = TriggerParams::default();
                            self.engine.rt = TriggerParams::default();
                            self.name_buf.clear();
                            self.game_buf.clear();
                            self.notes_buf.clear();
                            self.has_active = false;
                            self.push_engine();
                            self.prof_msg("Réglages remis aux valeurs par défaut (aucun profil chargé).".into(), pal().green);
                        }
                        if button(ui, "Copier le JSON").clicked() {
                            ui.ctx().copy_text(to_json(&self.working_profile()));
                            self.prof_msg("JSON des réglages en cours copié dans le presse-papiers.".into(), pal().green);
                        }
                    });
                    if !self.prof_msg.is_empty() && self.now_s() - self.prof_msg_t < 8.0 {
                        wrapped(ui, &self.prof_msg.clone(), self.prof_msg_col);
                    }
                    faint(ui, "Un profil ne contient que des réglages logiciels EliteTune : rien n'est écrit dans la manette. Charger un profil ne change ni « Traitement actif » ni la sortie virtuelle.");
                });
                ui.add_space(gap - ui.spacing().item_spacing.y);
                let h = self.avail_h(ui).max(300.0);
                self.draw_comparator(ui, vec2(w, h));
            });
        });

        self.profile_modals(ui.ctx());
    }

    fn profile_modals(&mut self, ctx: &egui::Context) {
        let n = self.profiles.len();
        // Charger : confirmation seulement si des reglages non enregistres seraient remplaces.
        if let Some(i) = self.pending_load {
            if i >= n || !self.profiles[i].ok {
                self.pending_load = None;
            } else {
                let needs = self.working_modified() || (!self.has_active && !same_settings(&self.engine, &self.profiles[i].p.cfg));
                if !needs {
                    let e = self.profiles[i].clone();
                    self.load_into_working(&e);
                    self.pending_load = None;
                } else {
                    let name = self.profiles[i].p.name.clone();
                    let mut close = false;
                    let mut load = false;
                    egui::Modal::new(egui::Id::unique("modal_load")).show(ctx, |ui| {
                        ui.label(egui::RichText::new("Charger le profil ?").font(f_semi(sz::CARD_TITLE)));
                        ui.label(format!("Les réglages en cours, non enregistrés, seront remplacés par « {name} »."));
                        ui.horizontal(|ui| {
                            if primary_button(ui, "Charger").clicked() {
                                load = true;
                            }
                            if button(ui, "Annuler").clicked() {
                                close = true;
                            }
                        });
                    });
                    if load {
                        let e = self.profiles[i].clone();
                        self.load_into_working(&e);
                    }
                    if load || close {
                        self.pending_load = None;
                    }
                }
            }
        }
        if let Some(dst) = self.pending_overwrite.clone() {
            let (mut close, mut save) = (false, false);
            egui::Modal::new(egui::Id::unique("modal_overwrite")).show(ctx, |ui| {
                ui.label(egui::RichText::new("Remplacer le profil ?").font(f_semi(sz::CARD_TITLE)));
                ui.label(format!("Un profil existe déjà sous ce nom :\n{}", dst.display()));
                ui.horizontal(|ui| {
                    if primary_button(ui, "Remplacer").clicked() {
                        save = true;
                    }
                    if button(ui, "Annuler").clicked() {
                        close = true;
                    }
                });
            });
            if save {
                self.save_working_to(&dst);
            }
            if save || close {
                self.pending_overwrite = None;
            }
        }
        if let Some(i) = self.pending_delete {
            if i >= n {
                self.pending_delete = None;
                return;
            }
            let path = self.profiles[i].path.clone();
            let (mut close, mut del) = (false, false);
            egui::Modal::new(egui::Id::unique("modal_delete")).show(ctx, |ui| {
                ui.label(egui::RichText::new("Supprimer le profil ?").font(f_semi(sz::CARD_TITLE)));
                ui.label(format!("Mettre à la corbeille « {} » ?\nRécupérable depuis la corbeille Windows.", file_name(&path)));
                ui.horizontal(|ui| {
                    if danger_button(ui, "Mettre à la corbeille", false).clicked() {
                        del = true;
                    }
                    if button(ui, "Annuler").clicked() {
                        close = true;
                    }
                });
            });
            if del {
                match move_to_recycle_bin(&path) {
                    Ok(()) => {
                        if self.has_active && path == self.active_path {
                            self.has_active = false; // reglages en cours conserves
                        }
                        self.prof_msg("Profil mis à la corbeille.".into(), pal().green);
                        self.refresh_profiles();
                    }
                    Err(e) => self.prof_msg(e, pal().red),
                }
            }
            if del || close {
                self.pending_delete = None;
            }
        }
    }

    fn draw_comparator(&mut self, ui: &mut Ui, size: egui::Vec2) {
        let p = pal();
        let n = self.profiles.len();
        if self.cmp_idx.is_some_and(|i| i >= n || !self.profiles[i].ok) {
            self.cmp_idx = None;
        }
        card(ui, "Comparateur", "", size, |ui| {
            ui.horizontal_wrapped(|ui| {
                colored(ui, "En cours", p.green);
                ui.label("vs");
                let preview = self.cmp_idx.map(|i| self.profiles[i].p.name.clone()).unwrap_or_else(|| "Valeurs par défaut".into());
                egui::ComboBox::from_id_salt("cmp_combo")
                    .width(220.0)
                    .selected_text(egui::RichText::new(preview).color(p.text))
                    .show_ui(ui, |ui| {
                        if ui.selectable_label(self.cmp_idx.is_none(), "Valeurs par défaut").clicked() {
                            self.cmp_idx = None;
                        }
                        for i in 0..n {
                            if !self.profiles[i].ok {
                                continue;
                            }
                            if ui.selectable_label(self.cmp_idx == Some(i), self.profiles[i].p.name.clone()).clicked() {
                                self.cmp_idx = Some(i);
                            }
                        }
                    });
                ui.add_space(10.0);
                for (i, name) in ["Stick gauche", "Stick droit", "LT", "RT"].iter().enumerate() {
                    if chip(ui, name, self.cmp_channel == i).clicked() {
                        self.cmp_channel = i;
                    }
                }
                if self.cmp_channel < 2 {
                    ui.add_space(10.0);
                    chip_check(ui, "Diagonale (45°)", &mut self.cmp_diag);
                }
            });
            let b = match self.cmp_idx {
                Some(i) => self.profiles[i].p.cfg,
                None => EngineConfig { left: default_stick(), right: default_stick(), ..Default::default() },
            };
            let a = self.engine;
            let stick = self.cmp_channel < 2;
            let ang: f32 = if self.cmp_diag { std::f32::consts::FRAC_PI_4 } else { 0.0 };
            let (mut ya, mut yb) = (Vec::with_capacity(101), Vec::with_capacity(101));
            for i in 0..=100 {
                let r = i as f32 / 100.0;
                let (va, vb) = if stick {
                    let (pa, pb) = if self.cmp_channel == 0 { (&a.left, &b.left) } else { (&a.right, &b.right) };
                    let inp = Vec2::new(r * ang.cos(), r * ang.sin());
                    (magnitude(process_stick(inp, pa)), magnitude(process_stick(inp, pb)))
                } else {
                    let (pa, pb) = if self.cmp_channel == 2 { (&a.lt, &b.lt) } else { (&a.rt, &b.rt) };
                    (process_trigger_norm(r, pa), process_trigger_norm(r, pb))
                };
                ya.push([r as f64, va as f64]);
                yb.push([r as f64, vb as f64]);
            }
            let rest = ui.available_size();
            let table_w = 360.0f32.min(rest.x * 0.45);
            let plot_h = (rest.y - 26.0).max(150.0);
            let bname = self.cmp_idx.map(|i| self.profiles[i].p.name.clone()).unwrap_or_else(|| "Par défaut".into());
            ui.horizontal_top(|ui| {
                Plot::new("cmp_plot")
                    .width(rest.x - table_w - 12.0)
                    .height(plot_h)
                    .legend(Legend::default().position(Corner::LeftTop))
                    .allow_drag(false)
                    .allow_zoom(false)
                    .allow_scroll(false)
                    .allow_boxed_zoom(false)
                    .allow_double_click_reset(false)
                    .x_axis_label(if stick { "entrée brute |v|" } else { "course brute" })
                    .y_axis_label("sortie")
                    .show(ui, |pu| {
                        // En diagonale, Square et Round Diagonal sortent jusqu'a sqrt(2) (coin de la plage XInput).
                        pu.set_plot_bounds(PlotBounds::from_min_max([-0.02, -0.02], [1.02, if stick && self.cmp_diag { 1.48 } else { 1.08 }]));
                        pu.line(Line::new("", PlotPoints::new(vec![[0.0, 0.0], [1.0, 1.0]])).color(p.text_faint).width(1.0));
                        pu.line(Line::new(bname.clone(), PlotPoints::new(yb)).color(p.text_faint).width(2.0));
                        pu.line(Line::new("En cours", PlotPoints::new(ya)).color(p.green).width(2.0));
                    });
                ui.vertical(|ui| {
                    ui.set_width(table_w);
                    let pct = |f: f32| format!("{:.1} %", f * 100.0);
                    let curve = |c: &Curve| if c.is_identity() { "linéaire".to_string() } else { format!("{} pts · C(0,5)={:.2}", c.count, c.eval(0.5)) };
                    egui::Grid::new("cmp_grid").striped(true).num_columns(3).spacing(vec2(10.0, 6.0)).show(ui, |ui| {
                        for h in ["Réglage", "En cours", "Comparé"] {
                            ui.label(egui::RichText::new(h).font(f_semi(sz::UI - 1.0)).color(p.text_dim));
                        }
                        ui.end_row();
                        let mut row = |ui: &mut Ui, k: &str, va: String, vb: String| {
                            ui.label(egui::RichText::new(k).color(p.text_dim));
                            let col = if va != vb { p.text } else { p.text_faint };
                            ui.label(egui::RichText::new(va).font(f_mono(sz::MONO)).color(col));
                            ui.label(egui::RichText::new(vb).font(f_mono(sz::MONO)).color(col));
                            ui.end_row();
                        };
                        if stick {
                            let (pa, pb) = if self.cmp_channel == 0 { (&a.left, &b.left) } else { (&a.right, &b.right) };
                            let gs = |g: Gate| if g == Gate::RoundDiagonal { "Round Diag.".to_string() } else { g.name().to_string() };
                            row(ui, "Gate", gs(pa.gate), gs(pb.gate));
                            row(ui, "Intérieure", pct(pa.inner), pct(pb.inner));
                            row(ui, "Extérieure", pct(pa.outer), pct(pb.outer));
                            row(ui, "Anti-deadzone", pct(pa.anti_deadzone), pct(pb.anti_deadzone));
                            row(ui, "Centre X", pct(pa.center.x), pct(pb.center.x));
                            row(ui, "Centre Y", pct(pa.center.y), pct(pb.center.y));
                            row(ui, "Courbe", curve(&pa.curve), curve(&pb.curve));
                        } else {
                            let (pa, pb) = if self.cmp_channel == 2 { (&a.lt, &b.lt) } else { (&a.rt, &b.rt) };
                            row(ui, "Début ignoré", pct(pa.inner), pct(pb.inner));
                            row(ui, "Fin à 100 %", pct(pa.outer), pct(pb.outer));
                            row(ui, "Anti-deadzone", pct(pa.anti_deadzone), pct(pb.anti_deadzone));
                            row(ui, "Courbe", curve(&pa.curve), curve(&pb.curve));
                        }
                    });
                });
            });
            faint(ui, if stick { "Amplitude de sortie le long de l'axe X (ou de la diagonale), centre corrigé inclus" } else { "Sortie en fonction de la course rapportée par la manette" });
        });
    }
}
