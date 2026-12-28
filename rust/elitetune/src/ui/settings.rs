//! Page « Paramètres & logs » : apparence, source, boucle temps reel, sortie virtuelle, peripheriques,
//! mises a jour et journal.

use egui::{vec2, Ui};
use et_core::device::{battery_level_name, find_descriptor};

use super::app::{App, VERSION};
use super::theme::{f_mono, f_semi, pal, sz, ThemeId};
use super::widgets::*;
use crate::runtime::log::{self, LogLevel};
use crate::runtime::output::{guard_path, OutputState, OutputStatus};
use crate::runtime::poller::PollerStatus;
use crate::runtime::updater::UpdateState;
use crate::sys::util::{app_data_dir, shell_open};

impl App {
    fn draw_appearance_card(&mut self, ui: &mut Ui) {
        let p = pal();
        card(ui, "Apparence", "INTERFACE", vec2(0.0, 0.0), |ui| {
            let col_w = ui.available_width() * 0.5;
            ui.horizontal_top(|ui| {
                ui.vertical(|ui| {
                    ui.set_width(col_w - 10.0);
                    overline(ui, "THÈME", p.text_faint);
                    ui.horizontal_wrapped(|ui| {
                        for t in ThemeId::ALL {
                            let tip = match t {
                                ThemeId::Dark => "Gris sombres, accent vert citron. Par défaut.",
                                ThemeId::Black => "Fond noir pur : écrans OLED, pièce sombre.",
                                ThemeId::Light => "Fond clair, accents assombris pour rester lisibles.",
                                ThemeId::System => "Suit le mode clair / sombre des applications Windows.",
                            };
                            if chip(ui, t.name(), self.theme == t).on_hover_text(tip).clicked() && self.theme != t {
                                self.theme = t;
                                self.mark_visual_dirty();
                                log::info(format!("Apparence : thème {}.", t.name()));
                            }
                        }
                    });
                    faint(
                        ui,
                        if self.theme == ThemeId::System {
                            if p.light { "Système : Windows est en mode clair." } else { "Système : Windows est en mode sombre." }
                        } else {
                            "Appliqué immédiatement, conservé d'une session à l'autre."
                        },
                    );
                });
                ui.vertical(|ui| {
                    overline(ui, "TAILLE DE L'INTERFACE", p.text_faint);
                    ui.horizontal_wrapped(|ui| {
                        for s in [90, 100, 110, 125, 150] {
                            if chip(ui, &format!("{s} %"), self.ui_scale_pct == s).clicked() && self.ui_scale_pct != s {
                                self.ui_scale_pct = s;
                                self.mark_visual_dirty();
                                log::info(format!("Apparence : taille de l'interface {s} %."));
                            }
                        }
                    });
                    let dpi = ui.ctx().native_pixels_per_point().unwrap_or(1.0);
                    faint(ui, &format!("Échelle Windows de cet écran : {:.0} % · rendu final : {:.0} %.", dpi * 100.0, dpi * self.ui_scale_pct as f32));
                });
            });
        });
    }

    pub fn draw_settings(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let gap = 12.0;
        let half = (ui.available_width() - gap) * 0.5;
        let kw = 190.0;
        self.draw_appearance_card(ui);
        ui.add_space(gap - ui.spacing().item_spacing.y);

        ui.horizontal_top(|ui| {
            ui.spacing_mut().item_spacing.x = gap;
            // Source d'entree.
            card(ui, "Source d'entrée", "XINPUT", vec2(half, 0.0), |ui| {
                let d = &st.device;
                kv_row(ui, "Backend", if d.backend.is_empty() { "XInput 1.4" } else { &d.backend }, p.text, true, kw);
                kv_row(ui, "État", if st.connected { "connectée" } else { "aucune manette" }, if st.connected { p.green } else { p.text_dim }, false, kw);
                kv_row(ui, "Slot XInput", &if st.connected { d.slot.to_string() } else { "-".into() }, p.text, true, kw);
                if d.vid_pid_known {
                    kv_row(ui, "VID:PID", &format!("{:04X}:{:04X}  (v{:04X})", d.vid, d.pid, d.product_version), p.text, true, kw);
                } else {
                    kv_row(ui, "VID:PID", "inconnus", p.amber, true, kw);
                }
                let (md, via_pnp) = self.current_desc(st);
                kv_row(ui, "Modèle", md.map_or("non répertorié", |m| m.name), if md.is_some_and(|m| m.is_elite2) { p.green } else { p.amber }, false, kw);
                if via_pnp {
                    kv_row(ui, "Modèle déduit de", "liste PnP (XInput donne un identifiant générique)", p.text_dim, false, kw);
                }
                let t = self.current_transport(st);
                kv_row(ui, "Transport", if st.connected && t != et_core::device::Transport::Unknown { t.name() } else { "?" }, p.text, true, kw);
                if st.connected && self.battery.ok {
                    let b = self.battery;
                    let txt = format!("{}{}{}", b.kind.name(), if b.level >= 0 { " · " } else { "" }, if b.level >= 0 { battery_level_name(b.level) } else { "" });
                    kv_row(ui, "Batterie (XInput)", &txt, if b.level == 0 { p.red } else if b.level == 1 { p.amber } else { p.text }, false, kw);
                }
                kv_row(ui, "Identification", if d.id_method.is_empty() { "-" } else { &d.id_method }, p.text_dim, false, kw);
                if let Some(m) = md {
                    kv_row(ui, "PID validé sur matériel", if m.verified { "oui" } else { "non (à confirmer sur la manette)" }, if m.verified { p.green } else { p.amber }, false, kw);
                }
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    let r = button(ui, "Copier le rapport de diagnostic").on_hover_text(
                        "Copie dans le presse-papiers les identifiants de la manette, la mesure du taux de rapport\net la liste des périphériques Xbox. À coller dans un message pour signaler un problème.\nAucune donnée personnelle (ni nom d'utilisateur, ni chemin de dossier).",
                    );
                    if r.clicked() {
                        ui.ctx().copy_text(self.diagnostic_report(st));
                        self.diag_copied_t = self.now_s();
                    }
                    if self.now_s() - self.diag_copied_t < 3.0 {
                        colored(ui, "Copié.", p.green);
                    }
                });
            });
            // Boucle temps reel.
            card(ui, "Boucle temps réel", "WINDOWS", vec2(ui.available_width(), 0.0), |ui| {
                let q = &st.poll;
                kv_row(ui, "Cible", "1000 Hz", p.text, true, kw);
                kv_row(ui, "Mesurée", &format!("{:.0} Hz", q.loop_hz), if q.loop_hz > 900.0 { p.green } else { p.amber }, true, kw);
                kv_row(ui, "Pire écart (250 ms)", &format!("{:.2} ms", q.max_gap_ms), if q.max_gap_ms > 4.0 { p.amber } else { p.text }, true, kw);
                kv_row(ui, "Coût d'une lecture", &format!("{:.1} µs", q.avg_read_us), p.text, true, kw);
                kv_row(ui, "MMCSS « Games »", if q.mmcss { "actif" } else { "indisponible" }, if q.mmcss { p.green } else { p.amber }, false, kw);
                kv_row(ui, "Timer haute résolution", if q.high_res_timer { "oui" } else { "non" }, if q.high_res_timer { p.green } else { p.amber }, false, kw);
                kv_row(ui, "Échantillons perdus", &q.dropped.to_string(), if q.dropped > 0 { p.amber } else { p.text }, true, kw);
            });
        });

        ui.add_space(gap - ui.spacing().item_spacing.y);
        let os = self.output.status();
        card(ui, "Sortie virtuelle & masquage", "", vec2(0.0, 0.0), |ui| self.draw_output_details(ui, &os, kw));

        ui.add_space(gap - ui.spacing().item_spacing.y);
        card(ui, "Périphériques Xbox", "SETUPAPI · LECTURE SEULE", vec2(0.0, 0.0), |ui| {
            let devs = self.pnp.devices();
            ui.horizontal(|ui| {
                if button(ui, "Rescanner").clicked() {
                    self.pnp.request_rescan();
                }
                colored(ui, &format!("{} noeud(s)", devs.len()), p.text_faint);
            });
            if !devs.is_empty() {
                egui::Grid::new("pnp_grid").striped(true).num_columns(4).spacing(vec2(14.0, 6.0)).show(ui, |ui| {
                    for h in ["Nom", "VID:PID", "Pilote", "Instance"] {
                        ui.label(egui::RichText::new(h).font(f_semi(sz::UI - 1.0)).color(p.text_dim));
                    }
                    ui.end_row();
                    for d in &devs {
                        ui.label(if d.name.is_empty() { "(sans nom)" } else { &d.name });
                        ui.label(egui::RichText::new(format!("{:04X}:{:04X}", d.vid, d.pid)).font(f_mono(sz::MONO)));
                        ui.label(egui::RichText::new(if d.service.is_empty() { "-" } else { &d.service }).font(f_mono(sz::MONO)));
                        ui.label(egui::RichText::new(&d.instance_id).font(f_mono(sz::MONO - 1.0)).color(p.text_dim));
                        ui.end_row();
                    }
                });
            }
        });

        ui.add_space(gap - ui.spacing().item_spacing.y);
        self.draw_update_card(ui);

        ui.add_space(gap - ui.spacing().item_spacing.y);
        card(ui, "Journal système", "", vec2(0.0, 0.0), |ui| {
            ui.horizontal(|ui| {
                if button(ui, "Exporter les logs").clicked() {
                    self.last_export = match log::export_to_dir(&app_data_dir().join("logs")) {
                        Some(path) => format!("Exporté : {}", path.display()),
                        None => "Échec de l'export.".into(),
                    };
                }
                if !self.last_export.is_empty() {
                    colored(ui, &self.last_export, p.text_faint);
                }
            });
            egui::Frame::new().fill(p.deep).stroke(egui::Stroke::new(1.0, p.border)).corner_radius(egui::CornerRadius::same(8)).inner_margin(egui::Margin::same(8)).show(ui, |ui| {
                ui.set_width(ui.available_width());
                egui::ScrollArea::vertical().id_salt("log_scroll").max_height(220.0).auto_shrink([false, false]).stick_to_bottom(true).show(ui, |ui| {
                    for e in log::snapshot() {
                        let col = match e.level {
                            LogLevel::Error => p.red,
                            LogLevel::Warn => p.amber,
                            LogLevel::Info => p.text_dim,
                        };
                        ui.label(egui::RichText::new(format!("[{:9.3}] {:<5} {}", e.t, e.level.name(), e.msg)).font(f_mono(sz::MONO - 1.0)).color(col));
                    }
                });
            });
        });
    }

    fn draw_output_details(&mut self, ui: &mut Ui, os: &OutputStatus, kw: f32) {
        let p = pal();
        let guard = guard_path().exists();
        let state_col = match os.state {
            OutputState::Active => p.green,
            OutputState::Error => p.red,
            _ => p.text_dim,
        };
        kv_row(ui, "État", os.state.name(), state_col, false, kw);
        kv_row(ui, "ViGEmBus", if os.vigem_installed { "installé (pilote signé, projet archivé)" } else { "absent" }, if os.vigem_installed { p.text } else { p.amber }, false, kw);
        kv_row(ui, "HidHide", if os.hidhide_installed { &os.hidhide_path } else { "absent" }, if os.hidhide_installed { p.text } else { p.amber }, true, kw);
        kv_row(ui, "Droits administrateur", if os.elevated { "oui" } else { "non" }, p.text, false, kw);
        kv_row(ui, "Garde-fou", if guard { "EliteTuneGuard.exe présent" } else { "absent : pas de restauration après plantage" }, if guard { p.green } else { p.red }, false, kw);
        kv_row(ui, "Slot XInput virtuel", &if os.virtual_slot >= 0 { os.virtual_slot.to_string() } else { "-".into() }, p.text, true, kw);
        kv_row(ui, "Masquage HidHide", if os.cloak_active { "actif (posé par EliteTune)" } else { "inactif" }, if os.cloak_active { p.green } else { p.text_dim }, false, kw);
        if !os.hidden_by_us.is_empty() {
            section_label(ui, "PÉRIPHÉRIQUES MASQUÉS PAR ELITETUNE (retirés à la désactivation)");
            for d in &os.hidden_by_us {
                ui.label(egui::RichText::new(d).font(f_mono(sz::MONO - 1.0)));
            }
        }
        if os.probe_valid {
            section_label(ui, "CE QUE VOIT UN JEU (sonde : processus non autorisé dans HidHide)");
            if os.probe.is_empty() {
                colored(ui, "aucune manette XInput", p.text_faint);
            }
            for q in &os.probe {
                let d = if q.vid_pid_known { find_descriptor(q.vid, q.pid) } else { None };
                let what = if q.slot == os.virtual_slot { "manette virtuelle EliteTune" } else { d.map_or("?", |x| x.name) };
                ui.label(egui::RichText::new(format!("slot {}  {:04X}:{:04X}  {what}", q.slot, q.vid, q.pid)).font(f_mono(sz::MONO)));
            }
        }
        ui.add_space(4.0);
        ui.horizontal_wrapped(|ui| {
            if button(ui, "Restaurer HidHide (état résiduel)").clicked() {
                self.output.request_restore_hidhide();
            }
            colored(ui, "Ne retire que ce qu'EliteTune a ajouté.", p.text_faint);
        });
        faint(ui, "Risque anti-cheat non nul (Ricochet, BattlEye) : pilotes publics et signés, aucune injection dans les jeux, mais rien ne garantit qu'une manette virtuelle ne soit pas signalée.");
    }

    fn draw_update_card(&mut self, ui: &mut Ui) {
        let p = pal();
        let us = self.updater.status();
        let configured = us.state != UpdateState::NotConfigured;
        let busy = self.updater.busy() || matches!(us.state, UpdateState::Checking | UpdateState::Downloading);
        card(ui, "Mises à jour", "GITHUB RELEASES", vec2(0.0, 0.0), |ui| {
            let kw = 180.0;
            kv_row(ui, "Version installée", VERSION, p.text, true, kw);
            let src = if configured { format!("github.com/{}", self.updater.repo()) } else { "non configurée".into() };
            kv_row(ui, "Source", &src, if configured { p.text } else { p.amber }, false, kw);
            if us.release.tag.is_empty() {
                kv_row(ui, "Dernière version publiée", if us.checked_once { "-" } else { "non vérifiée" }, p.text_dim, false, kw);
            } else {
                kv_row(ui, "Dernière version publiée", &us.release.version.to_string(), p.text, true, kw);
            }
            ui.add_space(4.0);
            ui.add_enabled_ui(configured, |ui| {
                ui.horizontal(|ui| {
                    if chip_check(ui, "Vérifier au démarrage", &mut self.check_updates)
                        .on_hover_text("Une requête vers api.github.com à chaque lancement (rien d'autre n'est envoyé).\nRien n'est téléchargé ni installé sans votre clic.")
                        .changed()
                    {
                        self.session_dirty = true;
                    }
                    ui.add_enabled_ui(!busy, |ui| {
                        if button(ui, if us.state == UpdateState::Checking { "Recherche…" } else { "Rechercher une mise à jour" }).clicked() {
                            self.updater.check_async();
                        }
                    });
                });
            });
            match us.state {
                UpdateState::NotConfigured => {
                    wrapped(ui, "Cette version a été compilée sans dépôt de mise à jour : la vérification est désactivée (variable ET_UPDATE_REPO).", p.text_dim);
                }
                UpdateState::Idle | UpdateState::Checking => {}
                UpdateState::UpToDate => {
                    colored(ui, "EliteTune est à jour.", p.green);
                }
                UpdateState::Error => {
                    wrapped(ui, &us.message, p.red);
                }
                UpdateState::Available | UpdateState::Downloading | UpdateState::Ready => {
                    ui.add_space(2.0);
                    ui.label(egui::RichText::new(format!("Version {} disponible", us.release.version)).font(f_semi(sz::CARD_TITLE)).color(p.green));
                    colored(ui, &format!("{} · {:.1} Mo", us.release.asset_name, us.release.asset_size as f64 / 1048576.0), p.text_dim);
                    if !us.release.notes.is_empty() {
                        egui::Frame::new().fill(p.deep).stroke(egui::Stroke::new(1.0, p.border)).corner_radius(egui::CornerRadius::same(8)).inner_margin(egui::Margin::symmetric(10, 8)).show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            egui::ScrollArea::vertical().id_salt("notes").max_height(160.0).show(ui, |ui| {
                                ui.add(egui::Label::new(&us.release.notes).wrap_mode(egui::TextWrapMode::Wrap));
                            });
                        });
                    }
                    let os = self.output.status();
                    let out_busy = !matches!(os.state, OutputState::Off | OutputState::Error);
                    match us.state {
                        UpdateState::Available => {
                            ui.horizontal(|ui| {
                                if primary_button(ui, "Télécharger").clicked() {
                                    self.updater.download_async();
                                }
                                if !us.release.page_url.is_empty() && button(ui, "Voir la publication").clicked() {
                                    shell_open(&us.release.page_url);
                                }
                            });
                            if !us.message.is_empty() {
                                wrapped(ui, &us.message, p.amber);
                            }
                        }
                        UpdateState::Downloading => {
                            let t = if us.total > 0 { us.received as f32 / us.total as f32 } else { 0.0 };
                            ui.add(egui::ProgressBar::new(t).text(format!("{:.1} / {:.1} Mo", us.received as f64 / 1048576.0, us.total as f64 / 1048576.0)));
                        }
                        _ => {
                            colored(ui, "Téléchargée, taille et empreinte SHA-256 vérifiées.", p.green);
                            let r = ui.add_enabled_ui(!out_busy, |ui| primary_button(ui, "Installer et redémarrer")).inner;
                            if r.clicked() {
                                self.exit.lock().unwrap().installer = Some(us.installer.clone());
                                self.request_close(ui.ctx());
                            }
                            if out_busy {
                                wrapped(ui, "Désactivez d'abord la sortie virtuelle (BYPASS) : pas de mise à jour en jeu.", p.amber);
                            }
                            wrapped(
                                ui,
                                "EliteTune se ferme (HidHide restauré), l'installeur s'ouvre avec sa barre de progression, puis EliteTune se relance. \
                                 Installé pour tous les utilisateurs : Windows demande une confirmation. Profils et pilotes ne sont pas touchés.",
                                p.text_dim,
                            );
                        }
                    }
                }
            }
            ui.add_space(2.0);
            faint(ui, "Installeur non signé : son empreinte est comparée à celle publiée sur GitHub. Cela protège d'un fichier abîmé ou modifié en chemin, pas d'un dépôt GitHub compromis.");
        });
    }

    /// Rapport texte (presse-papiers) : identifiants, mesure du taux de rapport, peripheriques Xbox.
    /// Aucune donnee personnelle.
    pub fn diagnostic_report(&self, st: &PollerStatus) -> String {
        let mut o = format!("EliteTune {VERSION} (Rust) - rapport de diagnostic\n");
        o += &format!("Manette XInput : {}\n", if st.connected { "connectee" } else { "aucune" });
        if st.connected {
            let d = &st.device;
            o += &format!(
                "  slot {}, VID:PID {}{:04X}:{:04X} v{:04X}, identification : {}\n",
                d.slot,
                if d.vid_pid_known { "" } else { "(inconnus) " },
                d.vid,
                d.pid,
                d.product_version,
                d.id_method
            );
            let (md, via) = self.current_desc(st);
            o += &format!(
                "  modele : {}{}, transport : {}\n",
                md.map_or("non repertorie", |m| m.name),
                if via { " (deduit des noeuds PnP)" } else { "" },
                self.current_transport(st).name()
            );
            if self.battery.ok {
                o += &format!("  batterie : {}, niveau {}\n", self.battery.kind.name(), self.battery.level);
            }
            let r = &st.rate;
            o += &format!(
                "Taux de rapport : {:.0} Hz{} ({})\n",
                r.estimated_hz,
                if r.at_poll_limit { " [limite de lecture]" } else { "" },
                if r.reliable { "fiable" } else { "NON fiable : bouger un stick en continu" }
            );
            o += &format!(
                "  moyenne {:.3} ms, mediane {:.3} ms, min {:.3} ms, p95 {:.3} ms, gigue {:.3} ms\n",
                r.mean_interval_ms, r.median_interval_ms, r.min_interval_ms, r.p95_interval_ms, r.jitter_ms
            );
            o += &format!("  {} etats/s, {} intervalles\n", r.updates_last_second, r.interval_samples);
        }
        o += &format!("Boucle de lecture : {:.0} Hz, pire ecart {:.2} ms\n", st.poll.loop_hz, st.poll.max_gap_ms);
        let pnp = self.pnp.devices();
        o += &format!("Peripheriques Xbox (PnP) : {}\n", pnp.len());
        for q in &pnp {
            o += &format!("  {:04X}:{:04X} | {} | {} | service {} | {}\n", q.vid, q.pid, q.desc.map_or("?", |x| x.name), q.name, q.service, q.instance_id);
        }
        o
    }
}
