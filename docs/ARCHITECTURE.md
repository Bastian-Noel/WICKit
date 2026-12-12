# Architecture, choix techniques et bibliothèques

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 3. Architecture

### 3.1 Principe

- Une **bibliothèque statique commune** (`core`) liée dans chaque DLL.
- **Une DLL par groupe de dépendances lourdes** : aucune grosse bibliothèque n'apparaît
  dans deux modules.
- Chaque DLL exporte son propre `DllRegisterServer` / `DllUnregisterServer`
  et n'enregistre **que les extensions cochées** (lues dans la configuration d'installation).
- Une table centrale `formats.toml` associe chaque extension à un module unique.
  La CI vérifie qu'aucune extension n'est revendiquée deux fois.

### 3.2 Modules

| Module | Formats | Bibliothèques | Mécanisme Windows |
|---|---|---|---|
| `core` (statique) | — | libjpeg-turbo, libspng, lcms2, minizip-ng, WIL | Classes COM de base, IStream, couleur, EXIF, redimensionnement |
| `img_heif.dll` | HEIC, HEIF, AVIF, BPG | libheif ≥ 1.21, dav1d, libbpg ; plugin HEVC | Codec WIC |
| `img_web.dll` | WebP, JPEG XL, FLIF | libwebp, libjxl, libflif | Codec WIC |
| `img_raw.dll` | CR2, CR3, NEF, ARW, ORF, RAF, DNG, RW2, PEF… | LibRaw ≥ 0.22 | Codec WIC |
| `img_pro.dll` | EXR, JP2/J2K/JPF, DPX, HDR | OpenEXR 3.x, Grok, décodeur DPX, lecteur RGBE | Codec WIC |
| `img_layers.dll` | PSD, PSB, XCF, KRA, ORA | Parseurs portés de KImageFormats, minizip-ng, libspng | Codec WIC |
| `img_legacy.dll` | TGA, PCX, XPM, PBM, PGM, PPM, PAM | Parseurs portés de KImageFormats, stb | Codec WIC |
| `img_vector.dll` + `vector_worker.exe` | SVG, SVGZ, AI, EPS | resvg (API C), PDFium (pdfium-binaries), Ghostscript (hors processus) | Codec WIC |
| `video.dll` | FLV, RM, RMVB, VOB, IFO, OGV, OGM, 266/VVC, MOV ProRes/DNxHR, AVI exotiques, MKV, WebM, 3GP… | FFmpeg ≥ 8.0 (build minimal), dav1d, libdvdnav/libdvdread, vvdec (option) | IThumbnailProvider + IPropertyStore |
| `video_pro.dll` (option) | BRAW, R3D | SDK Blackmagic RAW, SDK RED (téléchargés manuellement) | IThumbnailProvider + IPropertyStore |
| `plugins/hevc_mf.dll` | (HEVC pour HEIC) | Media Foundation | Plugin de décodage libheif |
| `plugins/hevc_ffmpeg.dll` | (HEVC pour HEIC) | libavcodec (décodeur hevc seul) | Plugin de décodage libheif |
| `plugins/hevc_de265.dll` | (HEVC pour HEIC) | libde265 | Plugin de décodage libheif (dernier recours) |
| `omnicodec.exe` | — | — | CLI : install, uninstall, doctor, probe, clear-cache |

### 3.3 Décodage HEVC (pour HEIC)

Ordre de priorité à l'exécution :
1. **Media Foundation**, si l'extension HEVC de Microsoft (payante ou constructeur) est présente.
2. **FFmpeg (libavcodec hevc)**, si le plugin a été compilé.
3. **libde265**, si le plugin a été compilé.
4. Sinon : le module n'enregistre pas `.heic` / `.heif` et `doctor` l'indique.

Les plugins logiciels HEVC sont désactivés dans les presets « publics » (`release`)
et activés dans le preset `full` (voir §11).

---

## 4. Choix techniques

| Sujet | Choix | Raison |
|---|---|---|
| Langage | C++20 (C++23 si disponible pour `std::expected`) | Toutes les meilleures bibliothèques sont en C/C++ ; SDK BRAW/R3D en C++ |
| Compilateurs | MSVC (VS 2022+) et clang-cl | clang-cl souvent plus rapide sur dav1d/FFmpeg/libjxl |
| Build | CMake ≥ 3.28 + Ninja + CMakePresets | Presets partagés, builds parallèles |
| Dépendances | vcpkg en mode manifeste, triplet statique, ports overlay pour ce qui manque | Versions figées, cache binaire |
| COM | WRL (`Microsoft::WRL::RuntimeClass`) + **WIL** | Refcount automatique, RAII, gestion des HRESULT |
| CRT | Statique (`/MT`) dans chaque DLL | Aucune dépendance à charger dans le processus hôte |
| DLL externes (FFmpeg, PDFium, plugins) | `/DELAYLOAD` + hook qui appelle `LoadLibraryExW` avec **chemin complet** | Le processus hôte ne cherche pas dans notre dossier |
| Interdit | `SetDllDirectory`, `SetCurrentDirectory`, état global modifiable du processus hôte | On est invité dans le processus d'une autre appli |
| Rust | Uniquement resvg, consommé via son API C (bibliothèque statique) | Pas de code maison en Rust |
| Threading COM | `ThreadingModel=Both`, objets protégés par verrou interne | Exigé par WIC et le Shell |

### Options de compilation (Release)

`/O2 /GL /Gy /Gw /sdl /guard:cf /Zc:__cplusplus /permissive- /utf-8`,
édition de liens `/LTCG /OPT:REF /OPT:ICF /CETCOMPAT /DYNAMICBASE /HIGHENTROPYVA`.
Assembleur activé (NASM) pour dav1d, libjpeg-turbo et FFmpeg.
Détection du CPU à l'exécution conservée (Highway dans libjxl, dav1d) : pas de `/arch:AVX2` global.

---

## 5. Bibliothèques

| Bibliothèque | Version minimale | Usage | Notes |
|---|---|---|---|
| libheif | 1.21 | HEIC/AVIF, séquences, tuiles | Utiliser la limite mémoire de sécurité ; build avec plugins |
| dav1d | récente | Décodage AV1 | Plus rapide que libaom en décodage |
| SVT-AV1 **ou** libaom | récente | Encodage AVIF (option `ENCODERS`) | Un seul des deux |
| x265 | récente | Encodage HEIC (option `ENCODERS` + `HEVC_SOFTWARE`) | — |
| libbpg | dernière | BPG | Port overlay |
| libjxl | récente | JPEG XL lecture/écriture | jxl-rs à évaluer plus tard comme décodeur sûr |
| libwebp (+ demux/mux) | récente | WebP | Toujours à jour (faille critique en 2023) |
| libflif | dernière | FLIF | Port overlay ; projet archivé |
| LibRaw | 0.22 | RAW | Aperçus JPEG/JXL/H.265 redirigés vers les autres décodeurs |
| Grok | récente | JPEG 2000 / HTJ2K | Plus rapide qu'OpenJPEG, décodage par région |
| OpenEXR | 3.x | EXR | — |
| libjpeg-turbo | récente | Aperçus JPEG (RAW, PSD, EXIF) | Décodage réduit DCT 1/2, 1/4, 1/8 |
| libspng | récente | PNG (KRA, ORA) | — |
| lcms2 | récente | ICC, conversion sRGB optionnelle | — |
| minizip-ng | récente | KRA, ORA | — |
| resvg (capi) | récente | SVG | Rendu statique, pas d'animation |
| PDFium | binaires de bblanchon/pdfium-binaries | AI compatible PDF | DLL chargée en différé |
| Ghostscript | récente | EPS, anciens AI | **Uniquement dans `vector_worker.exe`**, avec `-dSAFER` |
| FFmpeg | 8.0 (8.1 conseillé) | Vidéo | Build minimal généré depuis `formats.toml` |
| libdvdread / libdvdnav | récente | IFO / structure DVD | — |
| vvdec | récente | VVC (option) | Le décodeur natif FFmpeg suffit par défaut |
| SDK Blackmagic RAW, SDK RED | officiels | BRAW, R3D | Téléchargement manuel, chemin passé à CMake |

---

## 12. Structure du dépôt

```
omnicodec/
├─ CLAUDE.md
├─ formats.toml                 table extension → module, MIME, motifs, options
├─ vcpkg.json                   features par module
├─ vcpkg-configuration.json
├─ CMakeLists.txt
├─ CMakePresets.json
├─ cmake/                       fonctions communes, delay-load, options
├─ ports/                       ports overlay vcpkg (libbpg, libflif, grok, resvg, pdfium-binaries…)
├─ core/                        bibliothèque statique commune
├─ modules/
│  ├─ heif/  web/  raw/  pro/  layers/  legacy/  vector/  video/  video_pro/
├─ plugins/hevc/                mf/  ffmpeg/  de265/
├─ app/omnicodec/               CLI : install, uninstall, doctor, probe, clear-cache
├─ ui/                          application WinUI 3 portable (§10)
├─ tools/
│  ├─ build.ps1
│  ├─ make-icons.py             pack d'icônes (.ico) depuis assets/icons/source (§6.4)
│  ├─ gen_ffmpeg_config.py       (prévu : FFmpeg minimal, module vidéo)
│  ├─ check_formats.py          vérifie l'unicité des extensions
│  └─ sandbox/omnicodec.wsb     configuration du Bac à sable Windows
├─ tests/
│  ├─ corpus/                   fichiers de test (non versionnés, script de téléchargement)
│  ├─ golden/                   images de référence
│  ├─ fuzz/                     harnais libFuzzer
│  └─ e2e/                      tests WIC via CoCreateInstance
├─ reference/                   dépôts clonés pour inspiration (jamais compilés, ignorés par git)
└─ docs/
   ├─ DECISIONS.md
   ├─ PROGRESS.md
   └─ MANUAL_TESTS.md           checklists de tests sous Windows
```

---

## 13. Couche commune (`core`)

- `ComBase` : fabrique de classes multi-CLSID, compteurs globaux pour `DllCanUnloadNow`.
- `StreamReader` : lecture bornée et seek sur `IStream` ; adaptateurs pour libheif,
  libjxl, LibRaw et FFmpeg (`AVIOContext`).
- `Backend` : interface commune à tous les formats :
  `probe(bytes)`, `readInfo()`, `decode(rect, scale, pixelFormat)`,
  `embeddedThumbnail(maxSize)`, `metadataBlocks()`, `colorProfile()`, `frameCount()`.
- `WicDecoder<Backend>` / `WicFrame<Backend>` : implémentation WIC générique.
- `Resize` (qualité élevée, SIMD), `Color` (lcms2), `Exif` (offsets, orientation).
- `Registry` : écriture/sauvegarde/restauration des clés, lecture de `install.json`.
- `Log` : journal ETW ou fichier dans `%LOCALAPPDATA%\OmniCodec\logs` (désactivé par défaut).
