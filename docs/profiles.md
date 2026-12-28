# Profils (P6)

Un profil ne contient que des **réglages logiciels EliteTune** (sticks et gâchettes). Rien n'est écrit dans
la manette, et les profils matériels de l'Elite (bouton de profil, app Xbox Accessoires) n'en savent rien.

## Où

| Fichier | Contenu |
|---|---|
| `%LOCALAPPDATA%\EliteTune\profiles\<nom>.json` | un profil par fichier, modifiable à la main |
| `%LOCALAPPDATA%\EliteTune\session.json` | réglages en cours, profil chargé, « Traitement actif » ; sauvegardé automatiquement (au plus 1×/s et à la fermeture) |

Écritures atomiques (fichier `.tmp` puis remplacement). Suppression = corbeille Windows.

## Format (version 1)

```json
{
  "format": "EliteTune.profile",
  "version": 1,
  "name": "Warzone précis",
  "game": "Warzone",
  "notes": "",
  "_scope": "Réglages logiciels EliteTune (Windows). Rien de ceci n'est écrit dans la manette.",
  "sticks": {
    "left":  { "gate": "RoundDiagonal", "inner": 0.05, "outer": 0.02, "antiDeadzone": 0.0,
               "center": [0.0, 0.0], "curve": [[0, 0], [0.5, 0.36], [1, 1]] },
    "right": { "...": "idem" }
  },
  "triggers": {
    "lt": { "inner": 0.0, "outer": 0.0, "antiDeadzone": 0.0, "curve": [[0, 0], [1, 1]] },
    "rt": { "...": "idem" }
  }
}
```

Valeurs en fractions (0.05 = 5 %). `gate` : `Radial`, `Square` ou `RoundDiagonal`. Courbe : 2 à 12 points [x, y].

## Lecture

- Refusé : JSON invalide, `format` différent, `version` absente ou plus récente que l'application.
- Toléré, avec un avertissement dans les logs : champ absent (valeur par défaut), mauvais type, gate inconnue
  (Radial), valeur hors plage (ramenée dans la plage), courbe désordonnée (triée, rendue monotone, départ en 0),
  champ inconnu (ignoré).
- `enabled` (« Traitement actif ») n'est pas dans le profil : charger un profil ne change ni ce choix ni la sortie
  virtuelle, qui reste toujours inactive au démarrage.

## Interface

- Liste : double-clic ou **Charger** (confirmation si des réglages en cours seraient perdus), **Comparer**,
  **Exporter…**, **Supprimer** (corbeille), **Importer…** (jamais d'écrasement : « nom (2) » si le nom existe ;
  le profil importé n'est pas chargé), **Ouvrir le dossier**.
- Réglages en cours : nom, jeu, notes ; état (non enregistrés / identiques / modifiés) ; **Enregistrer**
  (confirmation avant d'écraser un autre profil), **Annuler les modifications**, **Nouveau**, **Copier le JSON**.
- Comparateur : sortie en fonction de l'entrée (axe X ou diagonale pour les sticks, course pour les gâchettes),
  réglages en cours en vert contre un profil ou les valeurs par défaut en indigo, tableau des différences en ambre.
- En-tête : profil chargé, en vert s'il est identique, en ambre s'il a été modifié.

Code : `rust/et-core/src/profile.rs` (pur, testé), `rust/elitetune/src/runtime/profile_store.rs` (fichiers),
page dans `rust/elitetune/src/ui/profiles.rs`.
