Corrections de deux bugs signalés.

**Elite Series 2 non reconnue en USB**
Avec le pilote Xbox actuel de Windows, la manette se présente à XInput sous un identifiant générique (045E:02FF). EliteTune la prenait donc pour une manette « générique ». Le modèle est maintenant lu dans la liste des périphériques Windows quand une seule famille de manette Xbox est branchée. Le badge, le masquage HidHide et l'affichage « ce que voient les jeux » en profitent.

**Taux de rapport surestimé (1000 Hz affichés à tort)**
Le taux était calculé à partir de l'intervalle *médian* entre deux rapports, lu toutes les millisecondes. Une manette à 800 Hz s'affichait donc à 1000 Hz. Il est maintenant calculé à partir de l'intervalle *moyen*, qui retrouve la vraie valeur. Au-delà d'environ 900 Hz, la carte indique « > 900 Hz, limite de la mesure » au lieu d'un chiffre inexact.

**Erreur « Création de la manette virtuelle impossible (0xE0000007) »**
Juste après l'installation des pilotes, Windows peut mettre quelques secondes à préparer la manette virtuelle. EliteTune réessaie maintenant automatiquement, et le message indique quoi faire si l'erreur persiste.

**Nouveau**
- Paramètres & logs > Source d'entrée : bouton **Copier le rapport de diagnostic**, à coller dans un message pour signaler un problème. Il contient les identifiants de la manette, la mesure du taux et la liste des périphériques Xbox, sans aucune donnée personnelle.
- Message plus clair quand une publication GitHub est marquée pré-version.
