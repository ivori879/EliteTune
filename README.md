# EliteTune

Réglage logiciel de la manette **Xbox Elite Wireless Controller Series 2** sous Windows : zones mortes,
courbes de réponse, gâchettes, diagnostic des sticks et profils. Pensé pour les FPS compétitifs.

> **Tout est traité par Windows.** EliteTune n'écrit rien dans la manette : débranchez-la, branchez-la sur
> une console ou un autre PC, elle est exactement comme avant.
>
> **Aucune macro, aucun anti-recul, aucune aide à la visée.** EliteTune transforme seulement la position
> instantanée des sticks et des gâchettes, comme le réglage de zone morte d'un jeu.

---

## Sommaire

1. [Installer](#installer)
2. [Comment ça marche](#comment-ça-marche)
3. [Prise en main](#prise-en-main)
4. [Les pages de l'application](#les-pages-de-lapplication)
5. [Mises à jour](#mises-à-jour)
6. [Bluetooth](#bluetooth)
7. [Désinstaller](#désinstaller)
8. [Problèmes fréquents](#problèmes-fréquents)
9. [À savoir avant de jouer en ligne](#à-savoir-avant-de-jouer-en-ligne)

---

## Installer

**Configuration :** Windows 10 (1809 ou plus récent) ou Windows 11, 64 bits.

1. Téléchargez `EliteTune-x.y.z-Setup.exe` dans la section [**Releases**](../../releases/latest).
2. Lancez-le. L'installeur n'est **pas signé numériquement** : Windows SmartScreen peut afficher
   « Windows a protégé votre ordinateur ». Cliquez sur **Informations complémentaires** puis
   **Exécuter quand même**.
3. Choisissez **pour tous les utilisateurs** (droits administrateur) ou **pour moi seulement**.
4. Page **Pilotes requis** : EliteTune a besoin de deux pilotes gratuits, signés, d'autres projets :
   - **ViGEmBus** : crée la manette virtuelle que les jeux vont lire ;
   - **HidHide** : cache la vraie Elite aux jeux, pour qu'ils ne voient pas deux manettes.

   S'ils manquent, l'installeur propose de les installer depuis leurs paquets officiels (via `winget`).
   HidHide demande un **redémarrage** de Windows.

Sans ces pilotes, EliteTune fonctionne quand même en **lecture seule** : affichage, tests et réglages en
aperçu, mais les jeux ne reçoivent pas les réglages.

**Vérifier le fichier (facultatif) :** chaque version publie un fichier `.sha256`. Dans PowerShell :

```powershell
Get-FileHash .\EliteTune-1.0.0-Setup.exe -Algorithm SHA256
```

L'empreinte affichée doit être identique à celle du fichier `.sha256`.

---

## Comment ça marche

```
 Elite Series 2  ──►  EliteTune (lecture 1000 fois/s)  ──►  manette virtuelle Xbox 360  ──►  jeu
   (cachée aux jeux        zones mortes, courbes,               (ViGEmBus)
    par HidHide)           gâchettes
```

1. EliteTune lit la manette via XInput, 1000 fois par seconde.
2. Il applique vos réglages (zones mortes, gate, courbe, gâchettes).
3. Il envoie le résultat à une **manette virtuelle Xbox 360**. C'est elle que le jeu utilise.
4. HidHide **cache la vraie Elite** aux jeux, pour qu'ils ne voient que la manette virtuelle.

Le calcul lui-même prend moins d'une microseconde. Le délai réellement ajouté entre la lecture et
l'envoi à la manette virtuelle est mesuré en continu et affiché dans la carte **Sortie virtuelle**
(ligne « Ajoutée »).

**Sécurité :** le masquage HidHide est toujours réversible. Si EliteTune se ferme, plante ou est tué,
un petit programme garde-fou (`EliteTuneGuard.exe`) remet HidHide comme avant : la manette n'est jamais
« perdue ».

---

## Prise en main

1. **Branchez la manette** (câble USB recommandé) et lancez EliteTune. Le bandeau du tableau de bord
   affiche « Elite Series 2 détectée ».
2. **Réglez vos sticks** dans **Réglage des sticks**, puis cochez **Traitement actif**.
3. Sur le **Tableau de bord**, carte **Sortie virtuelle** : laissez **Masquer l'Elite aux jeux** coché et
   cliquez sur **Activer la sortie**.
4. Lancez votre jeu. Il voit une manette Xbox 360 qui reçoit vos réglages.

**Arrêt d'urgence : bouton BYPASS** (en haut à droite) ou **Ctrl + Alt + B**, même en jeu. La manette
virtuelle est retirée, HidHide est restauré, le jeu retrouve l'Elite d'origine sans traitement.

Vos réglages en cours sont enregistrés automatiquement et retrouvés au prochain lancement. La sortie
virtuelle, elle, est toujours **inactive au démarrage** : c'est vous qui l'activez.

---

## Les pages de l'application

### Tableau de bord

Tout en direct : position des deux sticks (brut en bleu, traité en vert), gâchettes, boutons, taux de
rapport (nombre de mises à jour par seconde envoyées par la manette) et état de la sortie virtuelle.

Les boutons **Brut / Traité / Zones / Grille** sous chaque radar affichent ou masquent les calques :

- **Zones** : zone morte et limite de saturation, en ambre ;
- **Grille** : où arrivent, après traitement, des cercles et des rayons réguliers ; on voit la déformation.

Les **palettes arrière** ne sont pas visibles par Windows (XInput). Assignez-les à des boutons standard
dans l'application **Accessoires Xbox** : EliteTune les verra alors comme ces boutons.

### Réglage des sticks

| Réglage | Effet |
|---|---|
| **Gate Radial** | Zone morte ronde, direction conservée. En diagonale, chaque axe plafonne à 71 %. |
| **Gate Square** | Zone morte par axe. Diagonales à 100 %, mais une « croix morte » près des axes. |
| **Gate Round Diagonal** | Zone morte ronde puis diagonales à 100 %, sans croix morte. Légère déformation entre axes et diagonales. |
| **Zone morte intérieure** | Centre sans réponse : absorbe le bruit et le drift au repos. Par défaut 5 %. |
| **Zone morte extérieure** | Bord où la sortie est déjà à 100 %. Par défaut 2 %. |
| **Anti-deadzone** | Sortie minimale dès la zone morte franchie, pour compenser la zone morte du jeu. |
| **Courbe de réponse** | **Linéaire**, **Précision** et **Très précis** (plus lent au centre, pour viser finement), **Réactif** (plus vif au centre). Ajoutez jusqu'à 12 points, à déplacer à la souris ou à saisir en chiffres. La courbe reste toujours croissante. |

Astuce : maintenez **Maj** en déplaçant un curseur pour un réglage fin.

**Gâchettes** (même page) : début de course ignoré, fin de course à 100 % (tir complet sans enfoncer à
fond) et courbe.

**Lier gauche / droite** recopie chaque modification sur l'autre stick ; **Copier vers l'autre** le fait
une seule fois.

### Tests & diagnostic

Mesure le **signal brut** de la manette, avant tout traitement :

- **Repos (drift)** : posez la manette, ne touchez à rien. Mesure le décalage du centre et le bruit, et
  propose une zone morte intérieure (et éventuellement une correction du centre).
- **Retour au centre** : poussez le stick à fond puis lâchez-le, plusieurs fois. Mesure où il revient.
- **Circularité** : faites des tours complets, bord contre bord. Montre si le contour est rond et propose
  une zone morte extérieure.
- **Résolution** : bougez lentement. Mesure la finesse réelle des valeurs.

Une suggestion ne s'applique que si vous cliquez dessus.

### Profils & comparateur

- Donnez un nom aux réglages en cours (ex. « Warzone précis ») et **Enregistrez**.
- **Charger**, **Exporter**, **Importer** : les profils sont des fichiers JSON lisibles, dans
  `%LOCALAPPDATA%\EliteTune\profiles`. Un profil supprimé va dans la corbeille.
- Le **comparateur** superpose la courbe des réglages en cours et celle d'un profil (ou des valeurs par
  défaut), sur l'axe ou en diagonale, avec un tableau des différences.

### Paramètres & logs

État de la manette (modèle, transport, batterie), de la boucle de lecture, des pilotes et du masquage,
liste des périphériques Xbox, **mises à jour** et **journal**. **Exporter les logs** crée un fichier texte
dans `%LOCALAPPDATA%\EliteTune\logs`, à joindre à un rapport de bug.

---

## Mises à jour

**Paramètres & logs > Mises à jour :**

- **Rechercher une mise à jour** interroge cette page GitHub. Option **Vérifier au démarrage** (désactivée
  par défaut). Seule la requête part : aucune donnée personnelle n'est envoyée.
- Si une version plus récente existe : notes de version, puis **Télécharger**. Taille et empreinte
  SHA-256 du fichier sont comparées à celles publiées ici ; un fichier non conforme est supprimé.
- **Installer et redémarrer** : EliteTune se ferme proprement, l'installeur s'ouvre avec sa barre de
  progression, puis EliteTune se relance. Profils, réglages et pilotes sont conservés.
  Installation pour tous les utilisateurs : Windows demande une confirmation.

Par sécurité, l'installation est refusée tant que la sortie virtuelle est active (pas de mise à jour en
pleine partie) : cliquez d'abord sur **BYPASS**.

---

## Bluetooth

La manette fonctionne aussi en Bluetooth, avec le niveau de batterie dans la barre du haut (4 paliers :
vide, faible, moyenne, pleine ; Windows ne donne pas de pourcentage).

Le Bluetooth envoie moins de mises à jour, moins régulières, et il est sensible aux interférences
(Wi-Fi 2,4 GHz). **En compétition, préférez le câble.**

---

## Désinstaller

**Paramètres Windows > Applications > EliteTune > Désinstaller.**

- HidHide est d'abord restauré si un masquage était resté actif.
- On vous demande si vous voulez supprimer vos profils (non par défaut).
- Les pilotes **ViGEmBus** et **HidHide** restent installés (d'autres logiciels peuvent s'en servir).
  Pour les retirer, cherchez-les dans le même menu Applications.

---

## Problèmes fréquents

**Le jeu voit deux manettes / mes réglages ne s'appliquent pas.**
Vérifiez que **Masquer l'Elite aux jeux** était coché avant **Activer la sortie**, et que HidHide est
installé (Windows redémarré). Si l'Elite reste visible, débranchez-la et rebranchez-la. La carte
Sortie virtuelle indique en direct ce que voient les jeux.

**Le jeu ne réagit plus du tout à la manette.**
Cliquez sur **BYPASS** (ou Ctrl + Alt + B) : tout revient à la normale. Le bouton **Restaurer HidHide**
(Paramètres & logs) retire aussi un masquage resté actif par accident, sans toucher aux règles HidHide
que vous auriez créées vous-même.

**« Manette générique » au lieu de « Elite Series 2 ».**
EliteTune reconnaît l'Elite par son identifiant matériel. Les autres manettes XInput fonctionnent, mais
le masquage ne s'applique qu'à l'Elite.

**Mes palettes arrière ne font rien.**
Normal : Windows ne les expose pas. Assignez-les dans l'application **Accessoires Xbox**.

**SmartScreen bloque l'installeur.**
L'installeur n'est pas signé. **Informations complémentaires > Exécuter quand même**, après avoir vérifié
l'empreinte SHA-256 si vous le souhaitez.

**Les mises à jour disent « GitHub limite les requêtes ».**
GitHub autorise 60 vérifications par heure et par connexion. Réessayez plus tard.

---

## À savoir avant de jouer en ligne

- Une manette virtuelle (ViGEmBus) est un dispositif connu et légitime, mais **certains anti-cheats
  peuvent la signaler ou la refuser**. Le risque n'est pas nul : renseignez-vous sur le jeu concerné.
- EliteTune ne s'injecte dans aucun jeu, ne lit pas leur mémoire et n'automatise aucune action.
- En cas de doute, **BYPASS** : le jeu revoit la manette d'origine, sans aucun traitement.

---

*EliteTune n'est ni affilié à Microsoft ni approuvé par Microsoft. Xbox et Xbox Elite sont des marques de
Microsoft.*

## Compiler depuis les sources

Architecture, compilation (CMake + Visual Studio 2022), tests et publication : voir [docs/developpement.md](docs/developpement.md).

## Composants tiers

EliteTune utilise des bibliothèques libres :

- [Dear ImGui](https://github.com/ocornut/imgui) et [ImPlot](https://github.com/epezent/implot) (MIT) : interface et graphiques.
- [ViGEmClient](https://github.com/nefarius/ViGEmClient) (MIT) : manette virtuelle.
- [nlohmann/json](https://github.com/nlohmann/json) (MIT) : profils.
- [FreeType](https://freetype.org) (licence FTL) : rendu du texte. Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.
