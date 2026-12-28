//! Pilotage de HidHide via son outil officiel HidHideCLI.exe (interface documentee :
//! https://docs.nefarius.at/projects/HidHide/CLI-Usage/). Pas d'IOCTL bricole : uniquement les
//! commandes publiques du CLI.
//!
//! Session de masquage reversible. Regle : on ne touche qu'a ce qu'on ajoute. Avant toute
//! modification, l'intention (etat d'origine + ajouts prevus) est ecrite sur disque ; la restauration
//! ne retire que nos ajouts et remet le cloak dans son etat d'origine. Une configuration HidHide
//! preexistante (DS4Windows...) est donc preservee, meme apres un plantage (processus garde-fou).

use std::path::{Path, PathBuf};

use et_core::device::{find_descriptor, parse_vid_pid};
use et_core::hidhide::{equals_no_case, parse_cli_list, parse_gaming_json, HidHideDevice};
use serde_json::{json, Value};

use super::pnp::scan_xbox_pnp_devices;
use super::util::{app_data_dir, run_capture, ProcResult};

pub struct HidHideCli {
    exe: PathBuf,
}

impl HidHideCli {
    pub fn locate() -> Option<PathBuf> {
        let base = std::env::var_os("ProgramFiles").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("C:\\Program Files"));
        let base = base.join("Nefarius Software Solutions").join("HidHide");
        [base.join("HidHideCLI.exe"), base.join("x64").join("HidHideCLI.exe")].into_iter().find(|p| p.exists())
    }

    pub fn new(exe: PathBuf) -> Self {
        Self { exe }
    }

    pub fn path(&self) -> &Path {
        &self.exe
    }

    pub fn run(&self, args: &str) -> ProcResult {
        run_capture(&self.exe, args, 8000)
    }

    /// None = echec.
    pub fn cloak_state(&self) -> (Option<bool>, ProcResult) {
        let r = self.run("--cloak-state");
        let st = if !r.started {
            None
        } else if r.out.contains("--cloak-on") {
            Some(true)
        } else if r.out.contains("--cloak-off") {
            Some(false)
        } else {
            None
        };
        (st, r)
    }

    pub fn hidden_devices(&self) -> Vec<String> {
        parse_cli_list(&self.run("--dev-list").out, "dev-hide")
    }

    pub fn registered_apps(&self) -> Vec<String> {
        parse_cli_list(&self.run("--app-list").out, "app-reg")
    }

    pub fn gaming_devices(&self) -> Result<Vec<HidHideDevice>, String> {
        let r = self.run("--dev-gaming");
        if !r.started {
            return Err("HidHideCLI ne démarre pas".into());
        }
        parse_gaming_json(&r.out)
    }

    fn simple(&self, args: &str) -> (bool, String) {
        let r = self.run(args);
        (r.started && !r.timed_out && r.exit_code == 0, r.out)
    }

    pub fn hide(&self, p: &str) -> (bool, String) {
        self.simple(&format!("--dev-hide \"{p}\""))
    }
    pub fn unhide(&self, p: &str) -> (bool, String) {
        self.simple(&format!("--dev-unhide \"{p}\""))
    }
    pub fn app_reg(&self, p: &str) -> (bool, String) {
        self.simple(&format!("--app-reg \"{p}\""))
    }
    pub fn app_unreg(&self, p: &str) -> (bool, String) {
        self.simple(&format!("--app-unreg \"{p}\""))
    }
    pub fn cloak(&self, on: bool) -> (bool, String) {
        self.simple(if on { "--cloak-on" } else { "--cloak-off" })
    }
}

// --- Session de masquage --------------------------------------------------------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct CloakState {
    pub cloak_was_on: bool,
    pub app_path: String,
    pub app_added: bool,
    pub added_devices: Vec<String>,
}

pub fn state_file() -> PathBuf {
    app_data_dir().join("cloak_state.json")
}

pub fn save_state(s: &CloakState) -> bool {
    let j = json!({
        "version": 1,
        "cloakWasOn": s.cloak_was_on,
        "appPath": s.app_path,
        "appAdded": s.app_added,
        "addedDevices": s.added_devices,
    });
    let file = state_file();
    let tmp = file.with_extension("json.tmp");
    // Remplacement atomique : l'intention est sur disque entiere, ou pas du tout.
    std::fs::write(&tmp, serde_json::to_string_pretty(&j).unwrap_or_default()).is_ok() && std::fs::rename(&tmp, &file).is_ok()
}

pub fn load_state() -> Option<CloakState> {
    let text = std::fs::read_to_string(state_file()).ok()?;
    let j: Value = serde_json::from_str(&text).ok()?;
    let o = j.as_object()?;
    Some(CloakState {
        cloak_was_on: o.get("cloakWasOn").and_then(Value::as_bool).unwrap_or(false),
        app_path: o.get("appPath").and_then(Value::as_str).unwrap_or_default().to_string(),
        app_added: o.get("appAdded").and_then(Value::as_bool).unwrap_or(false),
        added_devices: o
            .get("addedDevices")
            .and_then(Value::as_array)
            .map(|a| a.iter().filter_map(|d| d.as_str().map(str::to_string)).collect())
            .unwrap_or_default(),
    })
}

pub fn clear_state() {
    let _ = std::fs::remove_file(state_file());
}

fn contains_no_case(v: &[String], x: &str) -> bool {
    v.iter().any(|s| equals_no_case(s, x))
}

fn is_elite_path(path: &str) -> bool {
    let vp = parse_vid_pid(path);
    vp.ok && find_descriptor(vp.vid, vp.pid).is_some_and(|d| d.is_elite2)
}

fn add_unique(v: &mut Vec<String>, x: &str) {
    if !x.is_empty() && !contains_no_case(v, x) {
        v.push(x.to_string());
    }
}

/// Chemins a masquer pour les Elite Series 2 presentes : noeud HID, conteneur USB et noeud XUSB
/// (necessaire pour les manettes XInput selon la doc HidHide). Renvoie (chemins, journal).
pub fn elite_device_paths(cli: &HidHideCli) -> (Vec<String>, String) {
    let mut paths = Vec::new();
    let mut log = String::new();
    match cli.gaming_devices() {
        Ok(devs) => {
            for d in devs {
                if !(is_elite_path(&d.instance_path) || is_elite_path(&d.base_container_path) || is_elite_path(&d.xusb_path)) {
                    continue;
                }
                add_unique(&mut paths, &d.instance_path);
                add_unique(&mut paths, &d.base_container_path);
                add_unique(&mut paths, &d.xusb_path);
            }
        }
        Err(e) => log += &format!("--dev-gaming : {e}. "),
    }
    // Complement / repli : noeuds PnP de l'Elite vus par SetupAPI.
    for p in scan_xbox_pnp_devices() {
        if p.desc.is_some_and(|d| d.is_elite2) {
            add_unique(&mut paths, &p.instance_id);
        }
    }
    (paths, log)
}

pub struct ApplyResult {
    pub ok: bool,
    pub error: String,
    pub state: CloakState,
}

fn head(s: &str) -> String {
    s.chars().take(200).collect()
}

pub fn apply(cli: &HidHideCli, app_path: &str, devices: &[String]) -> ApplyResult {
    let mut r = ApplyResult { ok: false, error: String::new(), state: CloakState::default() };
    let (cloak_on, raw) = cli.cloak_state();
    let Some(cloak_on) = cloak_on else {
        r.error = if raw.elevation_required {
            "HidHide exige les droits administrateur".into()
        } else if !raw.started {
            "HidHideCLI ne démarre pas".into()
        } else {
            format!("État HidHide illisible : {}", head(&raw.out))
        };
        return r;
    };
    let hidden = cli.hidden_devices();
    let apps = cli.registered_apps();
    let s = &mut r.state;
    s.cloak_was_on = cloak_on;
    s.app_path = app_path.to_string();
    s.app_added = !contains_no_case(&apps, app_path);
    for d in devices {
        if !contains_no_case(&hidden, d) {
            s.added_devices.push(d.clone());
        }
    }
    // Intention ecrite AVANT de modifier quoi que ce soit.
    if !save_state(s) {
        r.error = format!("Impossible d'écrire l'état de restauration ({})", state_file().display());
        return r;
    }
    let mut ok = true;
    if s.app_added {
        let (k, out) = cli.app_reg(app_path);
        if !k {
            r.error = format!("--app-reg a échoué : {}", head(&out));
            ok = false;
        }
    }
    for d in &s.added_devices {
        if !ok {
            break;
        }
        let (k, out) = cli.hide(d);
        if !k {
            r.error = format!("--dev-hide a échoué pour {d} : {}", head(&out));
            ok = false;
        }
    }
    if ok && !s.cloak_was_on {
        let (k, out) = cli.cloak(true);
        if !k {
            r.error = format!("--cloak-on a échoué : {}", head(&out));
            ok = false;
        }
    }
    if ok && cli.cloak_state().0 != Some(true) {
        r.error = "Le masquage n'est pas actif après --cloak-on".into();
        ok = false;
    }
    if !ok {
        let _ = restore(cli, s);
        clear_state();
        return r;
    }
    r.ok = true;
    r
}

/// Renvoie (ok, journal).
pub fn restore(cli: &HidHideCli, s: &CloakState) -> (bool, String) {
    let mut ok = true;
    let mut log = String::new();
    // Ordre inverse : d'abord rendre la manette visible.
    if !s.cloak_was_on && !cli.cloak(false).0 {
        ok = false;
        log += "--cloak-off a échoué. ";
    }
    for d in &s.added_devices {
        if !cli.unhide(d).0 {
            ok = false;
            log += &format!("--dev-unhide a échoué : {d}. ");
        }
    }
    if s.app_added && !s.app_path.is_empty() && !cli.app_unreg(&s.app_path).0 {
        ok = false;
        log += "--app-unreg a échoué. ";
    }
    (ok, log)
}
