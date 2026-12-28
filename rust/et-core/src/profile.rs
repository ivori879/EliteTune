//! Profils JSON versionnes. Pur : texte <-> structures, sans fichier ni Windows.
//! Un profil ne contient que des reglages logiciels EliteTune : rien n'est ecrit dans la manette.
//!
//! Lecture tolerante : champ absent = valeur par defaut, valeur hors plage = ramenee dans la plage
//! (avec un avertissement). Refus : JSON invalide, autre format, version plus recente.
//!
//! Format 1 : EliteTune 1.0.0 / 1.0.1. Format 2 : 1.0.2 et suivantes (pure_raw, rc_filter, rc_stage,
//! puis champs facultatifs pure_raw_rc (1.0.3), curve_expo (1.0.4), raw_rc_stage (1.0.5)).
//! Migration 1 -> 2 : champs absents = valeurs par defaut, donc sortie identique.

use crate::engine::{Curve, EngineConfig, Gate, RcFilterParams, RcStage, StickParams, TriggerParams};
use crate::types::Vec2;
use serde_json::{json, Map, Value};

pub const FORMAT_VERSION: i64 = 2;
/// Version d'EliteTune qui a ecrit le profil (informatif).
pub const SCHEMA_NAME: &str = env!("CARGO_PKG_VERSION");
pub const FORMAT_NAME: &str = "EliteTune.profile";

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Profile {
    pub name: String,
    /// Jeu vise (libre).
    pub game: String,
    pub notes: String,
    /// `cfg.enabled` n'est pas enregistre : c'est un etat de l'application.
    pub cfg: EngineConfig,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ParseResult {
    pub ok: bool,
    /// Si !ok.
    pub error: String,
    /// Valeurs corrigees, champs inconnus ignores.
    pub warnings: Vec<String>,
    /// Format lu ; < FORMAT_VERSION : profil migre.
    pub source_version: i64,
}

fn gate_key(g: Gate) -> &'static str {
    match g {
        Gate::Square => "Square",
        Gate::RoundDiagonal => "RoundDiagonal",
        Gate::Radial => "Radial",
    }
}

fn stage_key(s: RcStage) -> &'static str {
    match s {
        RcStage::PreCurve => "pre",
        RcStage::PostCurve => "post",
    }
}

fn curve_json(c: &Curve) -> Value {
    Value::Array(c.pts[..c.count].iter().map(|p| json!([p.x, p.y])).collect())
}

fn stick_json(p: &StickParams) -> Value {
    json!({
        "pure_raw": p.pure_raw,
        "pure_raw_rc": p.raw_rc,
        "curve_expo": p.expo,
        "raw_rc_stage": stage_key(p.raw_stage),
        "rc_filter": { "active": p.rc.enabled, "cutoff_hz": p.rc.cutoff_hz },
        "rc_stage": stage_key(p.rc.stage),
        "gate": gate_key(p.gate),
        "inner": p.inner,
        "outer": p.outer,
        "antiDeadzone": p.anti_deadzone,
        "center": [p.center.x, p.center.y],
        "curve": curve_json(&p.curve),
    })
}

fn trigger_json(p: &TriggerParams) -> Value {
    json!({ "inner": p.inner, "outer": p.outer, "antiDeadzone": p.anti_deadzone, "curve": curve_json(&p.curve) })
}

struct Reader<'a> {
    warn: &'a mut Vec<String>,
}

impl Reader<'_> {
    fn num(&mut self, o: &Value, k: &str, def: f32, where_: &str) -> f32 {
        let Some(v) = o.get(k) else { return def };
        match v.as_f64() {
            Some(d) if d.is_finite() => d as f32,
            Some(_) => def,
            None => {
                self.warn.push(format!("{where_}.{k} : nombre attendu, valeur par défaut utilisée"));
                def
            }
        }
    }

    fn str_(&mut self, o: &Value, k: &str) -> String {
        let Some(v) = o.get(k) else { return String::new() };
        match v.as_str() {
            Some(s) => s.to_string(),
            None => {
                self.warn.push(format!("{k} : texte attendu, ignoré"));
                String::new()
            }
        }
    }

    fn boolean(&mut self, o: &Value, k: &str, where_: &str) -> Option<bool> {
        let v = o.get(k)?;
        match v.as_bool() {
            Some(b) => Some(b),
            None => {
                self.warn.push(format!("{where_}.{k} : booléen attendu, désactivé"));
                None
            }
        }
    }

    fn read_curve(&mut self, o: &Value, c: &mut Curve, where_: &str) {
        let Some(a) = o.get("curve") else { return };
        let arr = match a.as_array() {
            Some(arr) if arr.len() >= 2 => arr,
            _ => {
                self.warn.push(format!("{where_}.curve : au moins 2 points attendus, courbe linéaire utilisée"));
                return;
            }
        };
        let mut n = Curve { count: 0, ..Curve::default() };
        for pt in arr {
            if n.count >= Curve::MAX_POINTS {
                self.warn.push(format!("{where_}.curve : plus de 12 points, les suivants sont ignorés"));
                break;
            }
            let xy = pt.as_array().filter(|p| p.len() == 2).and_then(|p| Some((p[0].as_f64()?, p[1].as_f64()?)));
            match xy {
                Some((x, y)) => {
                    n.pts[n.count] = Vec2::new(x as f32, y as f32);
                    n.count += 1;
                }
                None => self.warn.push(format!("{where_}.curve : point invalide ignoré")),
            }
        }
        if n.count < 2 {
            self.warn.push(format!("{where_}.curve : pas assez de points valides, courbe linéaire utilisée"));
            return;
        }
        let before = n;
        n.prepare();
        let changed = before.count != n.count
            || (0..n.count).any(|i| {
                (before.pts[i].x - n.pts[i].x).abs() > 1e-6 || (before.pts[i].y - n.pts[i].y).abs() > 1e-6
            });
        if changed {
            self.warn.push(format!("{where_}.curve : points triés ou corrigés (courbe monotone, départ en 0)"));
        }
        *c = n;
    }

    fn stick(&mut self, parent: &Value, key: &str, where_: &str) -> StickParams {
        let mut p = StickParams::default();
        let Some(o) = parent.get(key) else { return p };
        if !o.is_object() {
            self.warn.push(format!("{where_} : objet attendu, valeurs par défaut utilisées"));
            return p;
        }
        if let Some(b) = self.boolean(o, "pure_raw", where_) {
            p.pure_raw = b;
        }
        if let Some(b) = self.boolean(o, "pure_raw_rc", where_) {
            p.raw_rc = b;
        }
        p.expo = self.num(o, "curve_expo", 0.0, where_);
        let rs = self.str_(o, "raw_rc_stage");
        if rs == "post" {
            p.raw_stage = RcStage::PostCurve;
        } else if !rs.is_empty() && rs != "pre" {
            self.warn.push(format!("{where_}.raw_rc_stage : « {rs} » inconnu, avant courbe utilisé"));
        }
        if let Some(f) = o.get("rc_filter") {
            if f.is_object() {
                if let Some(b) = f.get("active").and_then(Value::as_bool) {
                    p.rc.enabled = b;
                }
                p.rc.cutoff_hz = self.num(f, "cutoff_hz", RcFilterParams::DEFAULT_HZ, &format!("{where_}.rc_filter"));
            } else {
                self.warn.push(format!("{where_}.rc_filter : objet attendu, filtre désactivé"));
            }
        }
        let st = self.str_(o, "rc_stage");
        if st == "pre" {
            p.rc.stage = RcStage::PreCurve;
        } else if !st.is_empty() && st != "post" {
            self.warn.push(format!("{where_}.rc_stage : « {st} » inconnu, après courbe utilisé"));
        }
        let g = self.str_(o, "gate");
        match g.as_str() {
            "Square" => p.gate = Gate::Square,
            "RoundDiagonal" => p.gate = Gate::RoundDiagonal,
            "" | "Radial" => {}
            _ => self.warn.push(format!("{where_}.gate : « {g} » inconnue, Radial utilisée")),
        }
        p.inner = self.num(o, "inner", 0.0, where_);
        p.outer = self.num(o, "outer", 0.0, where_);
        p.anti_deadzone = self.num(o, "antiDeadzone", 0.0, where_);
        if let Some(c) = o.get("center") {
            let xy = c.as_array().filter(|a| a.len() == 2).and_then(|a| Some((a[0].as_f64()?, a[1].as_f64()?)));
            match xy {
                Some((x, y)) => p.center = Vec2::new(x as f32, y as f32),
                None => self.warn.push(format!("{where_}.center : [x, y] attendu, ignoré")),
            }
        }
        self.read_curve(o, &mut p.curve, where_);
        let raw = p;
        p.sanitize();
        if raw.inner != p.inner
            || raw.outer != p.outer
            || raw.anti_deadzone != p.anti_deadzone
            || raw.center.x != p.center.x
            || raw.center.y != p.center.y
            || raw.rc.cutoff_hz != p.rc.cutoff_hz
            || raw.expo != p.expo
        {
            self.warn.push(format!("{where_} : valeurs ramenées dans les plages autorisées"));
        }
        p
    }

    fn trigger(&mut self, parent: &Value, key: &str, where_: &str) -> TriggerParams {
        let mut p = TriggerParams::default();
        let Some(o) = parent.get(key) else { return p };
        if !o.is_object() {
            self.warn.push(format!("{where_} : objet attendu, valeurs par défaut utilisées"));
            return p;
        }
        p.inner = self.num(o, "inner", 0.0, where_);
        p.outer = self.num(o, "outer", 0.0, where_);
        p.anti_deadzone = self.num(o, "antiDeadzone", 0.0, where_);
        self.read_curve(o, &mut p.curve, where_);
        let raw = p;
        p.sanitize();
        if raw.inner != p.inner || raw.outer != p.outer || raw.anti_deadzone != p.anti_deadzone {
            self.warn.push(format!("{where_} : valeurs ramenées dans les plages autorisées"));
        }
        p
    }
}

fn near(a: f32, b: f32) -> bool {
    (a - b).abs() <= 1e-5
}

fn same_curve(a: &Curve, b: &Curve) -> bool {
    a.count == b.count && (0..a.count).all(|i| near(a.pts[i].x, b.pts[i].x) && near(a.pts[i].y, b.pts[i].y))
}

fn same_stick(a: &StickParams, b: &StickParams) -> bool {
    a.pure_raw == b.pure_raw
        && a.raw_rc == b.raw_rc
        && near(a.expo, b.expo)
        && a.raw_stage == b.raw_stage
        && a.rc.enabled == b.rc.enabled
        && near(a.rc.cutoff_hz, b.rc.cutoff_hz)
        && a.rc.stage == b.rc.stage
        && a.gate == b.gate
        && near(a.inner, b.inner)
        && near(a.outer, b.outer)
        && near(a.anti_deadzone, b.anti_deadzone)
        && near(a.center.x, b.center.x)
        && near(a.center.y, b.center.y)
        && same_curve(&a.curve, &b.curve)
}

fn same_trigger(a: &TriggerParams, b: &TriggerParams) -> bool {
    near(a.inner, b.inner) && near(a.outer, b.outer) && near(a.anti_deadzone, b.anti_deadzone) && same_curve(&a.curve, &b.curve)
}

/// Memes reglages (ignore enabled et le nom) ? Tolerance 1e-5 sur les nombres.
pub fn same_settings(a: &EngineConfig, b: &EngineConfig) -> bool {
    same_stick(&a.left, &b.left) && same_stick(&a.right, &b.right) && same_trigger(&a.lt, &b.lt) && same_trigger(&a.rt, &b.rt)
}

pub fn to_json(p: &Profile) -> String {
    let mut j = Map::new();
    j.insert("format".into(), FORMAT_NAME.into());
    j.insert("version".into(), FORMAT_VERSION.into());
    j.insert("schema".into(), SCHEMA_NAME.into());
    j.insert("name".into(), p.name.clone().into());
    j.insert("game".into(), p.game.clone().into());
    j.insert("notes".into(), p.notes.clone().into());
    j.insert("_scope".into(), "Réglages logiciels EliteTune (Windows). Rien de ceci n'est écrit dans la manette.".into());
    j.insert("sticks".into(), json!({ "left": stick_json(&p.cfg.left), "right": stick_json(&p.cfg.right) }));
    j.insert("triggers".into(), json!({ "lt": trigger_json(&p.cfg.lt), "rt": trigger_json(&p.cfg.rt) }));
    serde_json::to_string_pretty(&Value::Object(j)).unwrap_or_default()
}

/// Lit un profil. `out.cfg.enabled` (etat de l'application) est conserve.
pub fn from_json(text: &str, out: &mut Profile) -> ParseResult {
    let mut r = ParseResult::default();
    let j: Value = match serde_json::from_str(text) {
        Ok(v) => v,
        Err(_) => {
            r.error = "JSON invalide".into();
            return r;
        }
    };
    let Some(obj) = j.as_object() else {
        r.error = "un objet JSON est attendu".into();
        return r;
    };
    if obj.get("format").and_then(Value::as_str) != Some(FORMAT_NAME) {
        r.error = "ce fichier n'est pas un profil EliteTune".into();
        return r;
    }
    let Some(v) = obj.get("version").and_then(|v| if v.is_i64() || v.is_u64() { v.as_i64() } else { None }) else {
        r.error = "version du format absente".into();
        return r;
    };
    if v > FORMAT_VERSION {
        r.error = format!("profil créé par une version plus récente d'EliteTune (format {v})");
        return r;
    }
    if v < 1 {
        r.error = "version du format invalide".into();
        return r;
    }
    r.source_version = v;
    let mut warnings = Vec::new();
    let mut rd = Reader { warn: &mut warnings };
    let mut p = Profile { name: rd.str_(&j, "name"), game: rd.str_(&j, "game"), notes: rd.str_(&j, "notes"), ..Default::default() };
    let empty = Value::Object(Map::new());
    let sticks = obj.get("sticks").filter(|v| v.is_object()).unwrap_or(&empty);
    let trig = obj.get("triggers").filter(|v| v.is_object()).unwrap_or(&empty);
    p.cfg.left = rd.stick(sticks, "left", "sticks.left");
    p.cfg.right = rd.stick(sticks, "right", "sticks.right");
    p.cfg.lt = rd.trigger(trig, "lt", "triggers.lt");
    p.cfg.rt = rd.trigger(trig, "rt", "triggers.rt");
    const KNOWN: [&str; 9] = ["format", "version", "schema", "name", "game", "notes", "_scope", "sticks", "triggers"];
    for k in obj.keys() {
        if !KNOWN.contains(&k.as_str()) {
            warnings.push(format!("champ « {k} » inconnu, ignoré"));
        }
    }
    r.warnings = warnings;
    p.cfg.enabled = out.cfg.enabled; // etat de l'application, conserve
    *out = p;
    r.ok = true;
    r
}

/// Nom de fichier Windows sur a partir d'un nom de profil (sans extension) :
/// caracteres interdits remplaces, noms reserves (CON, COM1...) evites, 60 octets max.
pub fn safe_file_name(name: &str) -> String {
    let mut s: Vec<u8> = name
        .bytes()
        .map(|ch| if ch < 0x20 || b"<>:\"/\\|?*".contains(&ch) { b'_' } else { ch })
        .collect();
    // Pas d'espace ni de point au debut ou a la fin (refuses ou ambigus sous Windows).
    let bad = |c: u8| c == b' ' || c == b'.';
    while s.last().is_some_and(|&c| bad(c)) {
        s.pop();
    }
    let lead = s.iter().take_while(|&&c| bad(c)).count();
    s.drain(..lead);
    // 60 octets max, sans couper une sequence UTF-8.
    if s.len() > 60 {
        let mut cut = 60;
        while cut > 0 && (s[cut] & 0xC0) == 0x80 {
            cut -= 1;
        }
        s.truncate(cut);
        while s.last().is_some_and(|&c| bad(c)) {
            s.pop();
        }
    }
    if s.is_empty() {
        return "profil".into();
    }
    let s = String::from_utf8_lossy(&s).into_owned();
    let stem = s.split('.').next().unwrap_or("");
    let up = stem.to_ascii_uppercase();
    let mut res = ["CON", "PRN", "AUX", "NUL"].contains(&up.as_str());
    let ub = up.as_bytes();
    if ub.len() == 4 && (up.starts_with("COM") || up.starts_with("LPT")) && (b'1'..=b'9').contains(&ub[3]) {
        res = true;
    }
    if res {
        format!("_{s}")
    } else {
        s
    }
}
