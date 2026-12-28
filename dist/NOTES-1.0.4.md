**Nouvelle courbe concave / convexe**

Réglage des sticks > **Courbe concave / convexe** : un curseur de −1,00 à +1,00, centré sur 0 (linéaire). Il est indépendant du filtre RC, qui reste en Hz et désactivé par défaut.

Formule, appliquée à l'amplitude x du stick (de 0 à 1), avec le sens et l'angle conservés :
- **0** : y = x (linéaire, exact).
- **Négatif (concave)** : y = x^p avec p = 1 / (1 + 2|c|), donc p entre 1/3 et 1. Les petits mouvements au centre sont amplifiés. À 10 % de stick, la sortie vaut 31,6 % pour c = −0,5 et 46,4 % pour c = −1.
- **Positif (convexe)** : y = x^p avec p = 1 + 2c, donc p entre 1 et 3. Le centre est adouci. À 10 % de stick, la sortie vaut 1 % pour c = +0,5.
- La courbe vaut toujours 0 au centre et 100 % au bord, et elle est toujours croissante.

Sous le curseur s'affichent en direct l'exposant p et les valeurs de sortie à 10 % et à 25 % de stick. Le graphe entrée / sortie montre la courbe résultante en vert. Si vous avez aussi des points sur la courbe, celle-ci reste dessinée en ambre.

**Modes**
- **Traitement** : centre → deadzones → [RC avant courbe] → courbe à points → **courbe concave / convexe** → anti-deadzone → gate → [RC après courbe].
- **Pure Raw** : bypass complet, inchangé. Deadzones, courbes et filtre RC sont ignorés.
- **Raw + Traitement** (remplace « Pure Raw + RC ») : deadzones à 0 %, pas de gate, pas de courbe à points. Seuls la courbe concave / convexe, appliquée au brut, et le filtre RC facultatif sont pris en compte.
  - Le filtre RC n'est plus coché automatiquement quand on choisit ce mode.
  - Avec la courbe à 0 et le filtre décoché, le mode équivaut à Pure Raw.
  - Les coins du carré brut sont transmis tels quels.

**Attention** : sans deadzone, une courbe concave amplifie aussi le drift du stick au repos. Gardez une deadzone dans le jeu.

**Profils** : nouveau champ `curve_expo` (schéma 1.0.4). Les anciens profils se chargent avec la courbe à 0 : leur effet ne change pas.
