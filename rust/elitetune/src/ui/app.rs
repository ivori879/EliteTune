//! Application : etat, cadre (barre laterale, en-tete) et navigation. Les pages sont dans les modules
//! voisins (overview, tuning, diagnostics, profiles, settings).

use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

use egui::{pos2, vec2, Align2, Color32, CornerRadius, Rect, Sense, Stroke, StrokeKind, Ui};
use et_core::device::{resolve_model, transport_from_hwid, BatteryInfo, DeviceDescriptor, Transport, PID_XBOX_GIP_GENERIC};
use et_core::diagnostics::{CircularityAnalyzer, ResolutionAnalyzer, RestAnalyzer, ReturnAnalyzer};
use et_core::engine::{EngineConfig, Gate, RcStage, StickParams, TriggerParams};
use et_core::profile::Profile;
use et_core::update_info::parse_version;
use et_core::{normalize_stick, RawState, Vec2};

use super::theme::{self, alpha, f_bold, f_semi, f_ui, pal, sz, ThemeId};
use super::widgets::*;
use crate::runtime::output::{OutputController, OutputState};
use crate::runtime::pnp_service::PnpService;
use crate::runtime::poller::{Poller, PollerStatus};
use crate::runtime::profile_store::{self, ProfileEntry, Session};
use crate::runtime::updater::{UpdateState, Updater};
use crate::runtime::log;
use crate::sys::util::qpc;
use crate::sys::xinput::query_battery;

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
/// Depot GitHub des mises a jour (« compte/nom ») ; vide a la compilation = verification desactivee.
pub const UPDATE_REPO: &str = match option_env!("ET_UPDATE_REPO") {
    Some(r) => r,
    None => "ivori879/EliteTune",
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Page {
    Overview,
    Tuning,
    Diagnostics,
    Profiles,
    Settings,
}

impl Page {
    pub const ALL: [Page; 5] = [Page::Overview, Page::Tuning, Page::Diagnostics, Page::Profiles, Page::Settings];

    pub fn name(self) -> &'static str {
        match self {
            Page::Overview => "Tableau de bord",
            Page::Tuning => "Réglage des sticks",
            Page::Diagnostics => "Tests & diagnostic",
            Page::Profiles => "Profils & comparateur",
            Page::Settings => "Paramètres & logs",
        }
    }

    fn subtitle(self) -> &'static str {
        match self {
            Page::Overview => "Surveillez les entrées et l'état de la sortie virtuelle",
            Page::Tuning => "Ajustez les zones mortes et la courbe de réponse de votre manette",
            Page::Diagnostics => "Mesurez le signal brut avant tout traitement",
            Page::Profiles => "Enregistrez vos réglages logiciels et comparez leurs courbes de réponse",
            Page::Settings => "Inspectez les pilotes, la boucle temps réel et le journal système",
        }
    }
}

#[derive(Clone, Copy, Debug, Default)]
pub struct HistPoint {
    /// Secondes depuis le lancement.
    pub t: f64,
    pub lx: f32,
    pub ly: f32,
    pub rx: f32,
    pub ry: f32,
    pub olx: f32,
    pub oly: f32,
    pub orx: f32,
    pub ory: f32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DiagTest {
    Rest,
    Return,
    Circularity,
    Resolution,
}

/// Ce que main doit faire une fois la fenetre fermee.
#[derive(Default)]
pub struct ExitAction {
    pub installer: Option<PathBuf>,
    pub relaunch_admin: bool,
}

/// Arret d'urgence partage avec le thread du raccourci Ctrl+Alt+B (marche meme fenetre reduite).
/// References faibles : le thread du raccourci ne retient jamais la sortie ni le thread temps reel,
/// leur arret a la fermeture (HidHide restaure, manette virtuelle retiree) n'en depend pas.
#[derive(Clone)]
pub struct BypassHandle {
    pub poller: std::sync::Weak<Poller>,
    pub output: std::sync::Weak<OutputController>,
    pub fired: Arc<AtomicBool>,
    pub ctx: egui::Context,
}

impl BypassHandle {
    pub fn fire(&self) {
        if let Some(p) = self.poller.upgrade() {
            p.force_engine_off();
        }
        if let Some(o) = self.output.upgrade() {
            if o.is_active_or_starting() {
                o.request_disable();
            }
        }
        self.fired.store(true, Ordering::SeqCst);
        self.ctx.request_repaint();
    }
}

pub const HIST_S: f64 = 3.0;
pub const TRAIL: usize = 90;
pub const RETURN_TARGET: usize = 8;

pub struct App {
    // Ordre de destruction : sortie (restaure HidHide, retire la manette virtuelle) avant le thread
    // temps reel.
    pub output: Arc<OutputController>,
    pub pnp: PnpService,
    pub updater: Updater,
    pub poller: Arc<Poller>,
    pub fired: Arc<AtomicBool>,
    pub exit: Arc<Mutex<ExitAction>>,
    /// Hauteur visible de la zone des pages et haut du contenu (pages qui remplissent l'ecran).
    page_top: f32,
    view_h: f32,

    pub hwnd: isize,
    pub theme: ThemeId,
    pub ui_scale_pct: i32,
    visual_dirty: bool,
    applied_light: Option<bool>,
    system_check_t: f64,

    pub cloak_option: bool,
    pub check_updates: bool,
    pub page: Page,
    pub latest: RawState,
    pub have_sample: bool,
    seen_generation: u64,
    pub history: VecDeque<HistPoint>,
    pub trail_l: VecDeque<Vec2>,
    pub trail_r: VecDeque<Vec2>,
    pub out_trail_l: VecDeque<Vec2>,
    pub out_trail_r: VecDeque<Vec2>,
    pub tune_trail: VecDeque<Vec2>,
    qpc0: i64,
    inv_freq: f64,
    pub last_export: String,
    pub engine: EngineConfig,
    logged: EngineConfig,
    pub engine_version: u64,
    pub link_sticks: bool,
    pub tune_left: bool,
    pub tune_triggers: bool,
    pub tune_lt: bool,
    pub link_triggers: bool,
    pub layers: RadarLayers,
    pub ts_left: bool,

    // Tests & diagnostic : mesures du brut, avant traitement.
    pub diag_test: DiagTest,
    pub diag_left: bool,
    pub diag_running: bool,
    pub diag_start: f64,
    pub diag_rest_secs: f32,
    pub diag_zoom: f32,
    pub rest: RestAnalyzer,
    pub ret: ReturnAnalyzer,
    pub circ: CircularityAnalyzer,
    pub res: ResolutionAnalyzer,
    pub diag_msg: String,
    pub diag_msg_t: f64,

    // Profils.
    pub profiles: Vec<ProfileEntry>,
    pub profiles_loaded: bool,
    pub sel_idx: Option<usize>,
    pub cmp_idx: Option<usize>,
    /// 0 stick gauche, 1 stick droit, 2 LT, 3 RT.
    pub cmp_channel: usize,
    /// Sticks : direction 45 deg au lieu de 0.
    pub cmp_diag: bool,
    pub has_active: bool,
    pub active_path: PathBuf,
    /// Contenu du profil charge, tel que sur le disque.
    pub active_saved: Profile,
    pub name_buf: String,
    pub game_buf: String,
    pub notes_buf: String,
    pub pending_overwrite: Option<PathBuf>,
    pub pending_load: Option<usize>,
    pub pending_delete: Option<usize>,
    pub prof_msg: String,
    pub prof_msg_col: Color32,
    pub prof_msg_t: f64,
    pub session_dirty: bool,
    last_session_save: f64,

    pub diag_copied_t: f64,
    pub battery: BatteryInfo,
    battery_slot: i32,
    battery_t: f64,
}

pub fn default_stick() -> StickParams {
    let mut p = StickParams { gate: Gate::Radial, inner: 0.05, outer: 0.02, ..Default::default() };
    p.sanitize();
    p
}

impl App {
    pub fn new(cc: &eframe::CreationContext<'_>, exit: Arc<Mutex<ExitAction>>, fired: Arc<AtomicBool>) -> Self {
        theme::install_fonts(&cc.egui_ctx);
        let hwnd = window_hwnd(cc);
        let poller = Arc::new(Poller::new());
        let output = Arc::new(OutputController::new(poller.clone()));
        let freq = crate::sys::util::qpc_freq();
        let mut app = App {
            fired,
            page_top: 0.0,
            view_h: 800.0,
            output,
            pnp: PnpService::new(),
            updater: Updater::new(UPDATE_REPO, parse_version(VERSION).unwrap_or_default()),
            poller,
            exit,
            hwnd,
            theme: ThemeId::Dark,
            ui_scale_pct: 100,
            visual_dirty: true,
            applied_light: None,
            system_check_t: 0.0,
            cloak_option: true,
            check_updates: false,
            page: Page::Overview,
            latest: RawState::default(),
            have_sample: false,
            seen_generation: 0,
            history: VecDeque::new(),
            trail_l: VecDeque::new(),
            trail_r: VecDeque::new(),
            out_trail_l: VecDeque::new(),
            out_trail_r: VecDeque::new(),
            tune_trail: VecDeque::new(),
            qpc0: qpc(),
            inv_freq: 1.0 / freq,
            last_export: String::new(),
            engine: EngineConfig { left: default_stick(), right: default_stick(), ..Default::default() },
            logged: EngineConfig::default(),
            engine_version: 0,
            link_sticks: false,
            tune_left: true,
            tune_triggers: false,
            tune_lt: true,
            link_triggers: false,
            layers: RadarLayers::default(),
            ts_left: true,
            diag_test: DiagTest::Rest,
            diag_left: true,
            diag_running: false,
            diag_start: 0.0,
            diag_rest_secs: 5.0,
            diag_zoom: 8.0,
            rest: RestAnalyzer::default(),
            ret: ReturnAnalyzer::default(),
            circ: CircularityAnalyzer::default(),
            res: ResolutionAnalyzer::default(),
            diag_msg: String::new(),
            diag_msg_t: -10.0,
            profiles: Vec::new(),
            profiles_loaded: false,
            sel_idx: None,
            cmp_idx: None,
            cmp_channel: 0,
            cmp_diag: false,
            has_active: false,
            active_path: PathBuf::new(),
            active_saved: Profile::default(),
            name_buf: String::new(),
            game_buf: String::new(),
            notes_buf: String::new(),
            pending_overwrite: None,
            pending_load: None,
            pending_delete: None,
            prof_msg: String::new(),
            prof_msg_col: Color32::WHITE,
            prof_msg_t: -10.0,
            session_dirty: false,
            last_session_save: 0.0,
            diag_copied_t: -10.0,
            battery: BatteryInfo::default(),
            battery_slot: -1,
            battery_t: -10.0,
        };
        log::info(format!("EliteTune {VERSION} (Rust) - MODE LOGICIEL (Windows)."));
        // Reprise de la session precedente (reglages en cours, profil charge).
        match profile_store::load_session() {
            Ok(Some(ses)) => app.restore_session(ses),
            Ok(None) => {}
            Err(e) => log::warn(e),
        }
        app.logged = app.engine;
        app.push_engine();
        app.session_dirty = false;
        app.poller.start();
        // Mises a jour : installeurs deja telecharges supprimes, verification au demarrage si demandee.
        Updater::cleanup_old_downloads();
        if app.check_updates {
            app.updater.check_async();
        }
        app
    }

    fn restore_session(&mut self, ses: Session) {
        self.engine = ses.working.cfg;
        self.engine.enabled = ses.engine_enabled; // la sortie virtuelle, elle, reste inactive au demarrage
        self.engine.sanitize();
        self.check_updates = ses.check_updates;
        self.theme = ThemeId::from_key(&ses.theme);
        self.ui_scale_pct = ses.ui_scale_pct.clamp(80, 175);
        self.name_buf = ses.working.name.clone();
        self.game_buf = ses.working.game.clone();
        self.notes_buf = ses.working.notes.clone();
        if !ses.active_file.is_empty() {
            let e = profile_store::load(&profile_store::dir().join(&ses.active_file));
            if e.ok {
                self.has_active = true;
                self.active_path = e.path;
                self.active_saved = e.p;
            }
        }
        log::info(if self.has_active { format!("Session precedente restauree (profil {}).", ses.active_file) } else { "Session precedente restauree.".into() });
    }

    pub fn bypass_handle(&self, ctx: &egui::Context) -> BypassHandle {
        BypassHandle { poller: Arc::downgrade(&self.poller), output: Arc::downgrade(&self.output), fired: self.fired.clone(), ctx: ctx.clone() }
    }

    /// Hauteur restante jusqu'au bas de la zone visible (la zone des pages defile : sa hauteur
    /// disponible est infinie, les pages « plein ecran » se calent sur la partie visible).
    pub fn avail_h(&self, ui: &Ui) -> f32 {
        (self.page_top + self.view_h - ui.cursor().top()).max(0.0)
    }

    pub fn now_s(&self) -> f64 {
        (qpc() - self.qpc0) as f64 * self.inv_freq
    }

    pub fn mark_visual_dirty(&mut self) {
        self.visual_dirty = true;
        self.session_dirty = true;
    }

    /// Arret d'urgence (bouton BYPASS ou Ctrl+Alt+B) : les jeux retrouvent la manette native.
    pub fn emergency_bypass(&mut self) {
        // 1) Pure Raw tout de suite : le thread temps reel le prend au cycle suivant (< 1 ms) et remet
        //    le filtre RC a zero. 2) Arret de la sortie : les jeux retrouvent la manette native.
        if self.engine.enabled {
            self.engine.enabled = false;
            self.push_engine();
            log::warn("BYPASS : traitement coupe (Pure Raw), filtre RC reinitialise.");
        }
        if !self.output.is_active_or_starting() {
            return;
        }
        log::warn("BYPASS : arret de la sortie virtuelle, retour a la manette native.");
        self.output.request_disable();
    }

    /// Sortie traitee affichee pour un stick : avec filtre RC, la valeur reellement calculee par le
    /// thread temps reel (le filtre a un etat) ; sinon le meme calcul pur, fait ici.
    pub fn live_out(&self, left: bool, raw: Vec2, p: &StickParams) -> Vec2 {
        if self.engine.enabled && p.rc.enabled && (!p.pure_raw || p.raw_mode_active()) {
            let o = self.poller.processed_sticks();
            return if left { normalize_stick(o.lx, o.ly) } else { normalize_stick(o.rx, o.ry) };
        }
        et_core::engine::process_stick(raw, p)
    }

    pub fn params_for(&self, left: bool) -> &StickParams {
        if left {
            &self.engine.left
        } else {
            &self.engine.right
        }
    }

    pub fn push_engine(&mut self) {
        if self.link_sticks {
            if self.tune_left {
                self.engine.right = self.engine.left;
            } else {
                self.engine.left = self.engine.right;
            }
        }
        if self.link_triggers {
            if self.tune_lt {
                self.engine.rt = self.engine.lt;
            } else {
                self.engine.lt = self.engine.rt;
            }
        }
        self.engine.sanitize();
        self.engine_version = self.poller.set_engine_config(&self.engine);
        log_engine_changes(&self.logged, &self.engine);
        self.logged = self.engine;
        self.session_dirty = true;
    }

    pub fn current_desc(&self, st: &PollerStatus) -> (Option<&'static DeviceDescriptor>, bool) {
        if !st.connected {
            return (None, false);
        }
        if !st.device.vid_pid_known {
            return (st.device.desc, false);
        }
        // XInput peut renvoyer l'identifiant generique 045E:02FF : modele lu dans les noeuds PnP.
        resolve_model(st.device.vid, st.device.pid, &self.pnp.devices())
    }

    pub fn current_transport(&self, st: &PollerStatus) -> Transport {
        if let (Some(md), _) = self.current_desc(st) {
            if md.pid != PID_XBOX_GIP_GENERIC {
                return md.transport;
            }
        }
        if !st.device.vid_pid_known {
            return Transport::Unknown;
        }
        // PID absent de la table : on regarde par quel bus arrive un noeud PnP du meme VID/PID.
        let mut t = Transport::Unknown;
        for d in self.pnp.devices() {
            if d.vid != st.device.vid || d.pid != st.device.pid {
                continue;
            }
            let x = transport_from_hwid(&d.instance_id);
            if x == Transport::Unknown {
                continue;
            }
            if t != Transport::Unknown && t != x {
                return Transport::Unknown; // ambigu : on ne devine pas
            }
            t = x;
        }
        t
    }

    fn drain_samples(&mut self) {
        while let Some(s) = self.poller.pop_sample() {
            self.latest = s;
            self.have_sample = true;
            let t = (s.qpc - self.qpc0) as f64 * self.inv_freq;
            let (l, r) = (normalize_stick(s.lx, s.ly), normalize_stick(s.rx, s.ry));
            // Meme calcul que le thread temps reel, avec les reglages courants.
            let ol = if self.engine.enabled { et_core::engine::process_stick(l, &self.engine.left) } else { l };
            let or = if self.engine.enabled { et_core::engine::process_stick(r, &self.engine.right) } else { r };
            self.history.push_back(HistPoint { t, lx: l.x, ly: l.y, rx: r.x, ry: r.y, olx: ol.x, oly: ol.y, orx: or.x, ory: or.y });
            self.trail_l.push_back(l);
            self.trail_r.push_back(r);
            self.out_trail_l.push_back(ol);
            self.out_trail_r.push_back(or);
            // Circularite et resolution : chaque rapport compte (aucun extremum perdu entre deux images).
            if self.diag_running && self.diag_test == DiagTest::Circularity {
                self.circ.add(if self.diag_left { l } else { r });
            }
            if self.diag_running && self.diag_test == DiagTest::Resolution {
                if self.diag_left {
                    self.res.add(s.lx, s.ly);
                } else {
                    self.res.add(s.rx, s.ry);
                }
            }
        }
        for d in [&mut self.trail_l, &mut self.trail_r, &mut self.out_trail_l, &mut self.out_trail_r] {
            while d.len() > TRAIL {
                d.pop_front();
            }
        }
        let now = self.now_s();
        while self.history.front().is_some_and(|h| h.t < now - HIST_S - 0.5) {
            self.history.pop_front();
        }
    }

    pub fn working_profile(&self) -> Profile {
        Profile { name: self.name_buf.clone(), game: self.game_buf.clone(), notes: self.notes_buf.clone(), cfg: self.engine }
    }

    pub fn working_modified(&self) -> bool {
        if !self.has_active {
            return false;
        }
        !et_core::profile::same_settings(&self.engine, &self.active_saved.cfg)
            || self.active_saved.name != self.name_buf
            || self.active_saved.game != self.game_buf
            || self.active_saved.notes != self.notes_buf
    }

    pub fn save_session_now(&mut self) {
        let s = Session {
            engine_enabled: self.engine.enabled,
            check_updates: self.check_updates,
            theme: self.theme.key().into(),
            ui_scale_pct: self.ui_scale_pct,
            active_file: if self.has_active { self.active_path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default() } else { String::new() },
            working: self.working_profile(),
        };
        if !profile_store::save_session(&s) {
            log::warn("Sauvegarde de la session impossible.");
        }
        self.session_dirty = false;
        self.last_session_save = self.now_s();
    }

    /// Theme, echelle et barre de titre, appliques a la premiere image et a chaque changement.
    fn apply_visuals(&mut self, ctx: &egui::Context) {
        // Theme « Systeme » : on relit le reglage Windows toutes les 2 s.
        if self.theme == ThemeId::System && self.now_s() - self.system_check_t > 2.0 {
            self.system_check_t = self.now_s();
            if self.applied_light != Some(theme::system_prefers_light()) {
                self.visual_dirty = true;
            }
        }
        if !self.visual_dirty {
            return;
        }
        self.visual_dirty = false;
        let p = theme::set_theme(self.theme);
        theme::apply_style(ctx, &p);
        ctx.set_zoom_factor(self.ui_scale_pct as f32 / 100.0);
        theme::apply_title_bar(self.hwnd, &p);
        self.applied_light = Some(p.light);
    }

    fn frame_logic(&mut self, ctx: &egui::Context) -> PollerStatus {
        if self.fired.swap(false, Ordering::SeqCst) {
            // Ctrl+Alt+B : le thread du raccourci a deja coupe le traitement et la sortie.
            if self.engine.enabled {
                self.engine.enabled = false;
                self.logged.enabled = false;
                self.engine_version = self.poller.set_engine_config(&self.engine);
                self.session_dirty = true;
            }
            log::warn("BYPASS (Ctrl+Alt+B) : traitement coupe, sortie virtuelle arretee.");
        }
        self.apply_visuals(ctx);
        self.drain_samples();
        if self.session_dirty && self.now_s() - self.last_session_save > 1.0 {
            self.save_session_now(); // au plus une ecriture par seconde
        }
        let st = self.poller.status();
        // Batterie : interrogee toutes les 3 s hors du thread temps reel.
        if !st.connected {
            self.battery = BatteryInfo::default();
            self.battery_slot = -1;
        } else if st.device.slot != self.battery_slot || self.now_s() - self.battery_t > 3.0 {
            self.battery = query_battery(st.device.slot);
            self.battery_slot = st.device.slot;
            self.battery_t = self.now_s();
        }
        if st.connect_generation != self.seen_generation {
            self.seen_generation = st.connect_generation;
            self.history.clear();
            for d in [&mut self.trail_l, &mut self.trail_r, &mut self.out_trail_l, &mut self.out_trail_r] {
                d.clear();
            }
            self.diag_running = false; // une mesure ne se poursuit pas sur une autre manette
            self.pnp.request_rescan();
        }
        st
    }

    // --- Cadre -------------------------------------------------------------------------

    fn page_header(&self, ui: &mut Ui) {
        ui.label(egui::RichText::new(self.page.name()).font(f_semi(sz::TITLE)).color(pal().text));
        ui.add_space(-6.0);
        ui.label(egui::RichText::new(self.page.subtitle()).color(pal().text_dim));
        ui.add_space(8.0);
    }

    fn draw_header(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let rect = ui.max_rect();
        let pad = 26.0;
        ui.painter().line_segment([pos2(rect.left(), rect.bottom() - 0.5), pos2(rect.right(), rect.bottom() - 0.5)], Stroke::new(1.0, p.border));
        // Fil d'Ariane.
        let font = f_ui(sz::UI);
        let mut x = rect.left() + pad;
        let cy = rect.center().y;
        for (t, col) in [("Elite Series 2", p.text_dim), ("/", p.text_faint), (self.page.name(), p.text)] {
            let r = ui.painter().text(pos2(x, cy), Align2::LEFT_CENTER, t, font.clone(), col);
            x = r.right() + 10.0;
        }

        // Puces d'etat, de droite a gauche : BYPASS, theme, sortie, mode, batterie, mise a jour, profil.
        let os = self.output.status();
        let out_active = matches!(os.state, OutputState::Active | OutputState::Starting);
        let gap = 8.0;
        let bf = f_ui(sz::UI - 1.0);
        let chip_h = badge_size(ui, "X", &bf, false).y;
        let mut right = rect.right() - pad;
        let mut place = |ui: &mut Ui, w: f32| {
            right -= w;
            let r = Rect::from_min_size(pos2(right, cy - chip_h * 0.5), vec2(w, chip_h));
            right -= gap;
            let _ = ui;
            r
        };

        // Bypass = arret d'urgence de la sortie.
        {
            let label = "BYPASS";
            let bfont = f_semi(sz::UI - 1.0);
            let w = text_size(ui, label, &bfont).x + 26.0;
            let r = place(ui, w);
            let resp = ui.interact(r, ui.scope_id().with("bypass"), if out_active { Sense::click() } else { Sense::hover() });
            let bg = if out_active { if resp.hovered() { p.red } else { alpha(p.red, 217) } } else { alpha(p.red, 41) };
            ui.painter().rect_filled(r, CornerRadius::same(7), bg);
            ui.painter().text(r.center(), Align2::CENTER_CENTER, label, bfont, if out_active { Color32::WHITE } else { p.red });
            if resp.clicked() {
                self.emergency_bypass();
            }
            resp.on_hover_text("Arrêt d'urgence (aussi : Ctrl+Alt+B, même en jeu).\nRestaure HidHide, retire la manette virtuelle : les jeux retrouvent l'Elite native.");
        }
        // Bascule rapide sombre / clair (le choix complet est dans Parametres & logs > Apparence).
        {
            let r = place(ui, chip_h);
            let resp = ui.interact(r, ui.scope_id().with("theme_toggle"), Sense::click());
            let hv = resp.hovered();
            ui.painter().rect_filled(r, CornerRadius::same(7), if hv { p.control_hover } else { p.control });
            let cc = r.center();
            let rr = chip_h * 0.2;
            let ic = if hv { p.text } else { p.text_dim };
            if p.light {
                // lune : passer en sombre
                ui.painter().circle_filled(cc, rr * 1.15, ic);
                ui.painter().circle_filled(cc + vec2(rr * 0.55, -rr * 0.45), rr, if hv { p.control_hover } else { p.control });
            } else {
                // soleil : passer en clair
                ui.painter().circle_filled(cc, rr * 0.75, ic);
                for k in 0..8 {
                    let a = k as f32 * std::f32::consts::FRAC_PI_4;
                    let u = vec2(a.cos(), a.sin());
                    ui.painter().line_segment([cc + u * (rr * 1.2), cc + u * (rr * 1.75)], Stroke::new(1.4, ic));
                }
            }
            if resp.clicked() {
                self.theme = if p.light { ThemeId::Dark } else { ThemeId::Light };
                self.mark_visual_dirty();
                log::info(format!("Apparence : thème {}.", self.theme.name()));
            }
            resp.on_hover_text(if p.light { "Passer au thème sombre" } else { "Passer au thème clair" });
        }
        let out_tip = "Manette native : les jeux lisent l'Elite directement, EliteTune n'intervient pas.\nX360 virtuelle : les jeux lisent la manette virtuelle alimentée par EliteTune.";
        let mut chip_at = |ui: &mut Ui, text: &str, bs: BadgeStyle, tip: &str| -> egui::Response {
            let w = badge_size(ui, text, &bf, bs.dot).x;
            let r = place(ui, w);
            paint_badge(ui, r, text, bs, &bf);
            let resp = ui.interact(r, ui.scope_id().with(("chip", text)), Sense::click());
            resp.on_hover_text(tip)
        };
        match os.state {
            OutputState::Active => {
                let t = format!("Sortie X360 virtuelle{}", if os.cloak_active { " · Elite masquée" } else { "" });
                chip_at(ui, &t, status_style(Some(p.green)), out_tip);
            }
            OutputState::Starting | OutputState::Stopping => {
                chip_at(ui, &format!("Sortie : {}", os.state.name()), status_style(Some(p.amber)), out_tip);
            }
            OutputState::Error => {
                chip_at(ui, "Sortie : erreur", status_style(Some(p.red)), out_tip);
            }
            OutputState::Off => {
                chip_at(ui, "Sortie native", neutral_style(), out_tip);
            }
        }
        chip_at(ui, "Mode logiciel", status_style(None), "Tous les traitements de cette application sont faits par Windows (couche logicielle).\nRien n'est écrit dans la mémoire de la manette.");
        // Batterie (sans fil seulement : en USB, XInput repond « filaire » sans niveau).
        if st.connected && self.battery.ok && self.battery.level >= 0 {
            let lvl = self.battery.level;
            let col = if lvl <= 0 { p.red } else if lvl == 1 { p.amber } else { p.green };
            chip_at(ui, &format!("Batterie {}", et_core::device::battery_level_name(lvl)), status_style(Some(col)), "Palier rapporté par XInput (vide / faible / moyenne / pleine) : pas de pourcentage.");
        }
        // Mise a jour disponible : clic = page Parametres.
        let us = self.updater.status();
        if matches!(us.state, UpdateState::Available | UpdateState::Downloading | UpdateState::Ready) {
            if chip_at(ui, &format!("Mise à jour {}", us.release.version), status_style(Some(p.green)), "Nouvelle version disponible. Clic : Paramètres & logs.").clicked() {
                self.page = Page::Settings;
            }
        }
        // Profil actif.
        {
            let mut lbl = if self.has_active { self.active_saved.name.clone() } else { "aucun".into() };
            if lbl.chars().count() > 28 {
                lbl = lbl.chars().take(26).collect::<String>() + "…";
            }
            let modified = self.working_modified();
            let mut lbl = format!("Profil : {lbl}");
            if self.has_active && modified {
                lbl += " · modifié";
            }
            let bs = if self.has_active { status_style(Some(if modified { p.amber } else { p.green })) } else { status_style(None) };
            chip_at(ui, &lbl, bs, if self.has_active { "Profil chargé (page Profils & comparateur)." } else { "Aucun profil chargé : les réglages en cours sont conservés automatiquement." });
        }
    }

    fn draw_sidebar(&mut self, ui: &mut Ui, st: &PollerStatus) {
        let p = pal();
        let rect = ui.max_rect();
        let pad = 16.0;
        ui.painter().line_segment([pos2(rect.right() - 0.5, rect.top()), pos2(rect.right() - 0.5, rect.bottom())], Stroke::new(1.0, p.border));
        // Logo : carre accent, anneau et point (meme motif que l'icone de l'application).
        let logo = 36.0;
        let lp = rect.left_top() + vec2(pad, 22.0);
        let lr = Rect::from_min_size(lp, vec2(logo, logo));
        ui.painter().rect_filled(lr, CornerRadius::same(8), p.green);
        ui.painter().circle_stroke(lr.center(), logo * 0.29, Stroke::new(2.2, p.on_accent));
        ui.painter().circle_filled(lr.center(), logo * 0.1, p.on_accent);
        ui.painter().text(pos2(lr.right() + 10.0, lp.y - 1.0), Align2::LEFT_TOP, "EliteTune", f_semi(sz::CARD_TITLE * 1.1), p.text);
        ui.painter().text(pos2(lr.right() + 10.0, lp.y + 22.0), Align2::LEFT_TOP, "Elite Series 2", f_ui(sz::CAPS), p.text_dim);
        let sep_y = lp.y + logo + 20.0;
        ui.painter().line_segment([pos2(rect.left() + pad, sep_y), pos2(rect.right() - pad, sep_y)], Stroke::new(1.0, p.border));
        ui.painter().text(pos2(rect.left() + pad + 4.0, sep_y + 24.0), Align2::LEFT_TOP, "Navigation", f_ui(sz::CAPS), p.text_faint);

        let item_h = 36.0;
        let iw = rect.width() - pad * 2.0;
        let mut y = sep_y + 48.0;
        for (i, pg) in Page::ALL.iter().enumerate() {
            let r = Rect::from_min_size(pos2(rect.left() + pad, y), vec2(iw, item_h));
            let resp = ui.interact(r, ui.scope_id().with(("nav", i)), Sense::click());
            let sel = self.page == *pg;
            let hov = resp.hovered();
            if sel {
                ui.painter().rect_filled(r, CornerRadius::same(9), alpha(p.green, if p.light { 26 } else { 22 }));
                // Barre d'accent verticale : la page active se repere d'un coup d'oeil.
                ui.painter().rect_filled(Rect::from_min_max(pos2(r.left(), r.top() + item_h * 0.24), pos2(r.left() + 3.5, r.top() + item_h * 0.76)), CornerRadius::same(2), p.green);
            } else if hov {
                ui.painter().rect_filled(r, CornerRadius::same(9), p.control);
            }
            let col = if sel { p.green } else if hov { p.text } else { p.text_dim };
            nav_icon(ui, i, pos2(r.left() + 14.0, r.center().y - 7.5), 15.0, col);
            let font = if sel { f_semi(sz::UI) } else { f_ui(sz::UI) };
            ui.painter().text(pos2(r.left() + 42.0, r.center().y), Align2::LEFT_CENTER, pg.name(), font, if sel { p.text } else { col });
            if resp.clicked() {
                self.page = *pg;
            }
            y += item_h + 4.0 - 2.0;
        }

        // Pied : manette detectee et version, dans un encart arrondi.
        let foot = Rect::from_min_max(pos2(rect.left() + pad, rect.bottom() - 80.0), pos2(rect.right() - pad, rect.bottom() - 14.0));
        ui.painter().rect_filled(foot, CornerRadius::same(10), p.panel);
        ui.painter().rect_stroke(foot, CornerRadius::same(10), Stroke::new(1.0, p.border), StrokeKind::Inside);
        let (dev, dcol) = if !st.connected {
            ("Aucune manette XInput".to_string(), p.amber)
        } else {
            match self.current_desc(st).0 {
                Some(md) if md.is_elite2 => (format!("Elite Series 2 · {}", self.current_transport(st).name()), p.green),
                Some(md) => (format!("{} · générique", md.name), p.amber),
                None => ("Manette XInput générique".to_string(), p.amber),
            }
        };
        let ix = foot.left() + 12.0;
        let ly = foot.top() + 22.0;
        ui.painter().circle_filled(pos2(ix + 4.0, ly), 7.0, alpha(dcol, 40));
        ui.painter().circle_filled(pos2(ix + 4.0, ly), 3.5, dcol);
        ui.painter().with_clip_rect(foot.shrink(4.0)).text(pos2(ix + 16.0, ly), Align2::LEFT_CENTER, dev, f_ui(sz::UI - 0.5), p.text_strong);
        ui.painter().text(pos2(ix, ly + 22.0), Align2::LEFT_CENTER, format!("EliteTune {VERSION}  ·  logiciel Windows"), f_semi(sz::CAPS), p.text_faint);
        let resp = ui.interact(foot, ui.scope_id().with("foot"), Sense::hover());
        let fps = 1.0 / ui.input(|i| i.stable_dt).max(1e-3);
        resp.on_hover_text(format!("Interface {fps:.0} images/s · boucle de lecture {:.0} Hz", st.poll.loop_hz));
    }
}

/// Icones de navigation dessinees (grille, curseurs, impulsion, disquette, terminal).
fn nav_icon(ui: &Ui, kind: usize, p: egui::Pos2, s: f32, col: Color32) {
    let t = Stroke::new((s / 11.0).max(1.0), col);
    let pa = ui.painter();
    let at = |x: f32, y: f32| pos2(p.x + s * x, p.y + s * y);
    match kind {
        0 => {
            let g = s * 0.16;
            let q = (s - g) * 0.5;
            for i in 0..4 {
                let o = p + vec2((i % 2) as f32 * (q + g), (i / 2) as f32 * (q + g));
                pa.rect_stroke(Rect::from_min_size(o, vec2(q, q)), CornerRadius::same(1), t, StrokeKind::Middle);
            }
        }
        1 => {
            for (x, k) in [(0.18, 0.62), (0.5, 0.3), (0.82, 0.55)] {
                pa.line_segment([at(x, 0.0), at(x, 1.0)], t);
                pa.line_segment([at(x - 0.15, k), at(x + 0.15, k)], t);
            }
        }
        2 => {
            let pts = vec![at(0.0, 0.55), at(0.28, 0.55), at(0.42, 0.15), at(0.6, 0.9), at(0.72, 0.55), at(1.0, 0.55)];
            pa.add(egui::Shape::line(pts, t));
        }
        3 => {
            pa.rect_stroke(Rect::from_min_size(p, vec2(s, s)), CornerRadius::same(2), t, StrokeKind::Middle);
            pa.rect_stroke(Rect::from_min_max(at(0.25, 0.0), at(0.75, 0.32)), CornerRadius::ZERO, t, StrokeKind::Middle);
            pa.rect_stroke(Rect::from_min_max(at(0.22, 0.58), at(0.78, 1.0)), CornerRadius::ZERO, t, StrokeKind::Middle);
        }
        _ => {
            pa.rect_stroke(Rect::from_min_size(p, vec2(s, s)), CornerRadius::same(2), t, StrokeKind::Middle);
            pa.line_segment([at(0.22, 0.32), at(0.42, 0.5)], t);
            pa.line_segment([at(0.42, 0.5), at(0.22, 0.68)], t);
            pa.line_segment([at(0.5, 0.7), at(0.78, 0.7)], t);
        }
    }
}

fn log_engine_changes(a: &EngineConfig, b: &EngineConfig) {
    if a.enabled != b.enabled {
        log::info(if b.enabled { "Mode : traitement actif." } else { "Mode : Pure Raw (traitement desactive, brut bit pour bit)." });
    }
    let stick = |name: &str, x: &StickParams, y: &StickParams| {
        let mode = |s: &StickParams| {
            if !s.pure_raw {
                "Traitement"
            } else if s.raw_rc {
                if s.raw_mode_active() { "Raw + Courbe + RC" } else { "Raw + Courbe + RC (courbe 0, filtre decoche : brut)" }
            } else {
                "Pure Raw (bypass, aucun traitement)"
            }
        };
        if x.pure_raw != y.pure_raw
            || x.raw_rc != y.raw_rc
            || (y.raw_rc && x.rc.enabled != y.rc.enabled)
            || (y.raw_rc && (x.expo == 0.0) != (y.expo == 0.0))
            || (y.raw_rc && x.raw_stage != y.raw_stage)
        {
            let extra = if y.pure_raw && y.raw_rc && y.rc.enabled {
                if y.raw_stage == RcStage::PreCurve { " ; filtre RC avant la courbe." } else { " ; filtre RC apres la courbe." }
            } else {
                "."
            };
            log::info(format!("Stick {name} : mode {}{extra}", mode(y)));
        }
        if x.rc.enabled != y.rc.enabled || (y.rc.enabled && x.rc.stage != y.rc.stage) {
            if y.rc.enabled {
                log::info(format!("Stick {name} : filtre RC actif, {:.0} Hz, {} ; etat du filtre reinitialise.", y.rc.cutoff_hz, y.rc.stage.name()));
            } else {
                log::info(format!("Stick {name} : filtre RC desactive."));
            }
        }
    };
    stick("gauche", &a.left, &b.left);
    stick("droit", &a.right, &b.right);
}

fn window_hwnd(cc: &eframe::CreationContext<'_>) -> isize {
    use raw_window_handle::{HasWindowHandle, RawWindowHandle};
    match cc.window_handle().map(|h| h.as_raw()) {
        Ok(RawWindowHandle::Win32(w)) => w.hwnd.get(),
        _ => 0,
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut Ui, _frame: &mut eframe::Frame) {
        let ctx = ui.ctx().clone();
        let st = self.frame_logic(&ctx);
        let p = pal();
        egui::Panel::left("sidebar")
            .exact_size(240.0)
            .resizable(false)
            .show_separator_line(false)
            .frame(egui::Frame::new().fill(p.side))
            .show(ui, |ui| self.draw_sidebar(ui, &st));
        egui::Panel::top("header")
            .exact_size(56.0)
            .resizable(false)
            .show_separator_line(false)
            .frame(egui::Frame::new().fill(p.side))
            .show(ui, |ui| self.draw_header(ui, &st));
        egui::CentralPanel::default()
            .frame(egui::Frame::new().fill(p.bg).inner_margin(egui::Margin { left: 26, right: 26, top: 20, bottom: 20 }))
            .show(ui, |ui| {
                self.view_h = ui.available_height();
                egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| {
                    self.page_top = ui.cursor().top();
                    self.page_header(ui);
                    match self.page {
                        Page::Overview => self.draw_overview(ui, &st),
                        Page::Tuning => self.draw_tuning(ui, &st),
                        Page::Diagnostics => self.draw_diagnostics(ui, &st),
                        Page::Profiles => self.draw_profiles(ui),
                        Page::Settings => self.draw_settings(ui, &st),
                    }
                });
            });
        if !self.pending_installer_ok() {
            // Rafraichissement continu (radar, graphes) : ~120 images/s au plus.
            ctx.request_repaint_after(std::time::Duration::from_millis(8));
        }
    }

    fn on_exit(&mut self) {
        if self.session_dirty {
            self.save_session_now();
        }
    }
}

impl App {
    fn pending_installer_ok(&self) -> bool {
        false
    }

    /// Ferme la fenetre ; main lance ensuite l'installeur ou la relance administrateur.
    pub fn request_close(&self, ctx: &egui::Context) {
        ctx.send_viewport_cmd(egui::ViewportCommand::Close);
    }

    pub fn default_triggers() -> TriggerParams {
        TriggerParams::default()
    }
}
