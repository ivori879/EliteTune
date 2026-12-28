//! Enumeration Plug-and-Play (SetupAPI, lecture seule) des noeuds de peripheriques Xbox presents.
//! Sert au diagnostic USB/HID et a la deduction du modele. Peut prendre plusieurs dizaines de ms :
//! jamais depuis le thread temps reel ni depuis l'UI.

use et_core::device::{find_descriptor, parse_vid_pid, PnpDevice, VID_MICROSOFT};
use windows::core::PCWSTR;
use windows::Win32::Devices::DeviceAndDriverInstallation::{
    SetupDiDestroyDeviceInfoList, SetupDiEnumDeviceInfo, SetupDiGetClassDevsW, SetupDiGetDeviceInstanceIdW,
    SetupDiGetDeviceRegistryPropertyW, DIGCF_ALLCLASSES, DIGCF_PRESENT, HDEVINFO, SPDRP_DEVICEDESC, SPDRP_FRIENDLYNAME,
    SPDRP_HARDWAREID, SPDRP_SERVICE, SP_DEVINFO_DATA, SETUP_DI_REGISTRY_PROPERTY,
};

use super::util::from_wide;

fn get_prop(h: HDEVINFO, d: &SP_DEVINFO_DATA, prop: SETUP_DI_REGISTRY_PROPERTY, buf: &mut [u16], bytes: usize) -> Option<String> {
    buf[0] = 0;
    let bytes_slice = unsafe { std::slice::from_raw_parts_mut(buf.as_mut_ptr() as *mut u8, bytes) };
    let ok = unsafe { SetupDiGetDeviceRegistryPropertyW(h, d, prop, None, Some(bytes_slice), None) }.is_ok();
    ok.then(|| from_wide(buf))
}

pub fn scan_xbox_pnp_devices() -> Vec<PnpDevice> {
    let mut out = Vec::new();
    unsafe {
        let Ok(h) = SetupDiGetClassDevsW(None, PCWSTR::null(), None, DIGCF_PRESENT | DIGCF_ALLCLASSES) else { return out };
        let mut d = SP_DEVINFO_DATA { cbSize: std::mem::size_of::<SP_DEVINFO_DATA>() as u32, ..Default::default() };
        let mut buf = vec![0u16; 2048];
        let bytes = buf.len() * 2;
        let mut i = 0u32;
        while SetupDiEnumDeviceInfo(h, i, &mut d).is_ok() {
            i += 1;
            // SPDRP_HARDWAREID est une liste MULTI_SZ : la premiere entree suffit.
            let Some(hwid) = get_prop(h, &d, SPDRP_HARDWAREID, &mut buf, bytes - 4) else { continue };
            let vp = parse_vid_pid(&hwid);
            if !vp.ok || vp.vid != VID_MICROSOFT {
                continue;
            }
            let Some(desc) = find_descriptor(vp.vid, vp.pid) else { continue }; // autres peripheriques Microsoft
            let mut p = PnpDevice { vid: vp.vid, pid: vp.pid, desc: Some(desc), hardware_id: hwid, ..Default::default() };
            p.name = match get_prop(h, &d, SPDRP_FRIENDLYNAME, &mut buf, bytes) {
                Some(n) if !n.is_empty() => n,
                _ => get_prop(h, &d, SPDRP_DEVICEDESC, &mut buf, bytes).unwrap_or_default(),
            };
            p.service = get_prop(h, &d, SPDRP_SERVICE, &mut buf, bytes).unwrap_or_default();
            if SetupDiGetDeviceInstanceIdW(h, &d, Some(&mut buf), None).is_ok() {
                p.instance_id = from_wide(&buf);
            }
            out.push(p);
        }
        let _ = SetupDiDestroyDeviceInfoList(h);
    }
    out
}
