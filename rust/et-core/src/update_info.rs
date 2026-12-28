//! Mises a jour : comparaison de versions et lecture de la reponse de l'API GitHub
//! « releases/latest ». Pur (aucun acces reseau, aucune dependance Windows) : teste.

use serde_json::Value;
use std::cmp::Ordering;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Version {
    pub major: i32,
    pub minor: i32,
    pub patch: i32,
}

impl std::fmt::Display for Version {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}.{}.{}", self.major, self.minor, self.patch)
    }
}

/// « 1.2.3 », « v1.2.3 », « 1.2 » (patch = 0). Suffixe apres « - », « + » ou espace ignore.
/// None si le texte n'est pas une version.
pub fn parse_version(text: &str) -> Option<Version> {
    let mut s = text.trim_start();
    if s.starts_with('v') || s.starts_with('V') {
        s = &s[1..];
    }
    if let Some(cut) = s.find(['-', '+', ' ']) {
        s = &s[..cut];
    }
    let b = s.as_bytes();
    let mut part = [0i32; 3];
    let mut n = 0;
    let mut i = 0;
    while n < 3 {
        if i >= b.len() || !b[i].is_ascii_digit() {
            return None;
        }
        let mut v: i64 = 0;
        while i < b.len() && b[i].is_ascii_digit() {
            v = v * 10 + (b[i] - b'0') as i64;
            if v > 99_999 {
                return None;
            }
            i += 1;
        }
        part[n] = v as i32;
        n += 1;
        if i == b.len() {
            break;
        }
        if b[i] != b'.' {
            return None;
        }
        i += 1;
    }
    if i != b.len() || n < 2 {
        return None;
    }
    Some(Version { major: part[0], minor: part[1], patch: part[2] })
}

/// <0, 0, >0
pub fn compare(a: &Version, b: &Version) -> i32 {
    match (a.major, a.minor, a.patch).cmp(&(b.major, b.minor, b.patch)) {
        Ordering::Less => -1,
        Ordering::Equal => 0,
        Ordering::Greater => 1,
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ReleaseInfo {
    pub version: Version,
    /// « v1.0.1 »
    pub tag: String,
    /// Titre de la release.
    pub name: String,
    /// Corps (Markdown brut).
    pub notes: String,
    /// Page web de la release.
    pub page_url: String,
    /// EliteTune-1.0.1-Setup.exe
    pub asset_name: String,
    /// https://github.com/<depot>/releases/download/...
    pub asset_url: String,
    pub asset_size: u64,
    /// 64 caracteres hexadecimaux minuscules, si GitHub le fournit (« digest »).
    pub sha256: String,
    /// Sinon : fichier « <asset_name>.sha256 » publie a cote.
    pub sha_asset_url: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ParseResult {
    pub ok: bool,
    /// En francais, affichable.
    pub error: String,
    pub info: ReleaseInfo,
}

fn is_hex64(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|c| c.is_ascii_hexdigit())
}

fn str_of(j: &Value, key: &str) -> String {
    j.get(key).and_then(Value::as_str).unwrap_or_default().to_string()
}

/// Depot « compte/nom » plausible (lettres, chiffres, « - », « _ », « . »).
pub fn valid_repo(repo: &str) -> bool {
    let Some(slash) = repo.find('/') else { return false };
    if slash == 0 || slash + 1 >= repo.len() {
        return false;
    }
    if repo[slash + 1..].contains('/') || repo.len() > 140 {
        return false;
    }
    if !repo.bytes().all(|c| c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_' | b'.' | b'/')) {
        return false;
    }
    !repo.contains("..")
}

/// Premier mot de 64 caracteres hexadecimaux d'un fichier .sha256 (format « sha256sum » accepte).
pub fn parse_sha_file(text: &str) -> Option<String> {
    let mut t = text.trim_start();
    t = t.strip_prefix('\u{feff}').unwrap_or(t); // BOM UTF-8
    let end = t.bytes().position(|c| !c.is_ascii_hexdigit()).unwrap_or(t.len());
    let h = &t[..end];
    if !is_hex64(h) {
        return None;
    }
    if let Some(&c) = t.as_bytes().get(end) {
        if !c.is_ascii_whitespace() {
            return None;
        }
    }
    Some(h.to_ascii_lowercase())
}

/// repo = « compte/nom ». Refuse : brouillon, pre-version, tag illisible, pas d'installeur
/// « EliteTune-*-Setup.exe », URL de telechargement hors de github.com/<repo>/releases/download/,
/// et absence d'empreinte (ni digest, ni fichier .sha256).
pub fn parse_latest_release(json: &str, repo: &str) -> ParseResult {
    let mut r = ParseResult::default();
    let fail = |mut r: ParseResult, msg: String| {
        r.error = msg;
        r
    };
    if !valid_repo(repo) {
        return fail(r, "Dépôt de mise à jour invalide.".into());
    }
    let j: Value = match serde_json::from_str(json) {
        Ok(v @ Value::Object(_)) => v,
        _ => return fail(r, "Réponse de GitHub illisible.".into()),
    };
    let flag = |k: &str| j.get(k).and_then(Value::as_bool).unwrap_or(false);
    if flag("draft") || flag("prerelease") {
        return fail(r, "La dernière publication est un brouillon ou une pré-version : ignorée.".into());
    }
    let inf = &mut r.info;
    inf.tag = str_of(&j, "tag_name");
    let Some(v) = parse_version(&inf.tag) else {
        let shown: String = inf.tag.chars().take(40).collect();
        return fail(r, format!("Numéro de version illisible dans la publication (« {shown} »)."));
    };
    inf.version = v;
    inf.name = str_of(&j, "name");
    inf.notes = str_of(&j, "body");
    if inf.notes.len() > 8000 {
        let mut cut = 8000;
        while !inf.notes.is_char_boundary(cut) {
            cut -= 1;
        }
        inf.notes.truncate(cut);
        inf.notes.push_str("\n…");
    }
    inf.page_url = str_of(&j, "html_url");
    if !inf.page_url.starts_with("https://github.com/") {
        inf.page_url.clear();
    }

    let Some(assets) = j.get("assets").and_then(Value::as_array) else {
        return fail(r, "La publication ne contient aucun fichier.".into());
    };
    let prefix = format!("https://github.com/{}/releases/download/", repo.to_ascii_lowercase());
    let setup = assets.iter().filter(|a| a.is_object()).find(|a| {
        let n = str_of(a, "name").to_ascii_lowercase();
        n.starts_with("elitetune-") && n.ends_with("-setup.exe")
    });
    let Some(setup) = setup else {
        return fail(r, "La publication ne contient pas d'installeur EliteTune-…-Setup.exe.".into());
    };
    let inf = &mut r.info;
    inf.asset_name = str_of(setup, "name");
    inf.asset_url = str_of(setup, "browser_download_url");
    if !inf.asset_url.to_ascii_lowercase().starts_with(&prefix) {
        return fail(r, "Lien de téléchargement inattendu (hors du dépôt configuré) : refusé.".into());
    }
    inf.asset_size = setup.get("size").and_then(Value::as_u64).unwrap_or(0);
    if inf.asset_size == 0 || inf.asset_size > 200 * 1024 * 1024 {
        return fail(r, "Taille de l'installeur absente ou anormale.".into());
    }
    // Empreinte : champ « digest » de GitHub, sinon fichier .sha256 publie a cote.
    let digest = str_of(setup, "digest").to_ascii_lowercase();
    if let Some(h) = digest.strip_prefix("sha256:") {
        if is_hex64(h) {
            inf.sha256 = h.to_string();
        }
    }
    if inf.sha256.is_empty() {
        let want = format!("{}.sha256", inf.asset_name.to_ascii_lowercase());
        for a in assets.iter().filter(|a| a.is_object()) {
            if str_of(a, "name").to_ascii_lowercase() != want {
                continue;
            }
            let u = str_of(a, "browser_download_url");
            if u.to_ascii_lowercase().starts_with(&prefix) {
                inf.sha_asset_url = u;
            }
        }
    }
    if inf.sha256.is_empty() && inf.sha_asset_url.is_empty() {
        return fail(r, "Aucune empreinte SHA-256 publiée pour l'installeur : installation refusée.".into());
    }
    r.ok = true;
    r
}
