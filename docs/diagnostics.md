# Tests & Diagnostic (P5)

Tous les tests mesurent le **signal brut XInput**, avant EliteTune. Rien n'est écrit dans la manette.
Une suggestion ne modifie les réglages logiciels du stick que si l'utilisateur clique dessus ; elle est
alors visible et modifiable dans Stick Tuning.

Code : `rust/et-core/src/diagnostics.rs` (pur, testé dans `rust/et-core/tests/core.rs`), page dans `rust/elitetune/src/ui/diagnostics.rs`.

## Repos (drift)

Manette posée, sticks lâchés, pendant 2 à 15 s (5 s par défaut). Échantillonné à chaque image de l'interface,
donc pondéré dans le temps : la manette n'envoie rien quand rien ne bouge.

| Mesure | Définition |
|---|---|
| Décalage moyen | moyenne des positions (x, y) |
| Bruit σ | √(var x + var y) |
| Écart max au centre mesuré / au zéro | pire distance à la moyenne / à (0, 0) |

Suggestions : `inner = clamp(1,25 · écart + 0,5 %, 1 %, 30 %)`
- sans correction : écart = écart max au zéro, centre remis à zéro ;
- avec centre corrigé : `center` = décalage moyen, écart = écart max au centre mesuré (deadzone plus petite).

Repères du verdict (indicatifs, pas une norme) : < 2 % sain, 2 à 6 % léger, > 6 % marqué.

## Retour au centre

Machine à états : armée quand |v| > 85 %, lâcher détecté quand |v| < 25 %, position relevée une fois stable
(déplacement < 0,4 % pendant 150 ms) ou après 1 s. Reprise en main avant la stabilisation : le lâcher est
ignoré. Arrêt automatique après 8 lâchers, suggestion à partir de 3.

Le retour varie d'un lâcher à l'autre à cause du frottement du mécanisme : c'est ce test qui fixe la deadzone
utile. Suggestion : `inner = clamp(1,25 · pire retour + 0,5 %)`, centre à zéro.

## Circularité

72 secteurs de 5°. Chaque rapport (pas seulement chaque image) met à jour le rayon maximal du secteur ;
seules les positions au-delà de 50 % comptent. Couverture, rayon moyen / min / max, erreur moyenne |r − 1|.

- Rayon > 100 % : la plage XInput est un carré, les diagonales peuvent dépasser le cercle.
- Rayon min < 85 % : contour incomplet, aucune suggestion.
- Rayon min entre 85 et 99 %, couverture ≥ 95 % : `outer = 1 − rayon min + 1 %`, pour que la sortie atteigne
  100 % dans toutes les directions (gates Radial et Round Diagonal).

## Résolution

Valeurs int16 distinctes par axe et pas = PGCD des écarts entre valeurs observées voisines, butées exclues ;
estimation à partir de 32 valeurs. Bits ≈ log2(65536 / pas). Un pas de 1 ne prouve pas 16 bits réels :
le bruit du capteur remplit aussi les valeurs intermédiaires.

## Tester sans manette

`EliteTuneFakePad.exe 300 still` (drift +3 % / −2 %, bruit 1 %), `flick` (lâchers), `circle` (cercle au bord
puis spirale). La fausse manette étant logicielle, la résolution mesurée est de 16 bits.
