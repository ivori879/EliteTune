//! Lecture des sorties de HidHideCLI.exe (outil officiel, interface documentee :
//! https://docs.nefarius.at/projects/HidHide/CLI-Usage/). Pur : teste. Le lancement de l'outil est
//! dans l'application.

use serde_json::Value;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct HidHideDevice {
    pub friendly_name: String,
    /// deviceInstancePath
    pub instance_path: String,
    /// baseContainerDeviceInstancePath (USB\...)
    pub base_container_path: String,
    /// xusbDeviceInstancePath (si present)
    pub xusb_path: String,
    pub present: bool,
    pub gaming: bool,
}

pub fn equals_no_case(a: &str, b: &str) -> bool {
    a.eq_ignore_ascii_case(b)
}

/// Extrait les valeurs des lignes `--<key> "valeur"` (format de --dev-list / --app-list).
pub fn parse_cli_list(out: &str, key: &str) -> Vec<String> {
    let tag = format!("--{key}");
    let mut r = Vec::new();
    let mut pos = 0;
    while let Some(found) = out[pos..].find(&tag) {
        let p = pos + found + tag.len();
        let eol = out[p..].find(['\r', '\n']).map_or(out.len(), |e| p + e);
        let v = out[p..eol].trim_matches(|c| c == ' ' || c == '\t' || c == '"');
        if !v.is_empty() {
            r.push(v.to_string());
        }
        pos = eol;
    }
    r
}

/// Lit la sortie JSON de --dev-gaming / --dev-all (tolerant aux champs manquants).
pub fn parse_gaming_json(out: &str) -> Result<Vec<HidHideDevice>, String> {
    let Some(start) = out.find('[') else { return Err("pas de JSON dans la sortie".into()) };
    let j: Value = match serde_json::from_str(&out[start..]) {
        Ok(v @ Value::Array(_)) => v,
        _ => return Err("JSON invalide".into()),
    };
    let s = |o: &Value, k: &str| o.get(k).and_then(Value::as_str).unwrap_or_default().to_string();
    let b = |o: &Value, k: &str| o.get(k).and_then(Value::as_bool).unwrap_or(false);
    let mut r = Vec::new();
    for container in j.as_array().into_iter().flatten().filter(|c| c.is_object()) {
        let name = s(container, "friendlyName");
        let Some(devices) = container.get("devices").and_then(Value::as_array) else { continue };
        for d in devices.iter().filter(|d| d.is_object()) {
            let h = HidHideDevice {
                friendly_name: name.clone(),
                instance_path: s(d, "deviceInstancePath"),
                base_container_path: s(d, "baseContainerDeviceInstancePath"),
                xusb_path: s(d, "xusbDeviceInstancePath"),
                present: b(d, "present"),
                gaming: b(d, "gamingDevice"),
            };
            if !h.instance_path.is_empty() {
                r.push(h);
            }
        }
    }
    Ok(r)
}
