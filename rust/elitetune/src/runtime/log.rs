//! Journal en memoire (thread-safe), exportable en fichier texte. Jamais en boucle depuis le thread
//! temps reel : seulement sur evenements (connexion, deconnexion, erreur).

use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use std::time::Instant;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LogLevel {
    Info,
    Warn,
    Error,
}

impl LogLevel {
    pub fn name(self) -> &'static str {
        match self {
            LogLevel::Info => "INFO",
            LogLevel::Warn => "WARN",
            LogLevel::Error => "ERROR",
        }
    }
}

#[derive(Clone, Debug)]
pub struct LogEntry {
    /// Secondes depuis le lancement.
    pub t: f64,
    pub level: LogLevel,
    pub msg: String,
}

struct Inner {
    entries: Vec<LogEntry>,
    generation: u64,
}

struct Log {
    t0: Instant,
    inner: Mutex<Inner>,
}

const MAX: usize = 2000;

fn log() -> &'static Log {
    static L: OnceLock<Log> = OnceLock::new();
    L.get_or_init(|| Log { t0: Instant::now(), inner: Mutex::new(Inner { entries: Vec::new(), generation: 0 }) })
}

pub fn add(level: LogLevel, msg: impl Into<String>) {
    let l = log();
    let t = l.t0.elapsed().as_secs_f64();
    let mut g = l.inner.lock().unwrap_or_else(|e| e.into_inner());
    if g.entries.len() >= MAX {
        g.entries.drain(..MAX / 4);
    }
    g.entries.push(LogEntry { t, level, msg: msg.into() });
    g.generation += 1;
}

pub fn info(msg: impl Into<String>) {
    add(LogLevel::Info, msg);
}
pub fn warn(msg: impl Into<String>) {
    add(LogLevel::Warn, msg);
}
pub fn error(msg: impl Into<String>) {
    add(LogLevel::Error, msg);
}

pub fn snapshot() -> Vec<LogEntry> {
    log().inner.lock().unwrap_or_else(|e| e.into_inner()).entries.clone()
}

pub fn generation() -> u64 {
    log().inner.lock().unwrap_or_else(|e| e.into_inner()).generation
}

/// Horodatage local « AAAAMMJJ_HHMMSS » (heure Windows).
pub fn local_stamp(sep_date: &str, sep_mid: &str, sep_time: &str) -> String {
    let t = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
    format!(
        "{:04}{sep_date}{:02}{sep_date}{:02}{sep_mid}{:02}{sep_time}{:02}{sep_time}{:02}",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond
    )
}

/// Ecrit le journal ; renvoie le chemin ecrit (None si echec).
pub fn export_to_dir(dir: &Path) -> Option<PathBuf> {
    std::fs::create_dir_all(dir).ok()?;
    let path = dir.join(format!("EliteTune_{}.log", local_stamp("", "_", "")));
    let mut text = String::new();
    for e in snapshot() {
        text += &format!("[{:10.3}] {:<5} {}\n", e.t, e.level.name(), e.msg);
    }
    std::fs::write(&path, text).ok()?;
    Some(path)
}
