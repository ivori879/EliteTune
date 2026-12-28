//! Orchestration de la sortie virtuelle, sur un thread de travail dedie (les appels HidHideCLI prennent
//! des centaines de ms : jamais sur l'UI ni sur le thread temps reel).
//!
//! Activation   : manette virtuelle -> exclusion de son slot -> branchement dans le thread temps reel
//!                -> masquage HidHide (option).
//! Desactivation (bypass) : restauration HidHide -> debranchement -> suppression de la manette
//!                virtuelle. Les jeux retrouvent la manette native.

use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::{Arc, Condvar, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;

use et_core::device::{find_descriptor, resolve_model, PnpDevice, PID_XBOX_GIP_GENERIC, VID_MICROSOFT};
use et_core::RawState;

use super::log;
use super::poller::{Poller, SharedSink};
use crate::sys::hidhide::{self, HidHideCli};
use crate::sys::pnp::scan_xbox_pnp_devices;
use crate::sys::util::{exe_dir, exe_path, is_process_elevated, is_service_installed, run_capture};
use crate::sys::vigem::{RumbleFn, X360Sink};
use crate::sys::xinput::{get_state, set_vibration, SlotProbe};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum OutputState {
    #[default]
    Off,
    Starting,
    Active,
    Stopping,
    Error,
}

impl OutputState {
    pub fn name(self) -> &'static str {
        match self {
            OutputState::Starting => "démarrage…",
            OutputState::Active => "active",
            OutputState::Stopping => "arrêt…",
            OutputState::Error => "erreur",
            OutputState::Off => "inactive",
        }
    }
}

#[derive(Clone, Debug)]
pub struct OutputStatus {
    pub state: OutputState,
    pub vigem_installed: bool,
    pub hidhide_installed: bool,
    pub hidhide_path: String,
    pub elevated: bool,
    /// HidHide a refuse faute de droits admin.
    pub needs_elevation: bool,
    pub cloak_requested: bool,
    /// Masquage applique par nous.
    pub cloak_active: bool,
    pub virtual_slot: i32,
    pub hidden_by_us: Vec<String>,
    /// Sonde : ce que voit un processus non autorise (= un jeu).
    pub probe_valid: bool,
    pub probe: Vec<SlotProbe>,
    pub elite_visible_to_games: bool,
    pub virtual_visible_to_games: bool,
    /// Autres manettes vues par la sonde (ni Elite, ni notre virtuelle).
    pub other_visible_to_games: i32,
    /// Derniere info / erreur lisible.
    pub message: String,
    pub message_is_error: bool,
}

impl Default for OutputStatus {
    fn default() -> Self {
        Self {
            state: OutputState::Off,
            vigem_installed: false,
            hidhide_installed: false,
            hidhide_path: String::new(),
            elevated: false,
            needs_elevation: false,
            cloak_requested: true,
            cloak_active: false,
            virtual_slot: -1,
            hidden_by_us: Vec::new(),
            probe_valid: false,
            probe: Vec::new(),
            elite_visible_to_games: false,
            virtual_visible_to_games: false,
            other_visible_to_games: 0,
            message: String::new(),
            message_is_error: false,
        }
    }
}

#[derive(Clone, Copy)]
enum Cmd {
    Enable(bool),
    Disable,
    Restore,
}

struct Shared {
    status: Mutex<OutputStatus>,
    queue: Mutex<VecDeque<Cmd>>,
    cv: Condvar,
    stop: std::sync::atomic::AtomicBool,
}

pub struct OutputController {
    sh: Arc<Shared>,
    worker: Option<JoinHandle<Worker>>,
}

struct Worker {
    sh: Arc<Shared>,
    poller: Arc<Poller>,
    sink: Option<SharedSink>,
    cloak_applied: bool,
}

pub fn guard_path() -> PathBuf {
    exe_dir().join("EliteTuneGuard.exe")
}

/// Trouve le slot XInput de notre manette virtuelle en lui faisant emettre deux signatures successives
/// (valeurs de stick exactes, petites : sous les deadzones habituelles des jeux, aucun bouton ni
/// gachette) et en cherchant le slot qui les reproduit toutes les deux. -1 si aucun (ou plusieurs).
fn identify_virtual_slot(sink: &SharedSink) -> i32 {
    const SIGS: [(i16, i16, i16, i16); 2] = [(1237, -2351, 3463, -1361), (-1117, 2229, -3331, 1447)];
    let mut found = -1;
    for (lx, ly, rx, ry) in SIGS {
        let s = RawState { lx, ly, rx, ry, ..Default::default() };
        let mut matched = -1;
        for _ in 0..60 {
            // jusqu'a ~600 ms
            let _ = sink.lock().map(|mut k| k.submit(&s));
            std::thread::sleep(Duration::from_millis(10));
            let hits: Vec<i32> = (0..4)
                .filter(|&i| {
                    get_state(i).is_some_and(|st| {
                        let g = st.Gamepad;
                        g.sThumbLX == lx && g.sThumbLY == ly && g.sThumbRX == rx && g.sThumbRY == ry
                    })
                })
                .map(|i| i as i32)
                .collect();
            if hits.len() == 1 {
                matched = hits[0];
                break;
            }
        }
        if matched < 0 || (found >= 0 && matched != found) {
            found = -1;
            break;
        }
        found = matched;
    }
    let _ = sink.lock().map(|mut k| k.submit(&RawState::default())); // retour au neutre
    found
}

fn launch_watch_guard() {
    let guard = guard_path();
    if !guard.exists() {
        log::warn("EliteTuneGuard.exe introuvable : pas de restauration automatique en cas de plantage.");
        return;
    }
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    const DETACHED_PROCESS: u32 = 0x0000_0008;
    match std::process::Command::new(&guard)
        .arg("--watch")
        .arg(std::process::id().to_string())
        .creation_flags(CREATE_NO_WINDOW | DETACHED_PROCESS)
        .spawn()
    {
        Ok(_) => log::info("Garde-fou demarre (restauration HidHide automatique si EliteTune s'arrete)."),
        Err(_) => log::warn("Impossible de demarrer le garde-fou."),
    }
}

impl OutputController {
    pub fn new(poller: Arc<Poller>) -> Self {
        let sh = Arc::new(Shared {
            status: Mutex::new(OutputStatus::default()),
            queue: Mutex::new(VecDeque::new()),
            cv: Condvar::new(),
            stop: std::sync::atomic::AtomicBool::new(false),
        });
        let mut w = Worker { sh: sh.clone(), poller, sink: None, cloak_applied: false };
        let worker = std::thread::Builder::new()
            .name("EliteTune sortie".into())
            .spawn(move || {
                w.run();
                w
            })
            .expect("thread de sortie");
        Self { sh, worker: Some(worker) }
    }

    fn push(&self, c: Cmd) {
        self.sh.queue.lock().unwrap().push_back(c);
        self.sh.cv.notify_all();
    }

    pub fn request_enable(&self, cloak: bool) {
        self.push(Cmd::Enable(cloak));
    }
    /// = bypass / arret d'urgence.
    pub fn request_disable(&self) {
        self.push(Cmd::Disable);
    }
    /// Restaure un etat residuel.
    pub fn request_restore_hidhide(&self) {
        self.push(Cmd::Restore);
    }

    pub fn status(&self) -> OutputStatus {
        self.sh.status.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }

    pub fn is_active_or_starting(&self) -> bool {
        matches!(self.status().state, OutputState::Active | OutputState::Starting)
    }
}

impl Drop for OutputController {
    /// Desactive et restaure de facon synchrone.
    fn drop(&mut self) {
        self.sh.stop.store(true, std::sync::atomic::Ordering::SeqCst);
        self.sh.cv.notify_all();
        if let Some(h) = self.worker.take() {
            if let Ok(mut w) = h.join() {
                w.do_disable(); // HidHide restaure, manette virtuelle retiree
            }
        }
    }
}

impl Worker {
    fn update(&self, f: impl FnOnce(&mut OutputStatus)) {
        f(&mut self.sh.status.lock().unwrap_or_else(|e| e.into_inner()));
    }

    fn message(&self, m: String, error: bool) {
        if error {
            log::error(m.clone());
        } else {
            log::info(m.clone());
        }
        self.update(|s| {
            s.message = m;
            s.message_is_error = error;
        });
    }

    fn run(&mut self) {
        self.do_detect();
        launch_watch_guard();
        self.do_restore_residual("Etat HidHide residuel (arret anormal precedent) restaure");
        loop {
            let cmd = {
                let q = self.sh.queue.lock().unwrap();
                let (mut q, _) = self
                    .sh
                    .cv
                    .wait_timeout_while(q, Duration::from_secs(3), |q| q.is_empty() && !self.sh.stop.load(std::sync::atomic::Ordering::SeqCst))
                    .unwrap();
                if self.sh.stop.load(std::sync::atomic::Ordering::SeqCst) {
                    return;
                }
                q.pop_front()
            };
            match cmd {
                Some(Cmd::Enable(cloak)) => self.do_enable(cloak),
                Some(Cmd::Disable) => self.do_disable(),
                Some(Cmd::Restore) => self.do_restore_residual("Restauration HidHide demandee"),
                None => {
                    if self.sh.status.lock().unwrap().state == OutputState::Active {
                        self.do_probe();
                    }
                }
            }
        }
    }

    fn do_detect(&self) {
        let vigem = is_service_installed("ViGEmBus");
        let hh = HidHideCli::locate();
        let elevated = is_process_elevated();
        self.update(|s| {
            s.vigem_installed = vigem;
            s.hidhide_installed = hh.is_some();
            s.hidhide_path = hh.as_ref().map(|p| p.display().to_string()).unwrap_or_default();
            s.elevated = elevated;
        });
        log::info(format!(
            "Pilotes : ViGEmBus {}, HidHide {}{}",
            if vigem { "present" } else { "absent" },
            if hh.is_some() { "present" } else { "absent" },
            if elevated { ", processus administrateur" } else { "" }
        ));
    }

    fn do_enable(&mut self, cloak: bool) {
        if self.sink.is_some() {
            return;
        }
        self.do_detect();
        self.update(|s| {
            s.state = OutputState::Starting;
            s.cloak_requested = cloak;
            s.needs_elevation = false;
            s.message.clear();
        });
        let phys = self.poller.phys_slot_handle();
        let rumble: RumbleFn = Arc::new(move |large: u8, small: u8| {
            let slot = phys.get();
            if slot >= 0 {
                set_vibration(slot, large as u16 * 257, small as u16 * 257);
            }
        });
        let sink = match X360Sink::create(Some(rumble)) {
            Ok(s) => Arc::new(Mutex::new(s)),
            Err(err) => {
                self.update(|s| s.state = OutputState::Error);
                let hint = if err.contains("installé") { ". Installez ViGEmBus (pilote signé) puis réessayez." } else { "" };
                self.message(format!("{err}{hint}"), true);
                return;
            }
        };
        // L'index renvoye par ViGEm peut etre faux (0 au lieu de 1 avec une autre manette deja
        // presente) : on identifie le slot par observation. Une erreur ici ferait relire notre propre
        // sortie (boucle de retour) a la place de la manette physique.
        let reported = sink.lock().map(|s| s.user_index()).unwrap_or(-1);
        let vslot = identify_virtual_slot(&sink);
        if vslot < 0 {
            drop(sink);
            self.update(|s| s.state = OutputState::Error);
            self.message(
                "Slot XInput de la manette virtuelle introuvable : sortie annulée pour éviter de relire notre propre sortie. Réessayez.".into(),
                true,
            );
            log::error(format!("Identification du slot virtuel impossible (index ViGEm annonce : {reported}) : sortie annulee."));
            return;
        }
        if vslot != reported {
            log::warn(format!("Index ViGEm annonce {reported}, slot reel observe {vslot} : on utilise le slot observe."));
        }
        self.poller.set_excluded_slot(vslot);
        self.poller.set_sink(Some(sink.clone()));
        self.sink = Some(sink);
        self.update(|s| s.virtual_slot = vslot);
        log::info(format!("Manette virtuelle Xbox 360 creee, slot XInput {vslot} (verifie)"));

        if cloak {
            match HidHideCli::locate() {
                None => self.message("Sortie active, mais HidHide est absent : les jeux voient deux manettes.".into(), false),
                Some(exe) => {
                    let cli = HidHideCli::new(exe);
                    let (devs, log_txt) = hidhide::elite_device_paths(&cli);
                    if devs.is_empty() {
                        self.message(format!("Sortie active. Aucune Elite Series 2 à masquer. {log_txt}"), false);
                    } else {
                        let r = hidhide::apply(&cli, &exe_path().display().to_string(), &devs);
                        if r.ok {
                            self.cloak_applied = true;
                            let added = r.state.added_devices.clone();
                            self.update(|s| {
                                s.cloak_active = true;
                                s.hidden_by_us = added;
                            });
                            self.message(
                                "Sortie active, Elite masquée aux jeux. Si elle reste visible, débranchez-la puis rebranchez-la une fois.".into(),
                                false,
                            );
                        } else {
                            let admin = r.error.contains("administrateur");
                            self.update(|s| s.needs_elevation = admin);
                            self.message(format!("Sortie active, mais masquage impossible : {}", r.error), true);
                        }
                    }
                }
            }
        } else {
            self.message("Sortie active sans masquage : les jeux voient deux manettes.".into(), false);
        }
        self.update(|s| s.state = OutputState::Active);
        self.do_probe();
    }

    fn do_disable(&mut self) {
        if self.sink.is_none() && !self.cloak_applied {
            self.update(|s| {
                if s.state != OutputState::Error {
                    s.state = OutputState::Off;
                }
            });
            return;
        }
        self.update(|s| s.state = OutputState::Stopping);
        if self.cloak_applied {
            self.cloak_applied = false;
            let st = hidhide::load_state();
            let exe = HidHideCli::locate();
            let restored = match (st, exe) {
                (Some(st), Some(exe)) => {
                    let (ok, l) = hidhide::restore(&HidHideCli::new(exe), &st);
                    if ok {
                        hidhide::clear_state();
                        log::info("HidHide restaure dans son etat d'origine.");
                    }
                    (ok, l)
                }
                _ => (false, String::new()),
            };
            if !restored.0 {
                log::error(format!("Restauration HidHide incomplete : {} (le garde-fou reessaiera a la fermeture)", restored.1));
            }
        }
        self.poller.set_sink(None);
        let phys = self.poller.physical_slot();
        set_vibration(phys, 0, 0);
        self.sink = None; // supprime la manette virtuelle
        self.poller.set_excluded_slot(-1);
        self.update(|s| {
            s.state = OutputState::Off;
            s.cloak_active = false;
            s.virtual_slot = -1;
            s.hidden_by_us.clear();
            s.probe_valid = false;
        });
        self.message("Sortie désactivée : les jeux reçoivent la manette native.".into(), false);
    }

    fn do_restore_residual(&self, reason: &str) {
        if self.cloak_applied {
            return; // session en cours : do_disable s'en charge
        }
        let Some(st) = hidhide::load_state() else { return };
        let Some(exe) = HidHideCli::locate() else {
            log::warn("Etat HidHide residuel trouve mais HidHideCLI introuvable.");
            return;
        };
        let (ok, l) = hidhide::restore(&HidHideCli::new(exe), &st);
        if ok {
            hidhide::clear_state();
            log::warn(reason.to_string());
        } else {
            log::error(format!("Restauration HidHide incomplete : {l}"));
        }
    }

    fn do_probe(&self) {
        let guard = guard_path();
        if !guard.exists() {
            return;
        }
        let r = run_capture(&guard, "--probe", 3000);
        if !r.started || !r.out.contains("end") {
            self.update(|s| s.probe_valid = false);
            return;
        }
        let mut slots = Vec::new();
        for line in r.out.lines() {
            let line = line.trim();
            let Some(rest) = line.strip_prefix("slot=") else { continue };
            let mut it = rest.split_whitespace();
            let Some(slot) = it.next().and_then(|s| s.parse::<i32>().ok()) else { continue };
            let hex = |s: Option<&str>, k: &str| s.and_then(|s| s.strip_prefix(k)).and_then(|h| u16::from_str_radix(h, 16).ok());
            let (vid, pid) = (hex(it.next(), "vid="), hex(it.next(), "pid="));
            slots.push(match (vid, pid) {
                (Some(vid), Some(pid)) => SlotProbe { slot, vid_pid_known: true, vid, pid },
                _ => SlotProbe { slot, ..Default::default() },
            });
        }
        // Identifiant generique (045E:02FF) : le modele est lu dans les noeuds PnP (scan hors temps reel).
        let pnp: Vec<PnpDevice> = if slots.iter().any(|p| p.vid_pid_known && p.vid == VID_MICROSOFT && p.pid == PID_XBOX_GIP_GENERIC) {
            scan_xbox_pnp_devices()
        } else {
            Vec::new()
        };
        self.update(|s| {
            s.probe_valid = true;
            s.elite_visible_to_games = false;
            s.virtual_visible_to_games = false;
            s.other_visible_to_games = 0;
            for p in &slots {
                let d = if p.vid_pid_known { resolve_model(p.vid, p.pid, &pnp).0 } else { None };
                if p.slot == s.virtual_slot {
                    s.virtual_visible_to_games = true; // par slot verifie : une vraie manette 360 a le meme PID
                } else if d.is_some_and(|d| d.is_elite2) {
                    s.elite_visible_to_games = true;
                } else {
                    s.other_visible_to_games += 1;
                }
            }
            s.probe = slots;
        });
    }
}

#[allow(dead_code)]
fn _unused() -> Option<&'static et_core::device::DeviceDescriptor> {
    find_descriptor(0, 0)
}
