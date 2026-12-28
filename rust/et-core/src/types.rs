//! Types de base du coeur. Aucune dependance Windows : ce crate reste compilable et testable seul.

/// Masques de boutons, identiques a la disposition XInput (`XINPUT_GAMEPAD_*`).
pub mod btn {
    pub const DPAD_UP: u16 = 0x0001;
    pub const DPAD_DOWN: u16 = 0x0002;
    pub const DPAD_LEFT: u16 = 0x0004;
    pub const DPAD_RIGHT: u16 = 0x0008;
    pub const MENU: u16 = 0x0010; // « Start »
    pub const VIEW: u16 = 0x0020; // « Back »
    pub const LS: u16 = 0x0040;
    pub const RS: u16 = 0x0080;
    pub const LB: u16 = 0x0100;
    pub const RB: u16 = 0x0200;
    pub const A: u16 = 0x1000;
    pub const B: u16 = 0x2000;
    pub const X: u16 = 0x4000;
    pub const Y: u16 = 0x8000;
}

/// Etat brut tel que lu sur la source, avant tout traitement. Y positif = haut (convention XInput).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RawState {
    pub lx: i16,
    pub ly: i16,
    pub rx: i16,
    pub ry: i16,
    pub lt: u8,
    pub rt: u8,
    pub buttons: u16,
    /// Compteur de changement d'etat fourni par la source.
    pub packet: u32,
    /// Horodatage (ticks QueryPerformanceCounter).
    pub qpc: i64,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vec2 {
    pub x: f32,
    pub y: f32,
}

impl Vec2 {
    pub const fn new(x: f32, y: f32) -> Self {
        Self { x, y }
    }
}

/// int16 -> [-1, 1] sans asymetrie : -32768 -> -1, +32767 -> +1.
#[inline]
pub fn normalize_axis(v: i16) -> f32 {
    if v >= 0 {
        v as f32 / 32767.0
    } else {
        v as f32 / 32768.0
    }
}

#[inline]
pub fn normalize_stick(x: i16, y: i16) -> Vec2 {
    Vec2::new(normalize_axis(x), normalize_axis(y))
}

#[inline]
pub fn magnitude(v: Vec2) -> f32 {
    (v.x * v.x + v.y * v.y).sqrt()
}

/// Angle en degres dans [0, 360), 0 = droite, sens trigonometrique.
#[inline]
pub fn angle_deg(v: Vec2) -> f32 {
    if v.x == 0.0 && v.y == 0.0 {
        return 0.0;
    }
    let a = v.y.atan2(v.x) * 57.295_779_513_082_32_f32;
    if a < 0.0 {
        a + 360.0
    } else {
        a
    }
}
