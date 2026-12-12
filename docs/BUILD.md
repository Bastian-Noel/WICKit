# Compilation rapide et partage

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 11. Compilation rapide et partage

### 11.1 Presets CMake

| Preset | Contenu |
|---|---|
| `dev` | Debug, ASan, modules choisis, fuzzers |
| `release` | Tous les modules sauf plugins HEVC logiciels et SDK propriétaires |
| `full` | Tout, y compris HEVC logiciel et encodeurs |
| `minimal` | `core` + `img_legacy` + `img_web` (validation rapide) |

Options : `OMNI_MODULE_HEIF`, `OMNI_MODULE_WEB`, `OMNI_MODULE_RAW`, `OMNI_MODULE_PRO`,
`OMNI_MODULE_LAYERS`, `OMNI_MODULE_LEGACY`, `OMNI_MODULE_VECTOR`, `OMNI_MODULE_VIDEO`,
`OMNI_MODULE_VIDEO_PRO`, `OMNI_HEVC_SOFTWARE`, `OMNI_ENCODERS`, `OMNI_FUZZERS`.
`OMNI_FUZZ_SECONDS` (20 par défaut) : durée de chaque test de fuzz ; `tools/build.ps1 -Tests quick|full|long|none`
choisit le niveau de tests (`docs/TESTING.md` §14.5).
Chaque option active la *feature* vcpkg correspondante dans `vcpkg.json`.

### 11.2 Accélérer la compilation

1. **Bundle de dépendances précompilées** (prévu, pas encore publié ; aujourd'hui vcpkg compile les dépendances et son cache les garde) : la CI construira les dépendances de chaque module
   (`vcpkg export`) et publiera `deps-<triplet>-<module>-<hash>.zip` dans les Releases.
   `build.ps1` télécharge le bundle correspondant au hash de `vcpkg.json` : l'utilisateur
   ne compile que le code du projet (quelques minutes au lieu de 30 à 60 sans bundle).
   Le bundle public n'inclut pas les décodeurs HEVC logiciels ; `-WithHevc` les compile localement.
2. **Cache binaire vcpkg** (`VCPKG_BINARY_SOURCES`) : dossier local par défaut, flux NuGet
   GitHub Packages en option.
3. **sccache** pour le cache de compilation (clang-cl et MSVC).
4. Ninja, en-têtes précompilés pour `core`, compilation parallèle.
5. **FFmpeg minimal** : `--disable-everything` puis activation des seuls démuxeurs et
   décodeurs listés dans `formats.toml` (script `tools/gen_ffmpeg_config.py`, à écrire avec le module vidéo).
6. Ne compiler que les modules cochés.

### 11.3 `tools/build.ps1`

- Vérifie les prérequis (VS Build Tools, CMake, Ninja, Git ; Rust seulement si `VECTOR`)
  et propose de les installer via `winget`.
- Paramètres : `-Preset`, `-Modules`, `-WithHevc`, `-WithEncoders`, `-NoBundle`, `-Arch x64|arm64`.
- Produit `out/<preset>/package/` prêt pour l'installeur.
