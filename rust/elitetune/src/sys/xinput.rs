//! Source XInput 1.4 (pilote Microsoft, aucune installation requise). En USB, l'Elite Series 2
//! passe par xboxgip.sys ; XInput est la voie documentee pour la lire. Lecture seule : aucune
//! ecriture vers la manette (hormis les vibrations demandees par un jeu, via la sortie virtuelle).

use et_core::device::{find_descriptor, BatteryInfo, BatteryKind, DeviceDescriptor};
use et_core::RawState;
use windows::core::{s, PCSTR};
use windows::Win32::Foundation::ERROR_SUCCESS;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress, LoadLibraryW};
use windows::Win32::UI::Input::XboxController::{
    XInputGetBatteryInformation, XInputGetState, XInputSetState, BATTERY_DEVTYPE_GAMEPAD, BATTERY_TYPE_ALKALINE,
    BATTERY_TYPE_DISCONNECTED, BATTERY_TYPE_NIMH, BATTERY_TYPE_WIRED, XINPUT_BATTERY_INFORMATION, XINPUT_CAPABILITIES,
    XINPUT_STATE, XINPUT_VIBRATION, XUSER_MAX_COUNT,
};

use super::util::qpc;

#[derive(Clone, Debug, Default)]
pub struct DeviceInfo {
    /// Ex. « XInput 1.4 ».
    pub backend: String,
    /// Index utilisateur XInput (0..3).
    pub slot: i32,
    pub vid_pid_known: bool,
    pub vid: u16,
    pub pid: u16,
    pub product_version: u16,
    /// Comment VID/PID ont ete obtenus.
    pub id_method: String,
    /// None = manette non repertoriee.
    pub desc: Option<&'static DeviceDescriptor>,
}

/// Structure renvoyee par XInputGetCapabilitiesEx (ordinal 108 de xinput1_4.dll). Fonction non
/// documentee mais en LECTURE SEULE, utilisee notamment par SDL pour obtenir VID/PID par slot.
#[repr(C)]
#[derive(Default)]
struct XInputCapsEx {
    caps: XINPUT_CAPABILITIES,
    vendor_id: u16,
    product_id: u16,
    product_version: u16,
    unk1: u16,
    unk2: u32,
}

type GetCapsExFn = unsafe extern "system" fn(u32, u32, u32, *mut XInputCapsEx) -> u32;

fn get_caps_ex() -> Option<GetCapsExFn> {
    unsafe {
        let name = super::util::wide("xinput1_4.dll");
        let h = GetModuleHandleW(windows::core::PCWSTR(name.as_ptr()))
            .or_else(|_| LoadLibraryW(windows::core::PCWSTR(name.as_ptr())))
            .ok()?;
        let p = GetProcAddress(h, PCSTR(108usize as *const u8))?;
        Some(std::mem::transmute::<unsafe extern "system" fn() -> isize, GetCapsExFn>(p))
    }
}

pub fn get_state(slot: u32) -> Option<XINPUT_STATE> {
    let mut s = XINPUT_STATE::default();
    (unsafe { XInputGetState(slot, &mut s) } == ERROR_SUCCESS.0).then_some(s)
}

pub fn set_vibration(slot: i32, large: u16, small: u16) {
    if !(0..4).contains(&slot) {
        return;
    }
    let mut v = XINPUT_VIBRATION { wLeftMotorSpeed: large, wRightMotorSpeed: small };
    unsafe {
        XInputSetState(slot as u32, &mut v);
    }
}

pub struct XInputSource {
    caps_ex: Option<GetCapsExFn>,
    slot: i32,
    excluded: i32,
    info: DeviceInfo,
}

impl Default for XInputSource {
    fn default() -> Self {
        Self { caps_ex: get_caps_ex(), slot: -1, excluded: -1, info: DeviceInfo::default() }
    }
}

impl XInputSource {
    pub const NAME: &'static str = "XInput 1.4";

    pub fn info(&self) -> DeviceInfo {
        self.info.clone()
    }

    /// Slot a ne jamais lire (celui de notre propre manette virtuelle).
    pub fn set_excluded_slot(&mut self, slot: i32) {
        self.excluded = slot;
    }

    pub fn query(&self, slot: i32) -> DeviceInfo {
        let mut inf = DeviceInfo { backend: Self::NAME.into(), slot, ..Default::default() };
        if let Some(f) = self.caps_ex {
            let mut c = XInputCapsEx::default();
            if unsafe { f(1, slot as u32, 0, &mut c) } == ERROR_SUCCESS.0 {
                inf.vid_pid_known = true;
                inf.vid = c.vendor_id;
                inf.pid = c.product_id;
                inf.product_version = c.product_version;
                inf.id_method = "XInputGetCapabilitiesEx (lecture seule)".into();
            }
        }
        if !inf.vid_pid_known {
            inf.id_method = "indisponible (voir liste PnP)".into();
        }
        inf.desc = if inf.vid_pid_known { find_descriptor(inf.vid, inf.pid) } else { None };
        inf
    }

    /// Cherche une manette ; prefere une Elite Series 2. Peut etre lent (ms).
    pub fn open(&mut self) -> bool {
        let mut best: Option<DeviceInfo> = None;
        for slot in 0..XUSER_MAX_COUNT as i32 {
            if slot == self.excluded || get_state(slot as u32).is_none() {
                continue;
            }
            let inf = self.query(slot);
            let is_elite = inf.desc.is_some_and(|d| d.is_elite2);
            let best_elite = best.as_ref().and_then(|b| b.desc).is_some_and(|d| d.is_elite2);
            if best.is_none() || (is_elite && !best_elite) {
                best = Some(inf);
            }
        }
        match best {
            Some(b) => {
                self.slot = b.slot;
                self.info = b;
                true
            }
            None => false,
        }
    }

    /// Lit l'etat courant ; None = manette perdue (il faudra rappeler `open`).
    pub fn read(&mut self) -> Option<RawState> {
        if self.slot < 0 || self.slot == self.excluded {
            self.slot = -1;
            return None;
        }
        let Some(s) = get_state(self.slot as u32) else {
            self.slot = -1;
            return None;
        };
        let g = s.Gamepad;
        Some(RawState {
            lx: g.sThumbLX,
            ly: g.sThumbLY,
            rx: g.sThumbRX,
            ry: g.sThumbRY,
            lt: g.bLeftTrigger,
            rt: g.bRightTrigger,
            buttons: g.wButtons.0,
            packet: s.dwPacketNumber,
            qpc: qpc(),
        })
    }
}

/// Ce que voit le processus appelant sur les 4 slots XInput. Execute par le garde-fou (non autorise
/// dans HidHide) = ce que voit un jeu.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SlotProbe {
    pub slot: i32,
    pub vid_pid_known: bool,
    pub vid: u16,
    pub pid: u16,
}

pub fn probe_slots() -> Vec<SlotProbe> {
    let src = XInputSource::default();
    (0..XUSER_MAX_COUNT as i32)
        .filter(|&slot| get_state(slot as u32).is_some())
        .map(|slot| {
            let inf = src.query(slot);
            SlotProbe { slot, vid_pid_known: inf.vid_pid_known, vid: inf.vid, pid: inf.pid }
        })
        .collect()
}

/// Niveau de batterie rapporte par XInput (utile surtout en Bluetooth). Ne pas appeler depuis le
/// thread temps reel (appel systeme, quelques dizaines de µs).
pub fn query_battery(slot: i32) -> BatteryInfo {
    let mut b = BatteryInfo::default();
    if !(0..4).contains(&slot) {
        return b;
    }
    let mut bi = XINPUT_BATTERY_INFORMATION::default();
    if unsafe { XInputGetBatteryInformation(slot as u32, BATTERY_DEVTYPE_GAMEPAD, &mut bi) } != ERROR_SUCCESS.0 {
        return b;
    }
    b.ok = true;
    b.kind = match bi.BatteryType {
        t if t == BATTERY_TYPE_DISCONNECTED => BatteryKind::Disconnected,
        t if t == BATTERY_TYPE_WIRED => BatteryKind::Wired,
        t if t == BATTERY_TYPE_ALKALINE => BatteryKind::Alkaline,
        t if t == BATTERY_TYPE_NIMH => BatteryKind::NiMH,
        _ => BatteryKind::Unknown,
    };
    if matches!(b.kind, BatteryKind::Alkaline | BatteryKind::NiMH | BatteryKind::Unknown) {
        b.level = bi.BatteryLevel.0 as i32; // BATTERY_LEVEL_EMPTY (0) .. BATTERY_LEVEL_FULL (3)
    }
    b
}

#[allow(dead_code)]
const _UNUSED: PCSTR = s!("");
