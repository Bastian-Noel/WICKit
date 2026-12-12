# Tests

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 14. Tests

### 14.1 Automatiques

- **`wickitprobe`** : charge une DLL sans l'installer (inproc), décode un fichier via WIC,
  écrit un PNG, affiche format de pixels, taille, profil, métadonnées et durée.
  Mode `system` : indique quel décodeur Windows choisit réellement.
- **Tests de référence** : comparaison des PNG produits avec `tests/golden/` (tolérance définie).
- **Tests e2e WIC en CI** (runner Windows) : enregistrement, `CoCreateInstance`, décodage,
  désenregistrement.
- **Fuzzing** : chaque backend, en CI courte à chaque commit et longue chaque nuit.
- **ASan** sur toute la suite de tests.

### 14.2 Corpus

Script `tests/corpus/fetch_raw.ps1` (écrit : RAW CC0 de raw.pixls.us) ; à écrire : suites de conformité (libjxl, AVIF/libavif, HEIF),
échantillons RAW libres (raw.pixls.us), fichiers vidéo de test, plus un dossier
`tests/corpus/local/` (non versionné) pour les fichiers personnels de l'humain.

### 14.3 Manuels (`docs/MANUAL_TESTS.md`)

Pour chaque module : miniatures à toutes les tailles, volet de détails, colonnes,
ouverture dans Photos/Paint, couleurs comparées à une référence, comportement sur
fichier corrompu, sur un partage réseau et dans un dossier OneDrive, désinstallation propre.

### 14.4 Définition de « terminé » pour un format

- [ ] Décodé correctement par `wickitprobe` sur tout le corpus.
- [ ] Image de référence validée.
- [ ] Miniature et métadonnées visibles dans l'Explorateur (test manuel validé).
- [ ] Raccourci rapide implémenté (§7.2).
- [ ] Fuzzing d'au moins une heure sans plantage, ASan propre.
- [ ] Désinstallation propre, clés restaurées.
- [ ] `PROGRESS.md` mis à jour.

### 14.5 Niveaux de tests : quoi, quand, comment

> Ajouté le 2026-12-11 (voir `docs/DECISIONS.md`). Mis en œuvre par `cmake/WickitTesting.cmake` et
> `tools/build.ps1 -Tests`.

**Types de tests.** Chaque test reçoit automatiquement, d'après son nom, une étiquette CTest de type et une étiquette
de module (`legacy`, `raw`, `cli`, `core`…) :

| Étiquette | Tests | Ce qu'ils vérifient |
|---|---|---|
| `unit` | `*.unit`, `core.registration`, `formats.table`, `cli.runtime`, `pro.backends` | Logique interne, table des formats, copie du runtime |
| `e2e` | `<module>.e2e`, `<module>.<format>.e2e`, `wickitprobe.e2e`, `cli.e2e` | Échantillons générés décodés par `wickitprobe` via WIC, PNG comparés aux références, contrat JSON de la CLI |
| `registration` | `<module>.registration.e2e` | Installation, modification, désinstallation dans une clé de test `HKCU\Software\WICKitTest-<nom>-<pid>`, registre restauré |
| `fuzz` | `<module>.<format>.fuzz` | libFuzzer pendant `WICKIT_FUZZ_SECONDS` secondes, avec ASan |

**Niveaux** (`tools\build.ps1 -Tests <niveau>`) :

| Niveau | Contenu | Quand | Durée (16 cœurs, 7 modules image) |
|---|---|---|---|
| `quick` (par défaut) | `unit` + `e2e` + `registration`, sans fuzz | Après chaque build de développement | ≈ 2 min 15 (27 tests) |
| `full` | `quick` + tous les fuzz de 20 s | Avant chaque fusion dans `main` | ≈ 2 min 30 (51 tests) ; avant : ≈ 15 min, un test à la fois |
| `long` | Seulement les fuzz, 3600 s chacun (`-FuzzSeconds` pour changer) | Fin de jalon, ou la nuit (§14.4 : « fuzzing d'au moins une heure ») | ≈ 1 h × (nombre de fuzz / tests en parallèle) |
| `none` | Rien (build et paquet) | Build `release` de diffusion, ARM64 | — |

Le Bac à sable (`tools/sandbox/test-registration.ps1`) et les tests manuels (`docs/MANUAL_TESTS.md`) restent en fin de
jalon.

Mesures du 2026-12-12 (preset `dev`, ASan, `-j 10`, une autre compilation en cours sur la machine). Le plus long
est `raw.e2e` (≈ 100 s : 12 fichiers RAW réels, vérifiés 6 à la fois, `WICKIT_TEST_WORKERS`) : il fixe la durée de `quick`.

**Parallélisme.** Les tests tournent en parallèle (`ctest -j`) : par défaut un test par processeur logique, au plus un
par 1,5 Go de RAM (un fuzzer ASan peut monter à 2 Go) ; `-Jobs N` pour forcer. C'est sûr parce que chaque test a son
propre dossier de travail et chaque test d'enregistrement sa propre clé de registre. Un nouveau test doit respecter ces
deux règles ; sinon, lui donner la propriété `RUN_SERIAL`.

**Corpus de départ des fuzz.** Un fuzz qui dépend (`DEPENDS`) du test e2e qui écrit son corpus de départ reçoit ce test
comme *fixture* : `ctest -L fuzz` (niveau `long`) relance d'abord le test e2e, et un test e2e en échec fait sauter les
fuzz qui en dépendent au lieu de les lancer sur un corpus vide.

**Délais.** 900 s par test hors fuzz (un décodeur bloqué n'arrête pas la suite), `WICKIT_FUZZ_SECONDS + 300` s par fuzz.

**Lancer une partie à la main** (dans le dossier de build, après un build) :

```powershell
ctest --test-dir <build> -j 16 -L raw            # tout le module raw
ctest --test-dir <build> -j 16 -L registration   # tous les tests d'enregistrement
ctest --test-dir <build> -R '^heif\.' -LE fuzz   # heif sans fuzz
```

**Ajouter un test.** Nommer `<module>.<quoi>.<type>` (`.unit`, `.e2e`, `.registration.e2e`, `.fuzz`) : l'étiquette suit.
Un fuzz utilise `-max_total_time=${WICKIT_FUZZ_SECONDS}`, jamais une durée en dur.
