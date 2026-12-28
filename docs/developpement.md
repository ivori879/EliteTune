# EliteTune

Outil Windows de tuning **logiciel** des joysticks pour la Xbox Elite Wireless Controller Series 2.
C++20 · Dear ImGui + ImPlot · Direct3D 11.

> **Mode logiciel uniquement.** Tous les traitements sont faits par Windows. Rien n'est écrit dans la
> mémoire de la manette. Voir [docs/logiciel-vs-materiel.md](logiciel-vs-materiel.md).

## État : version 1.0.0 (V1) — testée sans manette, validation sur l'Elite à faire

| Fait | Pas encore |
|---|---|
| **P0** Lecture XInput 1.4 à 1 kHz (MMCSS « Games », échéances absolues), détection Elite 2, radar brut, signaux, taux de rapport, PnP, logs | Validation P1 sur la vraie manette (masquage HidHide, latence) |
| **P1** Manette Xbox 360 virtuelle (ViGEmBus), recopie dans le même cycle que la lecture | |
| **P2** Moteur pur et testé : deadzones intérieure / extérieure, anti-deadzone, gates Radial / Square / Round Diagonal, courbe monotone multi-points ([docs/gates.md](gates.md)) | |
| **P2** Page Stick Tuning : radar brut → traité avec deadzones visibles, éditeur de courbe à points déplaçables, lien gauche / droite | |
| **P3** Calques du radar commutables dans la légende (Brut, Traité, Zones, Grille déformée), traînée traitée, signaux brut / traité par stick | |
| **V1** Bluetooth (identifiants classique et LE, transport, batterie, avertissements), installeur Inno Setup avec pilotes via winget, icône et version 1.0.0 | Vérification Bluetooth sur la manette |
| **P6** Profils JSON versionnés ([docs/profiles.md](profiles.md)) : enregistrer, charger, importer / exporter, corbeille ; comparateur (courbes de réponse et différences) ; session restaurée au démarrage | |
| **P5** Tests & Diagnostic sur le brut : repos (drift, bruit), retour au centre (8 lâchers), circularité (72 secteurs), résolution par axe ; suggestions de deadzone et de centre appliquées seulement sur clic ([docs/diagnostics.md](diagnostics.md)) | |
| **P4** Gâchettes : début ignoré, fin de course à 100 %, anti-deadzone, courbe ; onglet Gâchettes (barres brut / traité) | |
| **P4** Éditeur : saisie numérique des points, copie vers l'autre stick / gâchette, lien LT / RT | |
| **P3** Slot de la manette virtuelle identifié par signature (l'index annoncé par ViGEm peut être faux), sonde qui signale les autres manettes | |
| **P1** Masquage de l'Elite aux jeux (HidHide, via son CLI officiel), réversible | |
| **P1** Garde-fou `EliteTuneGuard.exe` : restaure HidHide si EliteTune s'arrête ou plante | |
| **P1** Sonde « ce que voit un jeu », latence ajoutée (p50/p99/max), vibrations relayées | |
| **P1** BYPASS (bouton + **Ctrl+Alt+B**, même en jeu) : retour immédiat à la manette native | |

Traitement **désactivé par défaut** : la manette virtuelle reçoit alors le brut bit pour bit. Activé, il ne
s'applique qu'à la manette virtuelle : si la sortie est inactive, l'écran Stick Tuning n'est qu'un aperçu.
Le moteur transforme seulement la position instantanée des sticks (aucune macro, aucun anti-recul).

## Installer (utilisateur)

`EliteTune-1.0.0-Setup.exe` (dossier `dist\`) :

- **Pour tous les utilisateurs** (Program Files, droits administrateur) ou **pour moi seulement**
  (`%LOCALAPPDATA%\Programs\EliteTune`, sans droits administrateur) : l'installeur pose la question.
- Page **Pilotes** : détecte ViGEmBus et HidHide et propose de les installer depuis leurs paquets officiels avec
  `winget` (console visible, licence acceptée en cochant la case). Le résultat est vérifié par la présence du
  service, pas par le seul code de retour. HidHide demande un redémarrage.
- Installation silencieuse : `Setup.exe /VERYSILENT [/CURRENTUSER]` n'installe **aucun pilote**, sauf avec
  `/INSTALLDRIVERS=1`.
- Désinstallation : restaure d'abord HidHide si une session de masquage était restée ouverte
  (`EliteTuneGuard --restore`), demande s'il faut supprimer les profils (non par défaut), laisse les pilotes
  installés (Paramètres > Applications pour les retirer).
- Non signé numériquement : SmartScreen peut afficher « Windows a protégé votre ordinateur » (Informations
  complémentaires > Exécuter quand même). Vérifier l'empreinte SHA-256 affichée par le script de construction.

Construire l'installeur (Inno Setup 6 : `winget install JRSoftware.InnoSetup`) :

```powershell
powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1
```

Le script compile en Release, lance les tests (pas d'installeur si un test échoue), puis produit
`dist\EliteTune-<version>-Setup.exe` et son SHA-256. Version unique : `project(VERSION)` dans `CMakeLists.txt`.

## Mises à jour

Paramètres & logs > **Mises à jour** :

- **Rechercher une mise à jour** interroge `api.github.com/repos/<dépôt>/releases/latest` en HTTPS (WinHTTP).
  Seule la requête part : aucune donnée de l'appli n'est envoyée. Option **Vérifier au démarrage**
  (désactivée par défaut). Une puce « Mise à jour x.y.z » apparaît alors dans la barre du haut.
- Version plus récente : notes de version, puis **Télécharger**. Le fichier va dans
  `%LOCALAPPDATA%\EliteTune\updates`. Sa taille et son SHA-256 sont comparés à ceux publiés : champ `digest`
  de GitHub, ou fichier `.sha256` publié à côté. Un fichier non conforme est supprimé.
- **Installer et redémarrer** (refusé tant que la sortie virtuelle est active) : EliteTune se ferme d'abord
  complètement (HidHide restauré, session sauvegardée). L'installeur se lance ensuite en mode silencieux,
  barre de progression visible, puis relance EliteTune. Le mode d'installation existant (tous les utilisateurs
  ou moi seulement) est repris. Pour tous les utilisateurs, Windows demande une confirmation. Profils et
  pilotes ne sont pas touchés.
- Refusés : brouillons, pré-versions, tag qui n'est pas une version (`v1.0.1`), lien hors de
  `github.com/<dépôt>/releases/download/`, publication sans empreinte.
- Limite : l'installeur n'est pas signé. L'empreinte protège d'un fichier abîmé ou modifié en route, pas d'un
  compte GitHub compromis.

Publier une version :

1. Augmenter `project(EliteTune VERSION x.y.z)` dans `CMakeLists.txt`.
2. Construire en indiquant le dépôt (il est compilé dans l'appli) :
   `powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1 -Repo compte/EliteTune`
3. Créer la publication `vx.y.z` sur GitHub avec `EliteTune-x.y.z-Setup.exe` et son `.sha256` (le script
   affiche la commande `gh release create`). Ni brouillon, ni pré-version.

Une version construite sans `-Repo` n'a pas de source de mise à jour (« non configurée »).

## Bluetooth
L'Elite Series 2 en Bluetooth passe aussi par XInput (pilote Windows `xinputhid`) : lecture, traitement,
sortie virtuelle et diagnostics sont identiques à l'USB.

- Identifiants reconnus : PID `0B05` (Bluetooth classique) et `0B22` (Bluetooth LE, firmware récent), sous les
  deux formes d'identifiant Windows (`VID&0002045e`, `VID&02045e`). Non vérifiés sur la manette.
- Transport déduit du chemin PnP quand le PID n'est pas répertorié.
- Batterie : palier XInput (vide, faible, moyenne, pleine) affiché dans l'en-tête ; pas de pourcentage, et rien
  en USB (XInput répond « filaire »).
- Taux de rapport plus bas et plus irrégulier qu'en USB : la carte Taux de rapport l'indique. Le câble reste
  préférable en compétition.
- **À vérifier sur la manette** : que HidHide masque bien l'Elite en Bluetooth (la sonde « ce que voit un jeu »
  le dit en direct), et le taux réel.

## Prérequis (développement)

- **Visual Studio 2022** (ou Build Tools) avec « Développement Desktop en C++ ».
- Pour la sortie virtuelle (optionnels, l'appli fonctionne en lecture seule sans eux) :
  - **ViGEmBus** : pilote signé, projet archivé (plus de mises à jour). `winget install ViGEm.ViGEmBus`
  - **HidHide** : pilote signé, maintenu. `winget install Nefarius.HidHide` (redémarrage demandé)

## Compiler

```powershell
cmake --preset vs2022
cmake --build --preset release
ctest --preset release
.\build\vs2022\bin\Release\EliteTune.exe
```

`EliteTuneGuard.exe` est produit à côté d'`EliteTune.exe` : il doit rester dans le même dossier.

> Chemin de projet très long (> ~120 caractères) : MSBuild échoue avec `FTK1011`. Utiliser un dossier
> de compilation court : `cmake -S . -B C:\b\elitetune -G "Visual Studio 17 2022" -A x64`.

## Tester sans manette

`EliteTuneFakePad.exe [secondes] [motif]` crée une manette Xbox 360 virtuelle (ViGEmBus requis) qui
joue un mouvement reproductible : `circle` (défaut), `sweep`, `still` (drift simulé), `hold` ou `flick` (lâchers répétés, pour le test de retour au centre)
(positions fixes, pour comparer la sortie traitée au calcul). EliteTune la voit comme une manette
générique, pas comme une Elite : le masquage HidHide ne s'applique donc pas.

## Fonctionnement de la sortie

Activation : manette virtuelle créée → son slot XInput est exclu de la lecture (pas de boucle de retour) →
recopie branchée dans le thread temps réel → HidHide : EliteTune autorisé, nœuds HID / USB / XUSB de l'Elite
masqués, masquage activé.

Désactivation (BYPASS, fermeture, plantage via le garde-fou) : HidHide remis **dans son état d'origine**
(seuls nos ajouts sont retirés : une config DS4Windows existante est préservée) → manette virtuelle retirée.
Sécurité : si l'Elite se déconnecte, la manette virtuelle est remise au neutre (pas de stick « collé »).

L'état de restauration est écrit dans `%LOCALAPPDATA%\EliteTune\cloak_state.json` **avant** toute modification.

## Valider P1 (go/no-go, sur ta machine)

1. Installer ViGEmBus et HidHide, redémarrer si demandé.
2. Lancer EliteTune, brancher l'Elite en USB, **Activer la sortie** (masquage coché).
   Si HidHide demande les droits administrateur : bouton « Relancer en administrateur ».
3. Carte Sortie virtuelle : « Les jeux ne voient que la manette virtuelle ». Sinon débrancher/rebrancher l'Elite.
4. Relever la latence ajoutée (objectif p99 < 1 ms) et les échecs (objectif 0).
5. Test en jeu **hors ligne** (stand de tir / entraînement) : la manette répond, aim assist actif.
6. Ctrl+Alt+B en jeu : la manette native revient. Puis fermer EliteTune : rien ne reste masqué.
7. Test plantage : tuer `EliteTune.exe` dans le Gestionnaire des tâches → l'Elite doit redevenir visible
   (journal du garde-fou : `%LOCALAPPDATA%\EliteTune\guard.log`).

## Arborescence

```
src/core/      Pur, sans Windows, testé : types, moteur, diagnostics, profils JSON, taux de rapport
src/device/    Abstraction matérielle : IInputSource, XInput, descripteurs, scan PnP, batterie
src/output/    Sortie : IOutputSink, ViGEm X360, HidHide CLI, session de masquage réversible
src/runtime/   Thread temps réel (Poller), OutputController, service PnP, journal, stockage des profils
src/guard/     EliteTuneGuard.exe : restauration après arrêt + sonde
src/app/       Interface ImGui / D3D11
tests/         Tests
docs/          Gates, diagnostics, profils, logiciel vs matériel
installer/     Script Inno Setup et texte d'avant installation
assets/        Icône (générée par tools/make_icon.ps1)
tools/         Fausse manette, construction de l'installeur, génération de l'icône
```

## Feuille de route

P0 lecture ✓ → P1 sortie ViGEm + HidHide (codé, validation sur matériel à faire) → **P2 moteur + tests ✓** →
**P3 UI + radar traité ✓** → **P4 tuning fin + gâchettes ✓** → **P5 diagnostics ✓** → **P6 profils ✓** →
**V1 Bluetooth + installeur ✓** (Bluetooth non vérifié sur la manette).
