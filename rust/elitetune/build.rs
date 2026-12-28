//! Ressources Windows de l'executable : icone (Explorateur, raccourcis, barre des taches) et
//! informations de version.

fn main() {
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }
    let mut res = winresource::WindowsResource::new();
    res.set_icon_with_id("../../assets/elitetune.ico", "1");
    res.set("ProductName", "EliteTune");
    res.set("FileDescription", "EliteTune - reglage logiciel de la Xbox Elite Series 2");
    res.set("CompanyName", "EliteTune");
    res.set("LegalCopyright", "EliteTune");
    if let Err(e) = res.compile() {
        println!("cargo:warning=ressources Windows non compilees : {e}");
    }
    println!("cargo:rerun-if-changed=../../assets/elitetune.ico");
    println!("cargo:rerun-if-env-changed=ET_UPDATE_REPO");
}
