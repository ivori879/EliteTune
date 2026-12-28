//! GET HTTPS via WinHTTP (proxy systeme, certificats Windows). TLS 1.2 / 1.3 seulement,
//! redirections suivies mais jamais de HTTPS vers HTTP.

use std::sync::atomic::{AtomicBool, Ordering};

use windows::core::PCWSTR;
use windows::Win32::Foundation::GetLastError;
use windows::Win32::Networking::WinHttp::*;

use super::util::wide;

struct HInternet(*mut core::ffi::c_void);

impl Drop for HInternet {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe {
                let _ = WinHttpCloseHandle(self.0);
            }
        }
    }
}

pub struct HttpError(pub String);

/// GET `url`. `sink` recoit les octets (false = arret). Renvoie le code HTTP (Ok(200) quand tout est
/// lu), ou Err(message) pour un echec reseau. Au-dela de `max_bytes` : refus.
pub fn get(
    url: &str,
    github_api: bool,
    max_bytes: u64,
    cancel: &AtomicBool,
    mut sink: impl FnMut(&[u8]) -> bool,
) -> Result<u32, HttpError> {
    if !url.starts_with("https://") {
        return Err(HttpError("Adresse non HTTPS refusée.".into()));
    }
    let wurl = wide(url);
    let mut host = vec![0u16; 256];
    let mut path = vec![0u16; 2048];
    let mut extra = vec![0u16; 2048];
    let mut uc = URL_COMPONENTS {
        dwStructSize: std::mem::size_of::<URL_COMPONENTS>() as u32,
        lpszHostName: windows::core::PWSTR(host.as_mut_ptr()),
        dwHostNameLength: 256,
        lpszUrlPath: windows::core::PWSTR(path.as_mut_ptr()),
        dwUrlPathLength: 2048,
        lpszExtraInfo: windows::core::PWSTR(extra.as_mut_ptr()),
        dwExtraInfoLength: 2048,
        ..Default::default()
    };
    unsafe {
        if WinHttpCrackUrl(&wurl[..wurl.len() - 1], 0, &mut uc).is_err() || uc.nScheme != WINHTTP_INTERNET_SCHEME_HTTPS {
            return Err(HttpError("Adresse invalide.".into()));
        }
        let ua = wide(format!("EliteTune-Updater/{}", env!("CARGO_PKG_VERSION")));
        let mut session = HInternet(WinHttpOpen(PCWSTR(ua.as_ptr()), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, PCWSTR::null(), PCWSTR::null(), 0));
        if session.0.is_null() {
            // Windows < 8.1 : proxy par defaut.
            session = HInternet(WinHttpOpen(PCWSTR(ua.as_ptr()), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, PCWSTR::null(), PCWSTR::null(), 0));
        }
        if session.0.is_null() {
            return Err(HttpError("WinHTTP indisponible.".into()));
        }
        let _ = WinHttpSetTimeouts(session.0, 10000, 10000, 15000, 30000);
        let mut proto: u32 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if WinHttpSetOption(Some(session.0), WINHTTP_OPTION_SECURE_PROTOCOLS, Some(&proto.to_ne_bytes())).is_err() {
            proto = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            let _ = WinHttpSetOption(Some(session.0), WINHTTP_OPTION_SECURE_PROTOCOLS, Some(&proto.to_ne_bytes()));
        }
        let conn = HInternet(WinHttpConnect(session.0, PCWSTR(host.as_ptr()), uc.nPort, 0));
        if conn.0.is_null() {
            return Err(HttpError("Connexion impossible.".into()));
        }
        let object = {
            let mut o: Vec<u16> = path.iter().copied().take_while(|&c| c != 0).collect();
            o.extend(extra.iter().copied().take_while(|&c| c != 0));
            o.push(0);
            o
        };
        let verb = wide("GET");
        let req = HInternet(WinHttpOpenRequest(conn.0, PCWSTR(verb.as_ptr()), PCWSTR(object.as_ptr()), PCWSTR::null(), PCWSTR::null(), std::ptr::null(), WINHTTP_FLAG_SECURE));
        if req.0.is_null() {
            return Err(HttpError("Requête impossible.".into()));
        }
        // Redirections suivies (GitHub renvoie les fichiers depuis son CDN), jamais vers HTTP.
        let redir: u32 = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        let _ = WinHttpSetOption(Some(req.0), WINHTTP_OPTION_REDIRECT_POLICY, Some(&redir.to_ne_bytes()));
        let headers = if github_api {
            "Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
        } else {
            "Accept: application/octet-stream\r\n"
        };
        let h: Vec<u16> = headers.encode_utf16().collect();
        if WinHttpSendRequest(req.0, Some(&h), None, 0, 0, 0).is_err() || WinHttpReceiveResponse(req.0, std::ptr::null_mut()).is_err() {
            let e = GetLastError().0;
            return Err(HttpError(match e {
                ERROR_WINHTTP_SECURE_FAILURE => "Certificat HTTPS refusé.".into(),
                ERROR_WINHTTP_TIMEOUT => "Délai dépassé : pas de réponse de GitHub.".into(),
                _ => "Pas de connexion à GitHub (réseau indisponible ?).".into(),
            }));
        }
        let mut status: u32 = 0;
        let mut len = 4u32;
        let _ = WinHttpQueryHeaders(
            req.0,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            PCWSTR::null(),
            Some(&mut status as *mut u32 as *mut _),
            &mut len,
            std::ptr::null_mut(),
        );
        if status != 200 {
            return Ok(status);
        }
        let mut buf = vec![0u8; 64 * 1024];
        let mut total: u64 = 0;
        loop {
            if cancel.load(Ordering::Relaxed) {
                return Err(HttpError("Annulé.".into()));
            }
            let mut got = 0u32;
            if WinHttpReadData(req.0, buf.as_mut_ptr() as *mut _, buf.len() as u32, &mut got).is_err() {
                return Err(HttpError("Téléchargement interrompu.".into()));
            }
            if got == 0 {
                break;
            }
            total += got as u64;
            if total > max_bytes {
                return Err(HttpError("Réponse plus grande que prévu : refusée.".into()));
            }
            if !sink(&buf[..got as usize]) {
                return Err(HttpError("Écriture impossible.".into()));
            }
        }
        Ok(200)
    }
}
