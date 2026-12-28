# Gates et pipeline de traitement (implémenté en P2 : `rust/et-core/src/engine.rs`)

Entrée : position brute normalisée `v = (x, y)` dans [-1, 1]², `r = |v|`, `θ = atan2(y, x)`.
Paramètres par stick : deadzone intérieure `di`, deadzone extérieure `de` (`0 ≤ di < 1 - de`),
anti-deadzone `ad`, courbe `C : [0,1] → [0,1]` croissante avec `C(0) = 0`.

## Pipeline (ordre fixe)

1. Normalisation int16 → [-1, 1]
2. Correction du centre (décalage de drift calibré en P5, désactivé par défaut)
3. Gate : Radial, Square ou Round Diagonal (ci-dessous)
4. Courbe `C`
5. Anti-deadzone
6. Bornage, puis retour en int16

**Réversible :** le bypass (P1) court-circuite les étapes 2 à 6, et la sortie est alors exactement le brut.
**Visible :** le radar dessine la deadzone intérieure (disque ombré), la limite extérieure (cercle ou carré
selon la gate), le curseur brut et le curseur traité.

## Radial

Deadzone appliquée à la norme, l'angle est conservé.

```
si r ≤ di           : out = 0
sinon               : r' = clamp((r - di) / (1 - de - di), 0, 1)
                      out = (cos θ, sin θ) · C(r')
```
Avantage : aucune distorsion d'angle. Limite : la sortie est un disque et n'atteint pas (1, 1).
Radar : disque intérieur `di`, cercle extérieur `1 - de`.

## Square Gate

Deadzone axe par axe, la sortie couvre le carré entier.

```
pour a ∈ {x, y} :
  si |a| ≤ di       : a' = 0
  sinon             : a' = sign(a) · C(clamp((|a| - di) / (1 - de - di), 0, 1))
```
Avantage : diagonales pleines, mouvements purement horizontaux faciles. Limite : une « croix » morte
autour des axes, et l'angle est déformé près des axes.
Radar : croix ombrée de demi-largeur `di`, carré extérieur `1 - de`.

## Round Diagonal

Base radiale, puis projection disque → carré pour atteindre (1, 1) en diagonale.

```
u = sortie Radial (disque unité)
out = mapping elliptique disque → carré :
  X = ½·√(2 + u.x² − u.y² + 2√2·u.x) − ½·√(2 + u.x² − u.y² − 2√2·u.x)
  Y = ½·√(2 − u.x² + u.y² + 2√2·u.y) − ½·√(2 − u.x² + u.y² − 2√2·u.y)
```
Avantage : deadzone ronde et sans croix, et la sortie couvre le carré XInput (diagonales à 100 %).
Limite : légère déformation d'angle hors axes et diagonales.
Radar : disque intérieur `di`, carré extérieur, et une option pour afficher la grille déformée.

## Anti-deadzone

Pour toute entrée hors deadzone (`r' > 0`) : `m = ad + (1 − ad) · m`, appliquée à la norme (Radial,
Round Diagonal) ou par axe (Square). Elle sert à franchir la deadzone **du jeu**. Il vaut mieux régler
la deadzone du jeu au minimum que d'empiler les deux.

## Courbe

Points de contrôle (12 au plus), interpolation cubique d'Hermite **monotone** (Fritsch-Carlson) :
la courbe passe par les points et ne recule jamais entre eux. `C(0) = 0` est imposé. Au-delà du dernier
point, la sortie reste à sa valeur (palier).

## Gâchettes (P4)

Course `x = v / 255`. Début ignoré `di`, fin de course déjà à 100 % `de`, anti-deadzone `ad`, courbe `C` :

```
si x ≤ di : out = 0
sinon     : out = C(clamp((x − di) / (1 − de − di), 0, 1)), puis ad + (1 − ad) · out si ad > 0
```
Avec des réglages neutres, les 256 valeurs sont inchangées (testé). Les crans matériels de l'Elite
(trigger locks) agissent dans la manette, avant EliteTune : le logiciel ne voit que la course rapportée.

## Mise en œuvre

- Désactivé (défaut) : la sortie est le brut **bit pour bit**.
- Les réglages sont copiés vers le thread temps réel par un `try_lock` : il n'attend jamais l'interface.
  À chaque changement, l'état courant est renvoyé avec les nouveaux réglages.
- L'interface affiche la sortie traitée avec **la même fonction** `ProcessStick` que le thread temps réel.
- Round Diagonal est calculée en double précision : près des coins, la projection a une pente infinie
  et l'arrondi float y serait amplifié. Au coin exact, l'écart reste sous 1e-3 (seuil du test), soit moins d'un dixième de pour cent.
- Coût mesuré : environ 0,3 µs par état (deux sticks, Round Diagonal, courbe de 12 points).

## Tests (`rust/et-core/tests/core.rs`)

- Sortie finie et bornée pour toutes les gates et des réglages extrêmes, y compris en entrée NaN ou infinie.
- Paramètres invalides ramenés dans leurs plages.
- Square sans réglage ⇒ identité ; Radial sans réglage ⇒ identité dans le disque, angle conservé.
- Deadzone intérieure : zéro dedans, continuité au bord. Deadzone extérieure : 100 % atteint à `1 − de`.
- Monotonie radiale (Radial, Round Diagonal), anti-deadzone, croix morte de Square Gate.
- Round Diagonal : (√½, √½) → (1, 1), axes conservés. Correction de centre.
- Courbe : identité, monotonie, passage par les points, nettoyage de points invalides.
- Aller-retour int16 exact sur les 65 536 valeurs. Boutons, gâchettes et horodatage inchangés.
