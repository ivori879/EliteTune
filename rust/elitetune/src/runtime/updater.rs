//! Mises a jour depuis GitHub Releases (HTTPS uniquement, WinHTTP).
//!  1. Verification : GET api.github.com/repos/<depot>/releases/latest, comparee a la version courante.
//!  2. Telechargement dans %LOCALAPPDATA%\EliteTune\updates, taille et SHA-256 verifies (empreinte
//!     publiee par GitHub ou fichier .sha256). Un fichier non conforme est supprime.
//!  3. L'installation est lancee par main APRES la fermeture complete d'EliteTune (HidHide restaure,
//!     sortie retiree) : voir `run_installer`.
//! Tout se fait sur un thread a part : l'interface ne bloque jamais. Rien n'est envoye a GitHub hormis
//! la requete elle-meme (en-tete User-Agent « EliteTune-Updater/<version> »).

use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use et_core::update_info::{self, compare, parse_latest_release, parse_sha_file, valid_repo, ReleaseInfo, Version};
use sha2::{Digest, Sha256};

use super::log;
use crate::sys::http;
use crate::sys::util::{app_data_dir, wide};

const MAX_JSON: u64 = 2 * 1024 * 1024;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum UpdateState {
    NotConfigured,
    #[default]
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Ready,
    Error,
}

#[derive(Clone, Debug, Default)]
pub struct UpdateStatus {
    pub state: UpdateState,
    /// Erreur ou precision, en francais.
    pub message: String,
    /// Valide a partir de Available.
    pub release: ReleaseInfo,
    pub received: u64,
    pub total: u64,
    /// Valide en Ready.
    pub installer: PathBuf,
    pub checked_once: bool,
}

struct Shared {
    st: Mutex<UpdateStatus>,
    cancel: AtomicBool,
    busy: AtomicBool,
}

pub struct Updater {
    repo: String,
    current: Version,
    sh: Arc<Shared>,
    worker: Mutex<Option<JoinHandle<()>>>,
}

fn status_message(code: u32) -> String {
    match code {
        404 => "Aucune version publiée sur ce dépôt (ou dépôt introuvable / privé).".into(),
        403 | 429 => "GitHub limite les requêtes : réessayez dans une heure.".into(),
        _ => format!("Réponse inattendue de GitHub (HTTP {code})."),
    }
}

fn fetch_text(url: &str, api: bool, max: u64, cancel: &AtomicBool) -> Result<(u32, String), String> {
    let mut body = Vec::new();
    let code = http::get(url, api, max, cancel, |b| {
        body.extend_from_slice(b);
        true
    })
    .map_err(|e| e.0)?;
    Ok((code, String::from_utf8_lossy(&body).into_owned()))
}

impl Updater {
    pub fn new(repo: &str, current: Version) -> Self {
        let mut st = UpdateStatus::default();
        if !valid_repo(repo) {
            st.state = UpdateState::NotConfigured;
            st.message = "Aucune source de mise à jour configurée dans cette version.".into();
        }
        Self { repo: repo.into(), current, sh: Arc::new(Shared { st: Mutex::new(st), cancel: AtomicBool::new(false), busy: AtomicBool::new(false) }), worker: Mutex::new(None) }
    }

    pub fn repo(&self) -> &str {
        &self.repo
    }

    pub fn status(&self) -> UpdateStatus {
        self.sh.st.lock().unwrap().clone()
    }

    pub fn busy(&self) -> bool {
        self.sh.busy.load(Ordering::SeqCst)
    }

    fn start(&self, job: fn(&Shared, &str, Version)) {
        if self.sh.busy.swap(true, Ordering::SeqCst) {
            return;
        }
        let mut w = self.worker.lock().unwrap();
        if let Some(h) = w.take() {
            let _ = h.join();
        }
        let (sh, repo, cur) = (self.sh.clone(), self.repo.clone(), self.current);
        *w = Some(std::thread::spawn(move || {
            job(&sh, &repo, cur);
            sh.busy.store(false, Ordering::SeqCst);
        }));
    }

    /// Sans effet si une operation est en cours.
    pub fn check_async(&self) {
        if matches!(self.status().state, UpdateState::NotConfigured | UpdateState::Downloading) {
            return;
        }
        self.start(do_check);
    }

    /// Depuis Available.
    pub fn download_async(&self) {
        if self.status().state != UpdateState::Available {
            return;
        }
        self.start(do_download);
    }

    pub fn download_dir() -> PathBuf {
        let d = app_data_dir().join("updates");
        let _ = std::fs::create_dir_all(&d);
        d
    }

    /// Supprime les installeurs telecharges restants.
    pub fn cleanup_old_downloads() {
        let d = app_data_dir().join("updates");
        if let Ok(it) = std::fs::read_dir(d) {
            for e in it.flatten() {
                let _ = std::fs::remove_file(e.path());
            }
        }
    }

    /// Lance l'installeur en mode silencieux (fenetre de progression visible) et lui demande de
    /// relancer EliteTune a la fin. A appeler une fois l'application fermee.
    pub fn run_installer(installer: &Path) -> Result<(), String> {
        use windows::Win32::UI::Shell::{ShellExecuteExW, SEE_MASK_NOASYNC, SHELLEXECUTEINFOW};
        use windows::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;
        if !installer.is_file() {
            return Err("Installeur introuvable.".into());
        }
        // /SILENT : fenetre de progression, pas d'assistant. Le mode et le dossier de l'installation
        // existante sont repris. Aucun pilote n'est installe en mode silencieux.
        let verb = wide("open");
        let file = wide(installer);
        let params = wide("/SILENT /SP- /SUPPRESSMSGBOXES /NORESTART /RELAUNCH=1");
        let mut sei = SHELLEXECUTEINFOW {
            cbSize: std::mem::size_of::<SHELLEXECUTEINFOW>() as u32,
            fMask: SEE_MASK_NOASYNC,
            lpVerb: windows::core::PCWSTR(verb.as_ptr()),
            lpFile: windows::core::PCWSTR(file.as_ptr()),
            lpParameters: windows::core::PCWSTR(params.as_ptr()),
            nShow: SW_SHOWNORMAL.0,
            ..Default::default()
        };
        unsafe { ShellExecuteExW(&mut sei) }.map_err(|e| {
            if e.code() == windows::Win32::Foundation::ERROR_CANCELLED.to_hresult() {
                "Élévation refusée.".to_string()
            } else {
                "Lancement de l'installeur impossible.".to_string()
            }
        })
    }
}

impl Drop for Updater {
    /// Annule et attend le thread.
    fn drop(&mut self) {
        self.sh.cancel.store(true, Ordering::SeqCst);
        if let Some(h) = self.worker.lock().unwrap().take() {
            let _ = h.join();
        }
    }
}

fn set(sh: &Shared, s: UpdateState, msg: String) {
    let mut g = sh.st.lock().unwrap();
    g.state = s;
    g.message = msg;
}

fn do_check(sh: &Shared, repo: &str, current: Version) {
    set(sh, UpdateState::Checking, String::new());
    let res = fetch_text(&format!("https://api.github.com/repos/{repo}/releases/latest"), true, MAX_JSON, &sh.cancel);
    sh.st.lock().unwrap().checked_once = true;
    let (code, body) = match res {
        Ok(x) => x,
        Err(e) => {
            log::warn(format!("Mise à jour : vérification échouée ({e})."));
            set(sh, UpdateState::Error, e);
            return;
        }
    };
    if code == 404 {
        // « latest » ignore les pre-versions : on regarde s'il en existe une pour expliquer le 404.
        if let Ok((200, list)) = fetch_text(&format!("https://api.github.com/repos/{repo}/releases?per_page=5"), true, MAX_JSON, &sh.cancel) {
            if serde_json::from_str::<serde_json::Value>(&list).ok().and_then(|v| v.as_array().map(|a| !a.is_empty())).unwrap_or(false) {
                let m = "Une publication existe mais elle est marquée pré-version : GitHub ne la propose pas comme dernière version. \
                         Sur GitHub, modifiez-la et décochez « Set as a pre-release »."
                    .to_string();
                log::warn(format!("Mise à jour : {m}"));
                set(sh, UpdateState::Error, m);
                return;
            }
        }
    }
    if code != 200 {
        let m = status_message(code);
        log::warn(format!("Mise à jour : vérification échouée ({m})."));
        set(sh, UpdateState::Error, m);
        return;
    }
    let pr = parse_latest_release(&body, repo);
    if !pr.ok {
        log::warn(format!("Mise à jour : {}", pr.error));
        set(sh, UpdateState::Error, pr.error);
        return;
    }
    let mut g = sh.st.lock().unwrap();
    let newer = compare(&pr.info.version, &current) > 0;
    if newer {
        log::info(format!("Mise à jour disponible : {}.", pr.info.version));
    }
    g.release = pr.info;
    g.state = if newer { UpdateState::Available } else { UpdateState::UpToDate };
    g.message.clear();
}

fn do_download(sh: &Shared, _repo: &str, _current: Version) {
    let rel = {
        let mut g = sh.st.lock().unwrap();
        g.state = UpdateState::Downloading;
        g.message.clear();
        g.received = 0;
        g.total = g.release.asset_size;
        g.release.clone()
    };
    // Empreinte attendue : fournie par GitHub, sinon fichier .sha256 de la publication.
    let expected = if !rel.sha256.is_empty() {
        rel.sha256.clone()
    } else {
        match fetch_text(&rel.sha_asset_url, false, 4096, &sh.cancel) {
            Ok((200, text)) => match parse_sha_file(&text) {
                Some(h) => h,
                None => return set(sh, UpdateState::Available, "Fichier d'empreinte illisible : téléchargement refusé.".into()),
            },
            Ok((code, _)) => return set(sh, UpdateState::Available, status_message(code)),
            Err(e) => return set(sh, UpdateState::Available, e),
        }
    };
    // Nom de fichier local : uniquement le nom (pas de chemin venu du reseau).
    let name = Path::new(&rel.asset_name).file_name().map(|n| n.to_string_lossy().into_owned()).filter(|n| !n.is_empty()).unwrap_or_else(|| "EliteTune-Setup.exe".into());
    let dir = Updater::download_dir();
    let part = dir.join(format!("{name}.part"));
    let fin = dir.join(&name);
    let _ = std::fs::remove_file(&part);
    let Ok(mut out) = std::fs::File::create(&part) else {
        return set(sh, UpdateState::Available, format!("Impossible d'écrire dans {}.", dir.display()));
    };
    let mut hasher = Sha256::new();
    let mut got: u64 = 0;
    let res = http::get(&rel.asset_url, false, rel.asset_size, &sh.cancel, |b| {
        hasher.update(b);
        got += b.len() as u64;
        sh.st.lock().unwrap().received = got;
        out.write_all(b).is_ok()
    });
    drop(out);
    let fail = |m: String| {
        let _ = std::fs::remove_file(&part);
        log::warn(format!("Mise à jour : {m}"));
        set(sh, UpdateState::Available, m);
    };
    match res {
        Err(e) => return fail(e.0),
        Ok(200) => {}
        Ok(code) => return fail(status_message(code)),
    }
    if got != rel.asset_size {
        return fail("Taille du fichier reçu incorrecte : supprimé.".into());
    }
    let actual: String = hasher.finalize().iter().map(|b| format!("{b:02x}")).collect();
    if actual != expected {
        return fail("Empreinte SHA-256 différente de celle publiée : fichier supprimé.".into());
    }
    let _ = std::fs::remove_file(&fin);
    if std::fs::rename(&part, &fin).is_err() {
        return fail("Impossible de finaliser le fichier téléchargé.".into());
    }
    log::info(format!("Mise à jour {} téléchargée, SHA-256 vérifié ({}…).", rel.version, &actual[..12]));
    let mut g = sh.st.lock().unwrap();
    g.installer = fin;
    g.state = UpdateState::Ready;
    g.message.clear();
}

#[allow(dead_code)]
fn _unused(v: &Version) -> String {
    update_info::parse_version(&v.to_string()).map(|x| x.to_string()).unwrap_or_default()
}
