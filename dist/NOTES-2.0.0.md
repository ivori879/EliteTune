**EliteTune 2.0.0 : réécriture complète en Rust**

Même application, même comportement : tous vos réglages, profils et préférences sont repris tels quels.

**Ce qui change pour vous**
- Interface redessinée avec egui : même organisation en 5 pages, mêmes 4 thèmes (Sombre, Noir profond, Clair, Système) et même choix de taille d'interface.
- Exécutable unique d'environ 12 Mo, sans dépendance à installer.
- Le moteur des sticks, le filtre RC, les courbes et les profils donnent exactement les mêmes résultats : les tests de la version 1.0.6 ont été repris un à un.

**Ce qui ne change pas**
- Mêmes pilotes : ViGEmBus pour la manette virtuelle, HidHide pour le masquage.
- Même garde-fou qui restaure HidHide si EliteTune s'arrête brutalement.
- Même raccourci d'urgence Ctrl+Alt+B.
- Toujours un traitement purement logiciel : rien n'est écrit dans la manette.
