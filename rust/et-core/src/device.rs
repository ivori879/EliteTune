//! Table des manettes connues, lecture des identifiants materiels Windows et deduction du modele.
//! Pur (aucun appel systeme) : teste. L'enumeration PnP elle-meme est dans l'application.

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Transport {
    #[default]
    Unknown,
    Usb,
    Bluetooth,
}

impl Transport {
    pub fn name(self) -> &'static str {
        match self {
            Transport::Usb => "USB",
            Transport::Bluetooth => "Bluetooth",
            Transport::Unknown => "?",
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub struct DeviceDescriptor {
    pub name: &'static str,
    pub vid: u16,
    pub pid: u16,
    pub transport: Transport,
    /// Cible principale, profils et UI optimises.
    pub is_elite2: bool,
    /// Palettes arriere (non exposees par XInput).
    pub has_paddles: bool,
    /// PID confirme en conditions reelles par le projet.
    pub verified: bool,
}

pub const VID_MICROSOFT: u16 = 0x045E;
/// Identifiant generique que XInput renvoie pour les manettes Xbox One / Series / Elite branchees en
/// USB avec le pilote Xbox actuel de Windows (xboxgip) : le modele reel n'est lisible que dans les
/// noeuds PnP.
pub const PID_XBOX_GIP_GENERIC: u16 = 0x02FF;
/// Aussi la manette virtuelle ViGEm.
pub const PID_XBOX360: u16 = 0x028E;

const fn d(name: &'static str, pid: u16, transport: Transport, is_elite2: bool, has_paddles: bool) -> DeviceDescriptor {
    DeviceDescriptor { name, vid: VID_MICROSOFT, pid, transport, is_elite2, has_paddles, verified: false }
}

// « verified » passe a true uniquement apres test sur materiel reel.
static KNOWN: [DeviceDescriptor; 12] = [
    d("Xbox Elite Series 2", 0x0B00, Transport::Usb, true, true),
    d("Xbox Elite Series 2", 0x0B05, Transport::Bluetooth, true, true),
    d("Xbox Elite Series 2", 0x0B22, Transport::Bluetooth, true, true),
    d("Xbox Elite (Series 1)", 0x02E3, Transport::Usb, false, true),
    d("Xbox One", 0x02DD, Transport::Usb, false, false),
    d("Xbox One S", 0x02EA, Transport::Usb, false, false),
    d("Xbox One S", 0x02FD, Transport::Bluetooth, false, false),
    d("Xbox One S", 0x0B20, Transport::Bluetooth, false, false),
    d("Xbox Series X|S", 0x0B12, Transport::Usb, false, false),
    d("Xbox Series X|S", 0x0B13, Transport::Bluetooth, false, false),
    d("Xbox 360", PID_XBOX360, Transport::Usb, false, false),
    d("Manette Xbox (pilote Windows générique)", PID_XBOX_GIP_GENERIC, Transport::Usb, false, false),
];

pub fn find_descriptor(vid: u16, pid: u16) -> Option<&'static DeviceDescriptor> {
    KNOWN.iter().find(|k| k.vid == vid && k.pid == pid)
}

// --- Identifiants materiels -------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VidPid {
    pub vid: u16,
    pub pid: u16,
    pub ok: bool,
}

fn starts_with_no_case(s: &[u8], at: usize, key: &[u8]) -> bool {
    at + key.len() <= s.len() && s[at..at + key.len()].iter().zip(key).all(|(a, b)| a.to_ascii_uppercase() == *b)
}

/// Cherche KEY_xxxx ou KEY&[xx]xxxx ; renvoie les 16 bits de poids faible.
fn find_hex_field(s: &[u8], key: &[u8]) -> Option<u16> {
    let mut i = 0;
    while i + key.len() + 1 < s.len() {
        if starts_with_no_case(s, i, key) {
            let sep = s[i + key.len()];
            if sep == b'_' || sep == b'&' {
                let mut v: u32 = 0;
                let mut digits = 0;
                let mut j = i + key.len() + 1;
                while j < s.len() && digits < 8 {
                    let Some(h) = (s[j] as char).to_digit(16) else { break };
                    v = (v << 4) | h;
                    j += 1;
                    digits += 1;
                }
                if digits >= 4 {
                    return Some((v & 0xFFFF) as u16);
                }
            }
        }
        i += 1;
    }
    None
}

/// Extraction VID/PID depuis un identifiant materiel Windows. Formats geres :
/// `USB\VID_045E&PID_0B00&...`, `HID\VID_045E&PID_0B00&IG_00`,
/// `BTHLEDEVICE\{...}_Dev_VID&02045e_PID&0b13_REV&0509` (Bluetooth LE),
/// `HID\{00001124-...}_VID&0002045e_PID&0b05` (Bluetooth classique).
/// Le prefixe 02 / 0002 (source du VID = Bluetooth SIG) est ignore : seuls les 16 bits bas comptent.
pub fn parse_vid_pid(hwid: &str) -> VidPid {
    let s = hwid.as_bytes();
    match (find_hex_field(s, b"VID"), find_hex_field(s, b"PID")) {
        (Some(vid), Some(pid)) => VidPid { vid, pid, ok: true },
        _ => VidPid::default(),
    }
}

/// Bus deduit d'un identifiant d'instance ou materiel (sert quand le PID n'est pas dans la table).
pub fn transport_from_hwid(id: &str) -> Transport {
    let s = id.as_bytes();
    let has = |key: &[u8]| (0..=s.len().saturating_sub(key.len())).any(|i| starts_with_no_case(s, i, key));
    // Profils HID Bluetooth : 1124 = HID classique, 1812 = HID over GATT (Bluetooth LE).
    if has(b"BTHENUM") || has(b"BTHLEDEVICE") || has(b"{00001124-") || has(b"{00001812-") {
        return Transport::Bluetooth;
    }
    if has(b"USB\\") {
        return Transport::Usb;
    }
    Transport::Unknown
}

// --- Noeuds PnP -----------------------------------------------------------------------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PnpDevice {
    /// Nom convivial ou description.
    pub name: String,
    /// Premier identifiant materiel.
    pub hardware_id: String,
    pub instance_id: String,
    /// Pilote charge.
    pub service: String,
    pub vid: u16,
    pub pid: u16,
    pub desc: Option<&'static DeviceDescriptor>,
}

/// Modele d'une manette dont XInput donne un identifiant generique (045E:02FF) ou inconnu.
/// Le modele est deduit des noeuds PnP presents, seulement si une seule famille de manette Xbox
/// reelle est branchee (la manette 360 virtuelle et les noeuds generiques sont ignores).
/// Plusieurs modeles differents : ambigu, descripteur direct. Identifiant XInput deja connu : son
/// descripteur. Renvoie (descripteur, deduit des noeuds PnP).
pub fn resolve_model(vid: u16, pid: u16, pnp: &[PnpDevice]) -> (Option<&'static DeviceDescriptor>, bool) {
    let direct = find_descriptor(vid, pid);
    let generic = vid == VID_MICROSOFT && (pid == PID_XBOX_GIP_GENERIC || direct.is_none());
    if !generic {
        return (direct, false);
    }
    let mut found: Option<&'static DeviceDescriptor> = None;
    for dev in pnp {
        let Some(dd) = dev.desc else { continue };
        if dev.pid == PID_XBOX_GIP_GENERIC || dev.pid == PID_XBOX360 {
            continue;
        }
        match found {
            None => found = Some(dd),
            Some(f) if f.name != dd.name => return (direct, false), // deux modeles differents branches
            Some(f) => {
                if f.transport == Transport::Unknown && dd.transport != Transport::Unknown {
                    found = Some(dd);
                }
            }
        }
    }
    match found {
        Some(f) => (Some(f), true),
        None => (direct, false),
    }
}

// --- Batterie ---------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum BatteryKind {
    #[default]
    Unknown,
    Disconnected,
    Wired,
    Alkaline,
    NiMH,
}

impl BatteryKind {
    pub fn name(self) -> &'static str {
        match self {
            BatteryKind::Disconnected => "déconnectée",
            BatteryKind::Wired => "filaire (charge non rapportée)",
            BatteryKind::Alkaline => "piles",
            BatteryKind::NiMH => "accumulateur",
            BatteryKind::Unknown => "inconnu",
        }
    }
}

/// Niveau rapporte par XInput : 4 paliers seulement, pas de pourcentage.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BatteryInfo {
    pub ok: bool,
    pub kind: BatteryKind,
    /// 0 vide, 1 faible, 2 moyen, 3 plein ; -1 si sans objet.
    pub level: i32,
}

impl Default for BatteryInfo {
    fn default() -> Self {
        Self { ok: false, kind: BatteryKind::Unknown, level: -1 }
    }
}

pub fn battery_level_name(level: i32) -> &'static str {
    match level {
        0 => "vide",
        1 => "faible",
        2 => "moyenne",
        3 => "pleine",
        _ => "-",
    }
}
