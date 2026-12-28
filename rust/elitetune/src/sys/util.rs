//! Petits utilitaires systeme : chaines larges, chemins, droits, services, processus avec capture.
//! Jamais depuis le thread temps reel.

use std::ffi::OsStr;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

use windows::core::{PCWSTR, PWSTR};
use windows::Win32::Foundation::{CloseHandle, GetLastError, SetHandleInformation, ERROR_ELEVATION_REQUIRED, HANDLE, HANDLE_FLAG_INHERIT, WAIT_OBJECT_0};
use windows::Win32::Security::{GetTokenInformation, TokenElevation, SECURITY_ATTRIBUTES, TOKEN_ELEVATION, TOKEN_QUERY};
use windows::Win32::Storage::FileSystem::ReadFile;
use windows::Win32::System::Pipes::{CreatePipe, PeekNamedPipe};
use windows::Win32::System::Services::{CloseServiceHandle, OpenSCManagerW, OpenServiceW, SC_MANAGER_CONNECT, SERVICE_QUERY_STATUS};
use windows::Win32::System::SystemInformation::GetTickCount64;
use windows::Win32::System::Threading::{
    CreateProcessW, GetCurrentProcess, GetExitCodeProcess, OpenProcessToken, TerminateProcess, WaitForSingleObject,
    CREATE_NO_WINDOW, PROCESS_INFORMATION, STARTF_USESTDHANDLES, STARTUPINFOW,
};
use windows::Win32::UI::Shell::ShellExecuteW;
use windows::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;

/// Chaine terminee par un zero, pour les API « W ».
pub fn wide(s: impl AsRef<OsStr>) -> Vec<u16> {
    s.as_ref().encode_wide().chain(std::iter::once(0)).collect()
}

/// Tampon UTF-16 (jusqu'au premier zero) -> String.
pub fn from_wide(buf: &[u16]) -> String {
    let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    std::ffi::OsString::from_wide(&buf[..end]).to_string_lossy().into_owned()
}

pub fn exe_path() -> PathBuf {
    std::env::current_exe().unwrap_or_default()
}

pub fn exe_dir() -> PathBuf {
    exe_path().parent().map(Path::to_path_buf).unwrap_or_default()
}

/// %LOCALAPPDATA%\EliteTune (cree si besoin).
pub fn app_data_dir() -> PathBuf {
    let base = std::env::var_os("LOCALAPPDATA").map(PathBuf::from).unwrap_or_else(exe_dir);
    let dir = base.join("EliteTune");
    let _ = std::fs::create_dir_all(&dir);
    dir
}

pub fn is_process_elevated() -> bool {
    unsafe {
        let mut tok = HANDLE::default();
        if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut tok).is_err() {
            return false;
        }
        let mut e = TOKEN_ELEVATION::default();
        let mut len = 0u32;
        let ok = GetTokenInformation(
            tok,
            TokenElevation,
            Some(&mut e as *mut _ as *mut _),
            std::mem::size_of::<TOKEN_ELEVATION>() as u32,
            &mut len,
        )
        .is_ok()
            && e.TokenIsElevated != 0;
        let _ = CloseHandle(tok);
        ok
    }
}

pub fn is_service_installed(name: &str) -> bool {
    unsafe {
        let Ok(scm) = OpenSCManagerW(PCWSTR::null(), PCWSTR::null(), SC_MANAGER_CONNECT) else { return false };
        let n = wide(name);
        let found = match OpenServiceW(scm, PCWSTR(n.as_ptr()), SERVICE_QUERY_STATUS) {
            Ok(svc) => {
                let _ = CloseServiceHandle(svc);
                true
            }
            Err(_) => false,
        };
        let _ = CloseServiceHandle(scm);
        found
    }
}

/// Ouvre un fichier, un dossier ou une adresse avec le programme associe.
pub fn shell_open(target: impl AsRef<OsStr>) {
    let t = wide(target);
    let verb = wide("open");
    unsafe {
        ShellExecuteW(None, PCWSTR(verb.as_ptr()), PCWSTR(t.as_ptr()), PCWSTR::null(), PCWSTR::null(), SW_SHOWNORMAL);
    }
}

#[derive(Clone, Debug, Default)]
pub struct ProcResult {
    pub started: bool,
    pub timed_out: bool,
    /// ERROR_ELEVATION_REQUIRED (740).
    pub elevation_required: bool,
    pub exit_code: u32,
    /// stdout + stderr, converti en UTF-8.
    pub out: String,
}

/// La sortie console peut etre en UTF-16 (wcout en mode _O_U16TEXT) ou en page OEM.
fn decode_console(raw: &[u8]) -> String {
    let zeros = raw.iter().skip(1).step_by(2).filter(|&&b| b == 0).count();
    if raw.len() >= 4 && zeros * 4 >= raw.len() {
        let off = if raw.len() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE { 2 } else { 0 };
        let w: Vec<u16> = raw[off..].chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        return String::from_utf16_lossy(&w);
    }
    // Chemins de peripheriques et mots-cles en ASCII : une lecture tolerante suffit.
    String::from_utf8_lossy(raw).into_owned()
}

/// Lance `exe args` sans fenetre et capture sa sortie (8 s par defaut au plus).
pub fn run_capture(exe: &Path, args: &str, timeout_ms: u64) -> ProcResult {
    let mut r = ProcResult::default();
    unsafe {
        let sa = SECURITY_ATTRIBUTES { nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32, lpSecurityDescriptor: std::ptr::null_mut(), bInheritHandle: true.into() };
        let (mut rd, mut wr) = (HANDLE::default(), HANDLE::default());
        if CreatePipe(&mut rd, &mut wr, Some(&sa), 0).is_err() {
            return r;
        }
        let _ = SetHandleInformation(rd, HANDLE_FLAG_INHERIT.0, windows::Win32::Foundation::HANDLE_FLAGS(0));
        let si = STARTUPINFOW {
            cb: std::mem::size_of::<STARTUPINFOW>() as u32,
            dwFlags: STARTF_USESTDHANDLES,
            hStdOutput: wr,
            hStdError: wr,
            ..Default::default()
        };
        let mut cmd = wide(format!("\"{}\" {}", exe.display(), args));
        let mut pi = PROCESS_INFORMATION::default();
        let ok = CreateProcessW(PCWSTR::null(), PWSTR(cmd.as_mut_ptr()), None, None, true, CREATE_NO_WINDOW, None, PCWSTR::null(), &si, &mut pi);
        let create_err = if ok.is_err() { GetLastError() } else { windows::Win32::Foundation::WIN32_ERROR(0) };
        let _ = CloseHandle(wr);
        if ok.is_err() {
            let _ = CloseHandle(rd);
            r.elevation_required = create_err == ERROR_ELEVATION_REQUIRED;
            return r;
        }
        r.started = true;
        let mut raw = Vec::new();
        let mut buf = [0u8; 4096];
        let t0 = GetTickCount64();
        loop {
            let mut avail = 0u32;
            while PeekNamedPipe(rd, None, 0, None, Some(&mut avail), None).is_ok() && avail > 0 {
                let mut got = 0u32;
                if ReadFile(rd, Some(&mut buf), Some(&mut got), None).is_err() || got == 0 {
                    break;
                }
                raw.extend_from_slice(&buf[..got as usize]);
            }
            if WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0 {
                let mut got = 0u32;
                while ReadFile(rd, Some(&mut buf), Some(&mut got), None).is_ok() && got > 0 {
                    raw.extend_from_slice(&buf[..got as usize]);
                }
                break;
            }
            if GetTickCount64() - t0 > timeout_ms {
                let _ = TerminateProcess(pi.hProcess, 1);
                r.timed_out = true;
                break;
            }
        }
        let mut code = 0u32;
        let _ = GetExitCodeProcess(pi.hProcess, &mut code);
        r.exit_code = code;
        let _ = CloseHandle(pi.hThread);
        let _ = CloseHandle(pi.hProcess);
        let _ = CloseHandle(rd);
        r.out = decode_console(&raw);
    }
    r
}

/// Horloge haute resolution (QueryPerformanceCounter).
pub fn qpc() -> i64 {
    let mut c = 0i64;
    unsafe {
        let _ = windows::Win32::System::Performance::QueryPerformanceCounter(&mut c);
    }
    c
}

pub fn qpc_freq() -> f64 {
    let mut f = 0i64;
    unsafe {
        let _ = windows::Win32::System::Performance::QueryPerformanceFrequency(&mut f);
    }
    f as f64
}
