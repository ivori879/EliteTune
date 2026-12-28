# EliteTune — version Rust

Code source d'EliteTune (depuis la 2.0.0, réécriture en Rust de la version C++ 1.0.6 : mêmes réglages, mêmes profils, même session, même installeur).

## Organisation

- `et-core/` : le cœur, sans Windows et entièrement testé (moteur des sticks, filtre RC, courbes, profils, mesure du taux de rapport, diagnostics, lecture des publications GitHub, identifiants matériels, sorties de HidHideCLI).
- `elitetune/` : l'application Windows.
  - `sys/` : XInput, PnP (SetupAPI), HidHide, ViGEm, HTTPS (WinHTTP), dialogues.
  - `runtime/` : boucle temps réel à 1 kHz, sortie virtuelle, PnP en arrière-plan, profils et session, mises à jour.
  - `ui/` : interface egui (5 pages, 4 thèmes, taille réglable).
  - `bin/guard.rs` : `EliteTuneGuard.exe` (garde-fou HidHide et sonde).
  - `bin/fakepad.rs` : `EliteTuneFakePad.exe` (fausse manette pour les tests).

## Compiler

Prérequis : Rust (rustup, chaîne `stable-x86_64-pc-windows-msvc`) et les Build Tools de Visual Studio 2022.

```powershell
cd rust
cargo test --release --workspace
cargo build --release --workspace
```

Les exécutables sont dans `rust\target\release`. Le dépôt des mises à jour se choisit à la compilation avec la variable `ET_UPDATE_REPO` (par défaut `ivori879/EliteTune`).

## Installeur

```powershell
powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1
```

Lance les tests, compile, puis produit `dist\EliteTune-<version>-Setup.exe` et son `.sha256` avec Inno Setup 6.

## Compatibilité avec les versions 1.x (C++)

- Profils (`%LOCALAPPDATA%\EliteTune\profiles`) et session (`session.json`) : même format, relus tels quels.
- État de restauration HidHide (`cloak_state.json`) : même fichier, le garde-fou d'une version restaure ce qu'a posé l'autre.
- Même verrou d'instance unique : les deux versions ne peuvent pas tourner en même temps.
