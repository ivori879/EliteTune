//! Boites de dialogue Windows (profils) et corbeille.

use std::path::{Path, PathBuf};

use windows::core::{PCWSTR, PWSTR};
use windows::Win32::UI::Controls::Dialogs::{
    GetOpenFileNameW, GetSaveFileNameW, OFN_FILEMUSTEXIST, OFN_NOCHANGEDIR, OFN_OVERWRITEPROMPT, OFN_PATHMUSTEXIST, OPENFILENAMEW,
};
use windows::Win32::UI::Shell::{SHFileOperationW, FOF_ALLOWUNDO, FOF_NOCONFIRMATION, FOF_NOERRORUI, FOF_SILENT, FO_DELETE, SHFILEOPSTRUCTW};
use windows::Win32::UI::Input::KeyboardAndMouse::GetActiveWindow;

use super::util::{from_wide, wide};

/// Ouverture / enregistrement d'un profil JSON. None si annule.
pub fn profile_file_dialog(save: bool, default_name: &str) -> Option<PathBuf> {
    let mut buf = vec![0u16; 260];
    for (i, c) in default_name.encode_utf16().take(259).enumerate() {
        buf[i] = c;
    }
    let filter: Vec<u16> = "Profils EliteTune (*.json)\0*.json\0Tous les fichiers (*.*)\0*.*\0\0".encode_utf16().collect();
    let ext = wide("json");
    let mut ofn = OPENFILENAMEW {
        lStructSize: std::mem::size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: unsafe { GetActiveWindow() },
        lpstrFilter: PCWSTR(filter.as_ptr()),
        lpstrFile: PWSTR(buf.as_mut_ptr()),
        nMaxFile: buf.len() as u32,
        lpstrDefExt: PCWSTR(ext.as_ptr()),
        Flags: OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | if save { OFN_OVERWRITEPROMPT } else { OFN_FILEMUSTEXIST },
        ..Default::default()
    };
    let ok = unsafe { if save { GetSaveFileNameW(&mut ofn) } else { GetOpenFileNameW(&mut ofn) } }.as_bool();
    ok.then(|| PathBuf::from(from_wide(&buf)))
}

/// Mise a la corbeille (recuperable). Err(message) en cas d'echec.
pub fn move_to_recycle_bin(file: &Path) -> Result<(), String> {
    let mut from: Vec<u16> = file.as_os_str().encode_wide_vec();
    from.push(0);
    from.push(0); // double zero final exige par SHFileOperation
    let mut op = SHFILEOPSTRUCTW {
        wFunc: FO_DELETE,
        pFrom: PCWSTR(from.as_ptr()),
        fFlags: (FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT).0 as u16,
        ..Default::default()
    };
    let rc = unsafe { SHFileOperationW(&mut op) };
    if rc != 0 || op.fAnyOperationsAborted.as_bool() {
        return Err(format!("mise à la corbeille impossible (code {rc})"));
    }
    Ok(())
}

trait EncodeWideVec {
    fn encode_wide_vec(&self) -> Vec<u16>;
}

impl EncodeWideVec for std::ffi::OsStr {
    fn encode_wide_vec(&self) -> Vec<u16> {
        use std::os::windows::ffi::OsStrExt;
        self.encode_wide().collect()
    }
}
