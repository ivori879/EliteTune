# Ce que fait EliteTune : logiciel vs matériel

| Élément | Où | Remarque |
|---|---|---|
| Lecture des sticks, gâchettes, boutons | Logiciel (XInput 1.4, pilote Microsoft) | Lecture seule |
| Identification VID/PID | Logiciel (`XInputGetCapabilitiesEx`, lecture seule, non documentée ; repli SetupAPI) | |
| Deadzones, gates, courbes, anti-deadzone | **Logiciel** (EliteTune, à partir de P2) | Actif seulement quand l'app tourne avec la sortie virtuelle |
| Envoi aux jeux | Logiciel (ViGEmBus, manette Xbox 360 virtuelle, P1) | Les jeux voient une manette 360 |
| Masquage de la manette physique | Logiciel (HidHide, P1) | Restauré automatiquement si l'app plante |
| Profils embarqués (3), palettes, courbes de la manette | **Matériel**, via l'app Xbox Accessoires uniquement | EliteTune ne les lit ni ne les écrit |
| Tension des sticks, butées de gâchettes | Mécanique | |

Conséquences :
- Le badge de l'en-tête affiche toujours `MODE LOGICIEL (Windows)`.
- Si un profil embarqué applique une courbe, la manette la fait **avant** EliteTune. Les mesures
  de diagnostic se font donc sur le profil par défaut.
- Quand EliteTune est fermé ou en bypass, les jeux reçoivent la manette native.

## Anti-cheats (rappel de l'étude)

EliteTune n'injecte rien dans les jeux et ne lit pas leur mémoire. Il n'utilise que des pilotes signés
et publics. Il reste un risque non nul que Ricochet (Warzone) ou BattlEye (R6) traitent une manette
virtuelle ou HidHide comme suspects. Il n'y aura jamais de macros, d'anti-recul ni de tir rapide :
uniquement des transformations sans état de la position du stick.
