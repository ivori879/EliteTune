Deux nouveaux réglages par stick : **Pure Raw** et **filtre RC**. Ils se règlent sur chaque stick séparément, ou sur les deux avec « Lier gauche / droite ».

**Pure Raw**
- Réglage des sticks > Mode > **Pure Raw** : le stick est envoyé tel quel, bit pour bit. Aucun centre, deadzone, anti-deadzone, gate, courbe ni filtre n'est appliqué. Les autres réglages sont conservés mais ignorés.
- Le badge « TRAITEMENT INACTIF » s'affiche, et sur le radar le point brut et le point traité sont superposés.
- Le bouton **BYPASS** (ou Ctrl+Alt+B) passe désormais aussi tout le traitement en Pure Raw, en moins d'une milliseconde, puis arrête la sortie virtuelle comme avant.

**Filtre RC (passe-bas du premier ordre)**
- Il lisse le micro-jitter du capteur. Fréquence de coupure réglable de 10 à 250 Hz (60 Hz par défaut).
- Il utilise le vrai temps écoulé entre deux cycles de la boucle à 1 kHz. Ce temps est limité à 50 ms en cas de gel du PC.
- Il est remis à zéro à la connexion et à la déconnexion de la manette, et quand on change de mode : la sortie repart de la position du moment, sans rampe.
- Deux placements possibles :
  - **Après courbe** (par défaut) : filtre la sortie envoyée au jeu ; le retard est le même partout.
  - **Avant courbe** : lisse le jitter avant qu'une courbe raide ne l'amplifie.
- Le retard estimé s'affiche sous le réglage. À 60 Hz : 2,7 ms pour un mouvement lent, et 95 % d'un mouvement brusque atteint en 8 ms.
- Quand le stick s'arrête, le filtre continue de rejoindre la position réelle à 1 kHz : la sortie ne reste pas figée en retrait.

**Ordre de traitement d'un stick**
brut → centre → deadzone → [RC avant courbe] → courbe → anti-deadzone → gate → [RC après courbe] → sortie

**Profils**
- Nouveau format 2, schéma « 1.0.2 », avec les champs `pure_raw`, `rc_filter` et `rc_stage`.
- Les profils de la 1.0.0 et de la 1.0.1 sont convertis automatiquement, sans changer leur effet. L'original est gardé à côté (`.json.v1.bak`).
- Un profil créé en 1.0.2 est refusé par la 1.0.0 et la 1.0.1, avec un message clair.

**Journal**
Paramètres & logs indique chaque passage en Pure Raw ou en traitement actif, chaque activation ou changement de placement du filtre RC, et chaque remise à zéro du filtre.
