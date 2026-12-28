//! Profils sur disque (%LOCALAPPDATA%\EliteTune\profiles) et session (reglages en cours, apparence).

use std::path::{Path, PathBuf};

use et_core::profile::{self, Profile, FORMAT_VERSION, SCHEMA_NAME};
use serde_json::{json, Value};

use super::log;
use crate::sys::util::app_data_dir;

#[derive(Clone, Debug, Default)]
pub struct ProfileEntry {
    pub path: PathBuf,
    pub p: Profile,
    pub ok: bool,
    pub error: String,
    pub warnings: Vec<String>,
    /// Format d'origine si le fichier vient d'etre migre (0 : aucune migration).
    pub migrated_from: i64,
}

#[derive(Clone, Debug)]
pub struct Session {
    pub engine_enabled: bool,
    /// Verifier les mises a jour au demarrage (desactive par defaut).
    pub check_updates: bool,
    /// Apparence : dark, light, black, system.
    pub theme: String,
    /// Echelle de l'interface, en % de l'echelle Windows (80 a 175).
    pub ui_scale_pct: i32,
    /// Nom du fichier du profil charge (vide : aucun).
    pub active_file: String,
    pub working: Profile,
}

impl Default for Session {
    fn default() -> Self {
        Self { engine_enabled: false, check_updates: false, theme: "dark".into(), ui_scale_pct: 100, active_file: String::new(), working: Profile::default() }
    }
}

pub fn dir() -> PathBuf {
    let d = app_data_dir().join("profiles");
    let _ = std::fs::create_dir_all(&d);
    d
}

pub fn path_for(name: &str) -> PathBuf {
    dir().join(format!("{}.json", profile::safe_file_name(name)))
}

fn read_text(file: &Path) -> Option<String> {
    let bytes = std::fs::read(file).ok()?;
    let bytes = bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(&bytes); // BOM UTF-8 (fichier edite a la main)
    Some(String::from_utf8_lossy(bytes).into_owned())
}

/// Ecriture atomique : fichier temporaire puis remplacement sur le meme volume.
pub fn write_text_atomic(file: &Path, text: &str) -> bool {
    let mut tmp = file.as_os_str().to_owned();
    tmp.push(".tmp");
    let tmp = PathBuf::from(tmp);
    std::fs::write(&tmp, text).is_ok() && std::fs::rename(&tmp, file).is_ok()
}

pub fn load(file: &Path) -> ProfileEntry {
    let mut e = ProfileEntry { path: file.to_path_buf(), ..Default::default() };
    let Some(text) = read_text(file) else {
        e.error = "fichier illisible".into();
        return e;
    };
    if text.len() > 1 << 20 {
        e.error = "fichier trop grand pour un profil".into();
        return e;
    }
    let r = profile::from_json(&text, &mut e.p);
    e.ok = r.ok;
    e.error = r.error;
    e.warnings = r.warnings;
    if e.ok && e.p.name.is_empty() {
        e.p.name = file.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
    }
    // Migration automatique (format 1 de 1.0.0 / 1.0.1 -> format courant), seulement si la lecture
    // n'a rien corrige. L'original est garde une fois a cote (.v1.bak) : retour arriere possible.
    if e.ok && r.source_version < FORMAT_VERSION && e.warnings.is_empty() {
        let mut bak = file.as_os_str().to_owned();
        bak.push(format!(".v{}.bak", r.source_version));
        let bak = PathBuf::from(bak);
        let copied = bak.exists() || std::fs::copy(file, &bak).is_ok();
        if copied && write_text_atomic(file, &profile::to_json(&e.p)) {
            e.migrated_from = r.source_version;
            log::info(format!(
                "Profil « {} » migre du format {} vers {} (schema {}) ; original garde : {}",
                e.p.name,
                r.source_version,
                FORMAT_VERSION,
                SCHEMA_NAME,
                bak.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()
            ));
        }
    }
    e
}

/// Tries par nom, fichiers illisibles inclus (ok = false).
pub fn list() -> Vec<ProfileEntry> {
    let mut v: Vec<ProfileEntry> = std::fs::read_dir(dir())
        .map(|it| {
            it.flatten()
                .map(|de| de.path())
                .filter(|p| p.is_file() && p.extension().is_some_and(|x| x.eq_ignore_ascii_case("json")))
                .map(|p| load(&p))
                .collect()
        })
        .unwrap_or_default();
    let key = |e: &ProfileEntry| {
        if e.ok { e.p.name.clone() } else { e.path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default() }.to_lowercase()
    };
    v.sort_by_key(key);
    v
}

pub fn save(file: &Path, p: &Profile) -> Result<(), String> {
    if write_text_atomic(file, &profile::to_json(p)) {
        Ok(())
    } else {
        Err(format!("écriture impossible : {}", file.display()))
    }
}

fn session_file() -> PathBuf {
    app_data_dir().join("session.json")
}

/// Ok(None) : premiere utilisation. Err : fichier illisible (reglages par defaut).
pub fn load_session() -> Result<Option<Session>, String> {
    let Some(text) = read_text(&session_file()) else { return Ok(None) };
    let j: Value = match serde_json::from_str(&text) {
        Ok(v) => v,
        Err(_) => return Err("session.json illisible : réglages par défaut".into()),
    };
    let Some(working) = j.get("working").filter(|w| w.is_object()) else {
        return Err("session.json illisible : réglages par défaut".into());
    };
    let mut w = Profile::default();
    let r = profile::from_json(&working.to_string(), &mut w);
    if !r.ok {
        return Err(format!("session.json : {}", r.error));
    }
    let b = |k: &str| j.get(k).and_then(Value::as_bool).unwrap_or(false);
    let mut s = Session { working: w, engine_enabled: b("engineEnabled"), check_updates: b("checkUpdates"), ..Default::default() };
    if let Some(a) = j.get("activeFile").and_then(Value::as_str) {
        s.active_file = a.to_string();
    }
    if let Some(t) = j.get("theme").and_then(Value::as_str) {
        s.theme = t.to_string();
    }
    if let Some(p) = j.get("uiScalePct").and_then(Value::as_i64) {
        s.ui_scale_pct = (p as i32).clamp(80, 175);
    }
    Ok(Some(s))
}

pub fn save_session(s: &Session) -> bool {
    let working: Value = serde_json::from_str(&profile::to_json(&s.working)).unwrap_or(Value::Null);
    let j = json!({
        "version": 1,
        "engineEnabled": s.engine_enabled,
        "activeFile": s.active_file,
        "checkUpdates": s.check_updates,
        "theme": s.theme,
        "uiScalePct": s.ui_scale_pct,
        "working": working,
    });
    write_text_atomic(&session_file(), &serde_json::to_string_pretty(&j).unwrap_or_default())
}
