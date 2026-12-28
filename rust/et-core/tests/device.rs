//! Tests des parties pures de la couche materielle (identifiants, modele, HidHide).

use et_core::device::*;
use et_core::hidhide::*;

#[test]
fn hwid() {
    let a = parse_vid_pid("USB\\VID_045E&PID_0B00&REV_0511");
    assert!(a.ok && a.vid == 0x045E && a.pid == 0x0B00);
    let b = parse_vid_pid("HID\\VID_045E&PID_0b00&IG_00");
    assert!(b.ok && b.vid == 0x045E && b.pid == 0x0B00);
    let c = parse_vid_pid("BTHLEDEVICE\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e_PID&0b22_REV&0517");
    assert!(c.ok && c.vid == 0x045E && c.pid == 0x0B22);
    assert!(!parse_vid_pid("ACPI\\PNP0303").ok);
    // Bluetooth classique : VID sur 8 chiffres (0002 = source Bluetooth SIG).
    let e = parse_vid_pid("HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05&Col01\\8&2c0c3e6&0&0000");
    assert!(e.ok && e.vid == 0x045E && e.pid == 0x0B05);
    let f = parse_vid_pid("BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05");
    assert!(f.ok && f.vid == 0x045E && f.pid == 0x0B05);
    let fd = find_descriptor(f.vid, f.pid).unwrap();
    assert!(fd.is_elite2 && fd.transport == Transport::Bluetooth);
    assert_eq!(transport_from_hwid("USB\\VID_045E&PID_0B00\\6&1"), Transport::Usb);
    assert_eq!(transport_from_hwid("HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002045e_PID&0b05"), Transport::Bluetooth);
    assert_eq!(transport_from_hwid("BTHLEDEVICE\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e"), Transport::Bluetooth);
    assert_eq!(transport_from_hwid("HID\\VID_045E&PID_0B00&IG_00"), Transport::Unknown);
}

fn node(pid: u16) -> PnpDevice {
    PnpDevice { vid: VID_MICROSOFT, pid, desc: find_descriptor(VID_MICROSOFT, pid), ..Default::default() }
}

#[test]
fn resolve() {
    // Bug 1.0.0 : Elite en USB, XInput renvoie 045E:02FF, le noeud USB parent porte 0B00.
    let elite_usb = [node(0x02FF), node(0x0B00), node(PID_XBOX360)]; // + virtuelle
    let (d, via) = resolve_model(VID_MICROSOFT, PID_XBOX_GIP_GENERIC, &elite_usb);
    let d = d.unwrap();
    assert!(d.is_elite2 && via && d.transport == Transport::Usb);
    // Identifiant deja precis : pas de deduction.
    let (d, via) = resolve_model(VID_MICROSOFT, 0x0B05, &elite_usb);
    assert!(d.unwrap().is_elite2 && !via && d.unwrap().transport == Transport::Bluetooth);
    // Deux modeles differents : ambigu, on ne devine pas.
    let (d, via) = resolve_model(VID_MICROSOFT, PID_XBOX_GIP_GENERIC, &[node(0x0B00), node(0x0B12)]);
    assert!(!d.unwrap().is_elite2 && !via);
    // Plusieurs noeuds de la meme Elite (USB + Bluetooth appairee) : toujours l'Elite.
    let (d, via) = resolve_model(VID_MICROSOFT, PID_XBOX_GIP_GENERIC, &[node(0x0B00), node(0x0B05)]);
    assert!(d.unwrap().is_elite2 && via);
    // Aucun noeud reel : generique.
    let (d, via) = resolve_model(VID_MICROSOFT, PID_XBOX_GIP_GENERIC, &[node(PID_XBOX360)]);
    assert!(!d.unwrap().is_elite2 && !via);
    // Manette 360 (virtuelle ou reelle) : jamais transformee en Elite.
    let (d, via) = resolve_model(VID_MICROSOFT, PID_XBOX360, &elite_usb);
    assert!(!d.unwrap().is_elite2 && !via);
}

#[test]
fn hidhide_parsing() {
    let list = "--dev-hide \"HID\\VID_045E&PID_0B00&IG_00\\8&2c3a&0&0000\"\r\n--dev-hide \"USB\\VID_045E&PID_0B00\\3039373130303034\"\r\n";
    let v = parse_cli_list(list, "dev-hide");
    assert_eq!(v.len(), 2);
    assert_eq!(v[0], "HID\\VID_045E&PID_0B00&IG_00\\8&2c3a&0&0000");
    assert!(parse_cli_list("", "dev-hide").is_empty());
    assert!(equals_no_case("USB\\VID_045E", "usb\\vid_045e"));

    let json = r#"noise [ { "friendlyName": "Xbox Elite", "devices": [
        { "present": true, "gamingDevice": true,
          "deviceInstancePath": "HID\\VID_045E&PID_0B00&IG_00\\1",
          "baseContainerDeviceInstancePath": "USB\\VID_045E&PID_0B00\\2" },
        { "present": false, "deviceInstancePath": 42 } ] } ]"#;
    let d = parse_gaming_json(json).unwrap();
    assert_eq!(d.len(), 1);
    assert!(d[0].base_container_path == "USB\\VID_045E&PID_0B00\\2" && d[0].present && d[0].gaming);
    assert!(parse_gaming_json("pas de json").is_err());
}