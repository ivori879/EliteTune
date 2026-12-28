**Deux modes raw clairement séparés**

- **Pure Raw** (strict) : bypass total. Deadzones, courbes et filtre RC sont ignorés. Le brut est envoyé tel quel, bit pour bit, et l'aperçu « traité » reste identique au « brut ».
- **Raw + Courbe + RC** (anciennement « Raw + Traitement ») : aucune deadzone logicielle (0 %), pas de gate, pas de courbe à points. Deux réglages indépendants :
  - **Courbe** : de −10 à +10, centrée sur 0. En dessous de 0, la courbe est concave et amplifie les micro-mouvements au centre (y = x^p avec p < 1).
  - **Filtre RC** : case à cocher et curseur « Coupure » en Hz, avec le retard estimé en ms.

**Ordre du traitement en Raw + Courbe + RC**
- Par défaut, le filtre RC est appliqué **avant** la courbe : brut → RC → courbe.
- L'option « Après courbe » reste disponible : brut → courbe → RC.
- Ce choix est propre à ce mode. En mode Traitement, le filtre reste « après courbe » par défaut.

**Mesure à connaître** (bruit de ±0,2 %, courbe −5, filtre à 30 Hz)
- **Stick au centre** : le placement **après courbe** laisse 3 fois moins de bruit (0,42 % contre 1,37 %). Une courbe concave est très raide près du zéro, ce qui amplifie le petit reste laissé par le filtre.
- **Stick décentré** : les deux placements se valent.
- Si le réticule tremble au repos avec une courbe concave, essayez « Après courbe ».

**Indicateurs**
- Badge vert « RAW + COURBE + RC ACTIF ». À côté, le détail des réglages, par exemple « courbe −5.0 · RC 60 Hz avant courbe ».
- Le badge du haut affiche le mode de chaque stick.
- Le journal indique les changements de mode et de place du filtre.

**Profils** : nouveau champ `raw_rc_stage` (schéma 1.0.5). Absent, il vaut « avant courbe ».
