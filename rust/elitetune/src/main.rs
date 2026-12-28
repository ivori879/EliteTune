//! EliteTune : reglage logiciel des sticks de la Xbox Elite Series 2 sous Windows.
//! Point d'entree : instance unique, fenetre egui, raccourci d'urgence Ctrl+Alt+B, puis, a la
//! fermeture, relance administrateur ou installeur de mise a jour.

#![windows_subsystem = "windows"]


use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex};

use windows::core::{w, PCWSTR};
use windows::Win32::Foundation::{CloseHandle, HANDLE, LPARAM, WAIT_TIMEOUT, WPARAM};
use windows::Win32::System::Threading::{CreateMutexW, GetCurrentThreadId, ReleaseMutex, WaitForSingleObject};
use windows::Win32::UI::Input::KeyboardAndMouse::{RegisterHotKey, UnregisterHotKey, MOD_ALT, MOD_CONTROL, MOD_NOREPEAT};
use windows::Win32::UI::WindowsAndMessaging::{GetMessageW, MessageBoxW, PostThreadMessageW, MB_ICONINFORMATION, MB_ICONWARNING, MSG, WM_HOTKEY, WM_QUIT};

use elitetune::ui::app::{App, BypassHandle, ExitAction};
use elitetune::{runtime, sys};

const HOTKEY_BYPASS: i32 = 1;

/// Thread du raccourci Ctrl+Alt+B : RegisterHotKey sans fenetre, messages recus sur ce thread.
/// Fonctionne meme quand EliteTune est en arriere-plan (en jeu).
fn spawn_hotkey_thread(handle: BypassHandle, thread_id: Arc<AtomicU32>) {
    std::thread::Builder::new()
        .name("EliteTune raccourci".into())
        .spawn(move || unsafe {
            thread_id.store(GetCurrentThreadId(), Ordering::SeqCst);
            if RegisterHotKey(None, HOTKEY_BYPASS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'B' as u32).is_err() {
                runtime::log::warn("Raccourci Ctrl+Alt+B indisponible (deja utilise par une autre application).");
                return;
            }
            let mut msg = MSG::default();
            while GetMessageW(&mut msg, None, 0, 0).as_bool() {
                if msg.message == WM_HOTKEY && msg.wParam.0 == HOTKEY_BYPASS as usize {
                    handle.fire();
                }
            }
            let _ = UnregisterHotKey(None, HOTKEY_BYPASS);
        })
        .expect("thread du raccourci");
}

/// Taille de depart : 1500 x 920 points, ramenee a 94 % de la zone de travail (barre des taches
/// exclue) pour ne jamais deborder sur un ecran 1080p.
fn initial_size() -> egui::Vec2 {
    use windows::Win32::Foundation::RECT;
    use windows::Win32::UI::HiDpi::GetDpiForSystem;
    use windows::Win32::UI::WindowsAndMessaging::{SystemParametersInfoW, SPI_GETWORKAREA, SYSTEM_PARAMETERS_INFO_UPDATE_FLAGS};
    let mut wa = RECT::default();
    let scale = unsafe { GetDpiForSystem() } as f32 / 96.0;
    let ok = unsafe { SystemParametersInfoW(SPI_GETWORKAREA, 0, Some(&mut wa as *mut RECT as *mut _), SYSTEM_PARAMETERS_INFO_UPDATE_FLAGS(0)) }.is_ok();
    let (mut w, mut h) = (1500.0f32, 920.0f32);
    if ok && scale > 0.0 {
        w = w.min((wa.right - wa.left) as f32 / scale * 0.94);
        h = h.min((wa.bottom - wa.top) as f32 / scale * 0.94);
    }
    egui::vec2(w, h)
}

fn main() {
    // Instance unique : deux EliteTune se disputeraient HidHide et la manette virtuelle. Meme nom de
    // verrou que la version C++ : les deux versions s'excluent aussi entre elles.
    let relaunched = std::env::args().any(|a| a == "--relaunched");
    let mutex: Option<HANDLE> = unsafe { CreateMutexW(None, false, w!("Local\\EliteTune.SingleInstance")) }.ok();
    if let Some(m) = mutex {
        if unsafe { WaitForSingleObject(m, if relaunched { 10_000 } else { 0 }) } == WAIT_TIMEOUT {
            unsafe {
                MessageBoxW(None, w!("EliteTune est déjà ouvert."), w!("EliteTune"), MB_ICONINFORMATION);
            }
            return;
        }
    }

    let exit = Arc::new(Mutex::new(ExitAction::default()));
    let fired = Arc::new(AtomicBool::new(false));
    let hotkey_tid = Arc::new(AtomicU32::new(0));
    let size = initial_size();
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title("EliteTune — Elite Series 2")
            .with_inner_size(size)
            .with_min_inner_size([1180.0_f32.min(size.x), 680.0_f32.min(size.y)])
            .with_icon(app_icon()),
        centered: true,
        persist_window: false,
        ..Default::default()
    };
    let (exit2, fired2, tid2) = (exit.clone(), fired.clone(), hotkey_tid.clone());
    let result = eframe::run_native(
        "EliteTune",
        options,
        Box::new(move |cc| {
            let app = App::new(cc, exit2, fired2);
            spawn_hotkey_thread(app.bypass_handle(&cc.egui_ctx), tid2);
            Ok(Box::new(app))
        }),
    );
    // L'application est detruite a ce stade : HidHide restaure, sortie retiree, session sauvegardee,
    // thread temps reel arrete.
    let tid = hotkey_tid.load(Ordering::SeqCst);
    if tid != 0 {
        unsafe {
            let _ = PostThreadMessageW(tid, WM_QUIT, WPARAM(0), LPARAM(0));
        }
    }
    if let Err(e) = result {
        let msg = sys::util::wide(format!("Impossible d'ouvrir la fenêtre d'EliteTune : {e}"));
        unsafe {
            MessageBoxW(None, PCWSTR(msg.as_ptr()), w!("EliteTune"), MB_ICONWARNING);
        }
    }

    let action = std::mem::take(&mut *exit.lock().unwrap());
    if action.relaunch_admin {
        relaunch_elevated();
    }
    if let Some(installer) = action.installer {
        // L'installeur est lance seulement maintenant, EliteTune etant ferme. On libere le verrou
        // d'instance unique pour que l'installeur (AppMutex) ne croie pas l'application ouverte.
        if let Some(m) = mutex {
            unsafe {
                let _ = ReleaseMutex(m);
                let _ = CloseHandle(m);
            }
        }
        if let Err(err) = runtime::updater::Updater::run_installer(&installer) {
            let msg = sys::util::wide(format!(
                "La mise à jour n'a pas pu être lancée : {err}\nRelancez EliteTune ; l'installeur reste dans\n{}",
                installer.parent().map(|p| p.display().to_string()).unwrap_or_default()
            ));
            unsafe {
                MessageBoxW(None, PCWSTR(msg.as_ptr()), w!("EliteTune"), MB_ICONWARNING);
            }
        }
    }
}

fn relaunch_elevated() {
    use windows::Win32::UI::Shell::{ShellExecuteExW, SHELLEXECUTEINFOW};
    use windows::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;
    let exe = sys::util::wide(sys::util::exe_path());
    let verb = sys::util::wide("runas");
    let params = sys::util::wide("--relaunched");
    let mut sei = SHELLEXECUTEINFOW {
        cbSize: std::mem::size_of::<SHELLEXECUTEINFOW>() as u32,
        lpVerb: PCWSTR(verb.as_ptr()),
        lpFile: PCWSTR(exe.as_ptr()),
        lpParameters: PCWSTR(params.as_ptr()),
        nShow: SW_SHOWNORMAL.0,
        ..Default::default()
    };
    if unsafe { ShellExecuteExW(&mut sei) }.is_err() {
        runtime::log::warn("Relance en administrateur annulee.");
    }
}

/// Icone de la fenetre : le logo EliteTune dessine a la volee (carre vert citron, anneau et point).
fn app_icon() -> egui::IconData {
    let n = 64usize;
    let mut rgba = vec![0u8; n * n * 4];
    let c = (n as f32 - 1.0) * 0.5;
    for y in 0..n {
        for x in 0..n {
            let (dx, dy) = (x as f32 - c, y as f32 - c);
            let d = (dx * dx + dy * dy).sqrt();
            // Carre arrondi (rayon 12) vert citron, anneau sombre (r 18,5 +- 2,2) et point central (r 6,4).
            let qx = (dx.abs() - (c - 12.0)).max(0.0);
            let qy = (dy.abs() - (c - 12.0)).max(0.0);
            let inside = (qx * qx + qy * qy).sqrt() <= 12.0;
            let dark = (d - 18.5).abs() <= 2.2 || d <= 6.4;
            let i = (y * n + x) * 4;
            if inside {
                let (r, g, b) = if dark { (0x10, 0x10, 0x12) } else { (0xA3, 0xE6, 0x35) };
                rgba[i..i + 4].copy_from_slice(&[r, g, b, 255]);
            }
        }
    }
    egui::IconData { rgba, width: n as u32, height: n as u32 }
}
