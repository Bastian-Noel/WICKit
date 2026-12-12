# Corpus de test

Non versionné (`.gitignore`). Les fichiers personnels vont dans `tests/corpus/local/`.

- `fetch_raw.ps1` télécharge des RAW d'appareils photo sous licence CC0 (raw.pixls.us), SHA-256 vérifiés ; les tests
  `raw.*` sont ignorés quand le dossier manque. Dossier par défaut : `<dossier de travail>\donnees\corpus\raw`, ou
  `out\work\donnees\corpus\raw` dans un clone simple.
- Les échantillons des autres formats sont **générés** par les outils de test du dépôt (`make_*_samples`) pendant `ctest`.
- Un script de téléchargement des suites de conformité (libjxl, libavif, HEIF) reste à écrire (`docs/TESTING.md` §14.2).
