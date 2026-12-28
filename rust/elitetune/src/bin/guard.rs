//! EliteTuneGuard.exe : garde-fou et sonde.
//!
//!   --watch <pid>   attend la fin du processus EliteTune (normale ou plantage), puis restaure
//!                   HidHide si un etat de masquage subsiste.
//!   --restore       restaure immediatement (meme logique).
//!   --probe         affiche les slots XInput visibles par CE processus. Le garde-fou n'est pas
//!                   autorise dans HidHide : il voit donc exactement ce que voit un jeu.
//!
//! Ne lit et n'ecrit rien d'autre que l'etat de restauration d'EliteTune.

use std::io::Write;

use elitetune::runtime::log::local_stamp;
use elitetune::sys::hidhide::{clear_state, load_state, restore, HidHideCli};
use elitetune::sys::util::app_data_dir;
use elitetune::sys::xinput::probe_slots;
use windows::Win32::Foundation::CloseHandle;
use windows::Win32::System::Threading::{OpenProcess, WaitForSingleObject, INFINITE, PROCESS_SYNCHRONIZE};

fn guard_log(msg: &str) {
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(app_data_dir().join("guard.log")) {
        let _ = writeln!(f, "{}  {msg}", local_stamp("-", " ", ":"));
    }
}

fn restore_if_needed(reason: &str) -> i32 {
    let Some(s) = load_state() else { return 0 }; // rien a restaurer (arret propre)
    let Some(exe) = HidHideCli::locate() else {
        guard_log(&format!("{reason} : état présent mais HidHideCLI introuvable"));
        return 2;
    };
    let (ok, log) = restore(&HidHideCli::new(exe), &s);
    if ok {
        clear_state();
        guard_log(&format!("{reason} : HidHide restauré"));
        0
    } else {
        guard_log(&format!("{reason} : restauration partielle - {log}"));
        3
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let cmd = args.get(1).map(String::as_str).unwrap_or("");
    let code = match cmd {
        "--probe" => {
            let mut out = std::io::stdout().lock();
            for p in probe_slots() {
                if p.vid_pid_known {
                    let _ = writeln!(out, "slot={} vid={:04X} pid={:04X}", p.slot, p.vid, p.pid);
                } else {
                    let _ = writeln!(out, "slot={} vid=? pid=?", p.slot);
                }
            }
            let _ = writeln!(out, "end");
            0
        }
        "--watch" if args.len() >= 3 => {
            let pid: u32 = args[2].parse().unwrap_or(0);
            if let Ok(h) = unsafe { OpenProcess(PROCESS_SYNCHRONIZE, false, pid) } {
                unsafe {
                    WaitForSingleObject(h, INFINITE);
                    let _ = CloseHandle(h);
                }
            }
            restore_if_needed("Fin d'EliteTune détectée")
        }
        "--restore" => restore_if_needed("Restauration manuelle"),
        _ => {
            println!("Usage : EliteTuneGuard --watch <pid> | --restore | --probe");
            1
        }
    };
    std::process::exit(code);
}
