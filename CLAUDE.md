## Navigation du code (Graphify)

Le graphe du dépôt `ivori879/EliteTune` est indexé par le connecteur Graphify (indexé depuis GitHub, branche `main`).
Avant de rechercher un concept, un flux ou l'impact d'une modification :

1. Vue d'ensemble : `graph_stats` et `graphify_rank_files` (fichiers centraux), ou `query_graph` avec une question générale.
2. Cibler : `query_graph` « <question> » pour un concept ou un flux ; `graphify_impact` « <symbole> » (avec `include_risk=true`) pour l'impact d'une modification ; `graphify_callers` et `graphify_tests_for` pour les appelants et les tests liés.
3. Lire ensuite uniquement les fichiers pertinents avant d'éditer.

Le graphe reflète le dernier commit poussé sur GitHub (`commitSha` dans chaque réponse) : les fichiers modifiés localement depuis peuvent différer. Les liens C++ sont « déduits » : les confirmer dans le code avant un changement délicat.

L'outil en ligne de commande `graphify` (`graphify query`, `graphify affected`, `graphify-out/GRAPH_REPORT.md`) n'est pas installé sur ce poste.
