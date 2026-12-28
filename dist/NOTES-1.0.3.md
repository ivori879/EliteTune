Trois modes par stick dans **Réglage des sticks > Mode**.

**Traitement** : comme avant. Gate, deadzones, filtre RC et courbe sont appliqués.

**Pure Raw** (bypass complet) : le stick est envoyé tel quel, bit pour bit. Les réglages sont conservés mais ignorés, filtre RC compris. Le badge vert « PURE RAW ACTIF » s'affiche, et en haut « Pure Raw · bypass ». Sur l'aperçu, le brut et le traité sont superposés.

**Pure Raw + RC** (nouveau) : le brut, lissé par le filtre RC, et rien d'autre.
- Deadzones à 0 % et courbe linéaire, imposées : le jeu garde ses propres réglages. Vos réglages sont conservés et reviennent quand vous repassez en mode Traitement.
- Seul le bloc **Filtre RC** reste actif : case « Filtre RC », curseur « Coupure » et retard estimé. Le placement avant / après courbe est sans objet dans ce mode, puisqu'il n'y a pas de courbe.
- Badge « PURE RAW + RC ACTIF » et, en haut, « Pure Raw + RC ». Sur l'aperçu, le point traité suit le brut avec le retard du filtre.
- Au repos, le filtre rejoint exactement le brut : la sortie redevient identique, bit pour bit.
- Si vous décochez « Filtre RC » dans ce mode, le stick repasse en bypass complet.

**Autres changements**
- Si les deux sticks ne sont pas dans le même mode, le badge du haut affiche les deux, par exemple « G : Pure Raw + RC · D : Traitement actif ».
- En Pure Raw et en Pure Raw + RC, les zones de deadzone ne sont plus dessinées sur le radar.
- Le journal indique chaque changement de mode de chaque stick.
- Profils : nouveau champ `pure_raw_rc` (schéma 1.0.3, même format 2). Si une 1.0.2 ouvre ce profil, elle l'ignore et le stick reste en Pure Raw simple.
