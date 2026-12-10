# Tests

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 14. Tests

### 14.1 Automatiques

- **`omniprobe`** : charge une DLL sans l'installer (inproc), décode un fichier via WIC,
  écrit un PNG, affiche format de pixels, taille, profil, métadonnées et durée.
  Mode `system` : indique quel décodeur Windows choisit réellement.
- **Tests de référence** : comparaison des PNG produits avec `tests/golden/` (tolérance définie).
- **Tests e2e WIC en CI** (runner Windows) : enregistrement, `CoCreateInstance`, décodage,
  désenregistrement.
- **Fuzzing** : chaque backend, en CI courte à chaque commit et longue chaque nuit.
- **ASan** sur toute la suite de tests.

### 14.2 Corpus

Script `tests/corpus/fetch.ps1` : suites de conformité (libjxl, AVIF/libavif, HEIF),
échantillons RAW libres (raw.pixls.us), fichiers vidéo de test, plus un dossier
`tests/corpus/local/` (non versionné) pour les fichiers personnels de l'humain.

### 14.3 Manuels (`docs/MANUAL_TESTS.md`)

Pour chaque module : miniatures à toutes les tailles, volet de détails, colonnes,
ouverture dans Photos/Paint, couleurs comparées à une référence, comportement sur
fichier corrompu, sur un partage réseau et dans un dossier OneDrive, désinstallation propre.

### 14.4 Définition de « terminé » pour un format

- [ ] Décodé correctement par `omniprobe` sur tout le corpus.
- [ ] Image de référence validée.
- [ ] Miniature et métadonnées visibles dans l'Explorateur (test manuel validé).
- [ ] Raccourci rapide implémenté (§7.2).
- [ ] Fuzzing d'au moins une heure sans plantage, ASan propre.
- [ ] Désinstallation propre, clés restaurées.
- [ ] `PROGRESS.md` mis à jour.
