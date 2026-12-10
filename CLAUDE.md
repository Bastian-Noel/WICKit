# CLAUDE.md — Projet OmniCodec

> Document de référence du projet. À lire en entier avant toute tâche.
> Il décrit l'objectif, l'architecture, les choix techniques, les bonnes pratiques,
> les références GitHub et la feuille de route. Toute déviation doit être notée
> dans `docs/DECISIONS.md`.

---

## 1. Objectif

Fournir sous Windows 10/11 (x64, ARM64) le support natif des formats d'image et
de vidéo modernes, professionnels et anciens que Windows ne gère pas :

- **Photos** : ouverture dans toute appli basée sur WIC (Photos, Visionneuse de photos,
  Paint, Office…), miniatures et métadonnées dans l'Explorateur, écriture quand c'est possible.
- **Vidéos** : miniatures et propriétés (durée, résolution, codec, audio) dans l'Explorateur.
- **Une application portable** (WinUI 3, §10) où l'on coche/décoche les modules et les extensions,
  en mode « binaires précompilés » ou « compilation depuis les sources ».
- **Une compilation rapide** pour quiconque récupère le projet (dépendances précompilées
  et caches, voir §11).

### Non-objectifs

- Lecture vidéo (pas de source Media Foundation pour Films et TV) : seulement miniatures et propriétés.
- Édition de calques (PSD, XCF) : on lit l'image composite.
- Remplacer ce que Windows gère déjà bien (JPEG, PNG, MP4/H.264…) : jamais par défaut.

---

## 2. Règles de travail pour l'IA

1. **Lire ce fichier, `docs/DECISIONS.md` et `docs/PROGRESS.md`** au début de chaque session.
2. **Avancer par petites étapes validées** : un module à la fois, un format à la fois.
   Une étape est terminée seulement quand ses tests passent (voir §14).
3. **S'appuyer sur les références** (§16) : avant d'implémenter une interface ou un format,
   lire le code correspondant dans `reference/` et s'en inspirer. Ne jamais compiler `reference/`.
4. **Pas de code factice** : pas de `TODO` silencieux, pas de fonction vide qui renvoie `S_OK`.
   Une fonction non implémentée renvoie `E_NOTIMPL` et est listée dans `PROGRESS.md`.
5. **Vérifier soi-même** avec l'outil de sonde (`omniprobe`) avant de demander un test manuel.
6. **Ne jamais enregistrer une DLL sur la machine réelle** sans que la désinstallation
   fonctionne. Tests d'intégration dans le Bac à sable Windows (`tools/sandbox/omnicodec.wsb`) ou une VM.
7. **Demander à l'humain** uniquement ce qui exige d'observer Windows (rendu des miniatures,
   couleurs, comportement de l'Explorateur) ou des fichiers réels. Fournir alors une checklist précise.
8. **Tenir à jour** `PROGRESS.md` (fait / en cours / bloqué) et `DECISIONS.md` (choix et raisons).
9. **GUID et valeurs de registre** : toute valeur non définie dans ce document doit être
   vérifiée dans la documentation Microsoft (learn.microsoft.com) ou dans le SDK Windows,
   jamais inventée.
10. **Langue** : code, identifiants et commentaires en anglais ; documentation en français.

---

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

## 6. Interfaces Windows à implémenter

### 6.1 Codec WIC (modules `img_*`)

- `IWICBitmapDecoder` : `QueryCapability`, `Initialize`, `GetContainerFormat`,
  `GetDecoderInfo`, `GetFrameCount`, `GetFrame`, `GetThumbnail`, `GetPreview`,
  `GetColorContexts`, `GetMetadataQueryReader`, `CopyPalette`.
- `IWICBitmapFrameDecode` : `GetSize`, `GetPixelFormat`, `GetResolution`,
  `CopyPixels`, `CopyPalette`, `GetThumbnail`, `GetColorContexts`, `GetMetadataQueryReader`.
- `IWICBitmapSourceTransform` : décodage à taille réduite et rotation (**prioritaire pour les performances**).
- `IWICMetadataBlockReader` : expose les blocs EXIF/XMP bruts ; les lecteurs natifs de WIC les décodent.
- Encodeurs (`IWICBitmapEncoder`, `IWICBitmapFrameEncode`) : jalon 5, formats où c'est possible.

Formats de pixels proposés : `GUID_WICPixelFormat32bppBGRA` (par défaut),
`64bppRGBA` (10 à 16 bits), `64bppRGBAHalf` et `128bppRGBAFloat` (HDR, EXR, JXL flottant).

### 6.2 Shell (modules `video*`, et propriétés d'image si besoin)

- `IThumbnailProvider` + **`IInitializeWithStream`** (jamais `IInitializeWithFile` ;
  ne jamais désactiver l'isolation de processus).
- `IPropertyStore` + `IInitializeWithStream` + `IPropertyStoreCapabilities` :
  `PKEY_Media_Duration` (unités de 100 ns), `PKEY_Video_FrameWidth`, `PKEY_Video_FrameHeight`,
  `PKEY_Video_FrameRate` (images par 1000 s), `PKEY_Video_Compression`, `PKEY_Video_TotalBitrate`,
  `PKEY_Audio_ChannelCount`, `PKEY_Audio_SampleRate`, `PKEY_Title`.
- `IPreviewHandler` : hors périmètre initial.

### 6.3 Enregistrement (à vérifier dans la documentation Microsoft avant usage)

Par décodeur WIC :
- `HKCR\CLSID\{decoder}` : `InprocServer32` (chemin complet), `ThreadingModel=Both`,
  `FriendlyName`, `Author`, `Vendor`, `Version`, `ContainerFormat`, `FileExtensions`,
  `MimeTypes`, `SupportsAnimation`, `SupportsMultiframe`, `SupportsLossless`.
- Sous-clés `Formats` (GUID de formats de pixels) et `Patterns`
  (`Position`, `Length`, `Pattern`, `Mask`, `EndOfStream`).
- Catégorie décodeurs WIC : `HKCR\CLSID\{7ED96837-96F0-4812-B211-F13C24117ED3}\Instance\{decoder}`.
- Catégorie encodeurs WIC : `{AC757296-3522-4E11-9862-C17BE5A1767E}`.

Par extension :
- `HKCR\.ext` : `Content Type`, `PerceivedType`.
- Miniatures : `HKCR\.ext\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}` =
  CLSID du provider (pour les images WIC : le provider photo de Windows ; pour la vidéo : le nôtre).
- Propriétés : `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.ext`.
- Type : `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap` (`picture` / `video`).
- CLSID du provider photo et du gestionnaire de métadonnées photo de Windows,
  valeur `Treatment` pour l'habillage des miniatures vidéo : **à vérifier dans la doc**
  (« How to Write a WIC-Enabled CODEC », « Thumbnail Handlers »).

Règles :
- **Sauvegarder** les valeurs existantes avant d'écrire une clé d'extension, et les restaurer à la désinstallation.
- Ne jamais toucher aux extensions non cochées.
- Après installation ou désinstallation : `SHChangeNotify(SHCNE_ASSOCCHANGED, …)`.

### 6.4 Pack d'icônes (décision du 2026-12-10)

- Par extension : ProgID `OmniCodec.<ext>` avec `DefaultIcon` et `FriendlyTypeName`, ajouté à
  `OpenWithProgids` de l'extension. Noms et emplacements des valeurs **à vérifier dans la doc Microsoft** (règle 9).
- **Ne fournir l'icône que si Windows n'en affiche aucune** : test `AssocQueryStringW(ASSOCSTR_DEFAULTICON)`
  dans la session de l'utilisateur. **Ne jamais remplacer une icône existante** (Adobe pour PSD/AI,
  navigateur ou Inkscape pour SVG, lecteur vidéo associé…).
- Réversible par le même modèle de sauvegarde que les autres clés (`install.json`).
- Icônes par extension (pas selon le contenu) : une couleur par famille, nom du format en badge,
  variantes par extension (`.svgz`, `.psb`…). Champs `icon_family`, `icon_label`, `icon_variant`
  dans `formats.toml`, générées par `tools/gen_icons.py`.

---

## 7. Performance

### 7.1 Règles générales

- `Initialize` ne lit que l'en-tête ; le décodage a lieu au premier `CopyPixels`.
- Lecture directe sur l'`IStream` (lecteurs personnalisés de libheif, libjxl, LibRaw, FFmpeg) ;
  pas de copie complète du fichier sauf si la bibliothèque l'exige.
- Un seul décodage par frame, mis en cache dans l'objet, libéré au destructeur.
- Threads internes limités à 1–2 en contexte miniature (dav1d, libjxl, FFmpeg).
- Limites : 100 Mpx par défaut (configurable), limite mémoire libheif, allocateurs
  personnalisés de libjxl et dav1d branchés sur un budget par décodage.
- Vidéo : délai maximum de 1,5 s par miniature, abandon propre au-delà.

### 7.2 Raccourcis par format (à implémenter systématiquement)

| Raccourci | Formats |
|---|---|
| Miniature embarquée | HEIC, AVIF, RAW, PSD (ressource miniature), EPS (aperçu TIFF/WMF de l'en-tête), AI (miniature XMP), KRA (`preview.png`), EXR (attribut preview) |
| Décodage réduit natif | JPEG XL (DC 1/8), JPEG 2000 (niveaux de résolution), WebP (mise à l'échelle), JPEG embarqués (DCT) |
| Rendu à la taille cible | SVG, AI, EPS |
| Images clés uniquement (`AVDISCARD_NONKEY`), position ~10 %, saut des images noires | Vidéo |
| Pochette intégrée si présente | MKV, MP4, fichiers audio |
| Tuiles en parallèle | HEIC, AVIF, JPEG 2000 |

---

## 8. Couleur, HDR et métadonnées

- Profil ICC exposé via `GetColorContexts` ; profils nclx/CICP convertis en ICC (lcms2).
- Conversion sRGB optionnelle (réglage) pour les applis qui ne gèrent pas la couleur.
- **Orientation** : libheif et libjxl appliquent la rotation ; dans ce cas, annoncer
  l'orientation 1 dans les métadonnées pour éviter une double rotation.
- **EXIF dans HEIF** : sauter les 4 octets d'offset avant de transmettre le bloc.
- Sources des métadonnées : items libheif ; boîtes `Exif`/`xml ` de libjxl ;
  chunks `EXIF`/`XMP `/`ICCP` de WebPDemux ; callbacks et structure TIFF pour les RAW.
- HDR : sortie 16 bits ou flottante quand la source le permet ; pas de réduction 8 bits forcée.
- Métadonnées en lecture seule dans un premier temps.

---

## 9. Sécurité

Nos DLL analysent automatiquement tout fichier affiché dans l'Explorateur.

- **Fuzzing libFuzzer** pour chaque backend (point d'entrée : octets → pixels), en CI.
- **AddressSanitizer** (`/fsanitize=address`) sur les builds de test.
- Lecteurs de buffer à bornes vérifiées (`std::span`) pour tout parsing maison.
- Aucune confiance dans les tailles annoncées par les en-têtes.
- Ghostscript **uniquement hors processus**, avec `-dSAFER`, délai maximum et arrêt forcé.
- Mise à jour régulière des bibliothèques (Dependabot ou script de vérification des versions).
- Les ressources externes des SVG (fichiers, URL) sont ignorées.

---

## 10. Application d'installation (OmniCodec)

> Décision du 2026-12-10 (voir `docs/DECISIONS.md`) : remplace l'installeur Inno Setup prévu au départ.

### 10.1 Principe

Une **application WinUI 3 portable** (`OmniCodec.exe`), sans installateur : elle ne s'installe pas
elle-même. Langage : C# ou C++/WinRT, **à confirmer avec l'humain** avant d'écrire le code.

- Interface moderne : Mica, thème clair/sombre suivant Windows.
- Choix des formats **par famille** (modules) ou **par extension**, généré depuis `formats.toml`.
- **Binaires précompilés** par défaut ; **compilation depuis les sources** en option avancée
  (vérifie VS Build Tools, affiche en direct le journal de `tools/build.ps1`).
- Toute action passe par `omnicodec.exe` (même logique que la CLI, pas de deuxième implémentation).

### 10.2 Fonctions

1. **Installer, modifier, désinstaller** les modules et extensions cochés.
2. **État** : `doctor`, décodeur réellement choisi par WIC pour chaque format, ce que Windows ou un autre
   logiciel gère déjà (non coché par défaut), conflits (extensions du Store, Icaros…).
3. **Formats propriétaires** (SDK Blackmagic RAW, RED ; éventuellement Ghostscript, extension HEVC) :
   l'app ouvre la page officielle, surveille le dossier Téléchargements (`FOLDERID_Downloads`,
   téléchargement terminé, taille stable), vérifie le SHA-256 ou la signature Authenticode, puis active
   le module. Sélection manuelle du fichier et bouton « Passer » toujours possibles.
   CLI équivalente : `omnicodec fetch <sdk>`.
4. **Aperçu** avec la vraie vue de l'Explorateur (`IExplorerBrowser`, `FVM_THUMBNAIL`), mode avant/après ;
   s'appuie sur `omnicodec clear-cache` (cache des miniatures).
5. Options : décodeur HEVC (Media Foundation détecté / FFmpeg / libde265), encodeurs, conversion sRGB,
   prise en charge des extensions déjà gérées par Windows (décoché par défaut), pack d'icônes (§6.4).

### 10.3 Runtime et désinstallation

- L'app est portable, mais le **runtime** est copié dans `C:\Program Files\OmniCodec\`
  (DLL, `omnicodec.exe`, `install.json`) : les DLL enregistrées ne doivent pas dépendre de
  l'emplacement de l'app.
- Entrée dans **Paramètres › Applications** : `UninstallString` vers `omnicodec.exe uninstall --all`
  (noms de valeurs à vérifier dans la doc Microsoft, règle 9), sauvegardée dans `install.json`.
- `omnicodec.exe` gagne : copie des fichiers vers Program Files, création/suppression de l'entrée
  Applications, `uninstall --all` qui supprime aussi le dossier (DLL verrouillées : suppression au
  redémarrage ou redémarrage de l'Explorateur).
- `install.json` liste modules, extensions, icônes et clés sauvegardées (utilisé par `doctor` et la désinstallation).
- CLI équivalente : `omnicodec install --modules heif,web --ext +.jxl,-.flif`,
  `omnicodec uninstall [--all]`, `omnicodec doctor`, `omnicodec clear-cache`, `omnicodec fetch <sdk>`.

---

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
Chaque option active la *feature* vcpkg correspondante dans `vcpkg.json`.

### 11.2 Accélérer la compilation

1. **Bundle de dépendances précompilées** : la CI construit les dépendances de chaque module
   (`vcpkg export`) et publie `deps-<triplet>-<module>-<hash>.zip` dans les Releases.
   `build.ps1` télécharge le bundle correspondant au hash de `vcpkg.json` : l'utilisateur
   ne compile que le code du projet (quelques minutes au lieu de 30 à 60 sans bundle).
   Le bundle public n'inclut pas les décodeurs HEVC logiciels ; `-WithHevc` les compile localement.
2. **Cache binaire vcpkg** (`VCPKG_BINARY_SOURCES`) : dossier local par défaut, flux NuGet
   GitHub Packages en option.
3. **sccache** pour le cache de compilation (clang-cl et MSVC).
4. Ninja, en-têtes précompilés pour `core`, compilation parallèle.
5. **FFmpeg minimal** : `--disable-everything` puis activation des seuls démuxeurs et
   décodeurs listés dans `formats.toml` (script `tools/gen_ffmpeg_config.py`).
6. Ne compiler que les modules cochés.

### 11.3 `tools/build.ps1`

- Vérifie les prérequis (VS Build Tools, CMake, Ninja, Git ; Rust seulement si `VECTOR`)
  et propose de les installer via `winget`.
- Paramètres : `-Preset`, `-Modules`, `-WithHevc`, `-WithEncoders`, `-NoBundle`, `-Arch x64|arm64`.
- Produit `out/<preset>/package/` prêt pour l'installeur.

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
│  ├─ gen_icons.py              pack d'icônes depuis formats.toml (§6.4)
│  ├─ gen_ffmpeg_config.py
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

---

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

---

## 15. Feuille de route

| Jalon | Contenu | Résultat attendu |
|---|---|---|
| **0** | Dépôt, CMake/vcpkg, presets, `core` minimal, `omniprobe`, `check_formats.py`, CI | Build vert, sonde fonctionnelle |
| **1** | `img_legacy`, `img_web` ; enregistrement ; CLI install/uninstall/doctor | Chaîne complète validée, miniatures WebP/JXL |
| **2** | `img_heif` (HEVC via FFmpeg d'abord), `img_raw`, `img_pro` | Couverture des besoins courants |
| **3** | `video` ; application WinUI 3 portable (§10 : installation, état, aperçu), runtime dans Program Files + entrée Applications, `clear-cache`, pack d'icônes (§6.4) ; bundles de dépendances | Première version publiable |
| **4** | Plugin HEVC Media Foundation, `img_layers`, `img_vector` + worker, `video_pro` ; récupération guidée des SDK propriétaires (`omnicodec fetch`) | Couverture complète |
| **5** | Encodeurs WIC, HDR complet, animations, ARM64, fuzzing longue durée | Version aboutie |

---

## 16. Références GitHub

Cloner dans `reference/` (voir `tools/fetch_references.ps1`).

| Projet | Dépôt | Ce qu'on en reprend |
|---|---|---|
| OpenHEIC | github.com/Devesh1312/OpenHEIC | Structure cœur/DLL/sonde, métadonnées dans l'Explorateur, installation, gestion du conflit avec l'extension HEIF du Store |
| jxl-winthumb | github.com/saschanaz/jxl-winthumb | Décodeur WIC JPEG XL, enregistrement |
| jxlrsWIC | github.com/YRSB/jxlrsWIC | CI qui teste la DLL via COM, conversion CICP → contexte couleur |
| maximilians-heic-image-viewer | github.com/mtanabe-sj/maximilians-heic-image-viewer | libheif sur `IStream`, miniature embarquée (C++) |
| Thumbwright | github.com/DailenG/Thumbwright | Aperçus RAW embarqués, installeur WiX, worker isolé |
| QuickView | github.com/justnullname/QuickView | Triplet vcpkg entièrement statique, LibRaw/libjxl/dav1d optimisés |
| wic-imageglass-plugin | github.com/d2phap/wic-imageglass-plugin | Vérification côté appli consommatrice, animations via WIC |
| KImageFormats | github.com/KDE/kimageformats | Parseurs PSD/PSB, XCF, KRA, ORA, TGA, PCX, HDR (à porter hors de Qt) |
| Icaros | github.com/Xanashi/Icaros | Logique miniatures/propriétés vidéo via FFmpeg, cas limites (rotation, fichiers non seekables, pochettes) |
| Windows-classic-samples | github.com/microsoft/Windows-classic-samples | RecipeThumbnailProvider, RecipePropertyHandler |
| WIL | github.com/microsoft/wil | Bibliothèque d'aide COM/RAII |
| pdfium-binaries | github.com/bblanchon/pdfium-binaries | PDFium précompilé |
| resvg | github.com/linebender/resvg | Rendu SVG, API C |
| libheif | github.com/strukturag/libheif | API, plugins, séquences, tuiles |
| Grok | github.com/GrokImageCompression/grok | JPEG 2000 rapide |
| LibRaw | github.com/LibRaw/LibRaw | RAW, aperçus |
| jxl-rs | github.com/libjxl/jxl-rs | Décodeur JXL sûr (évaluation future) |
| vvdec | github.com/fraunhoferhhi/vvdec | VVC optionnel |
| media-autobuild_suite | github.com/m-ab-s/media-autobuild_suite | Build FFmpeg sous Windows |

Règle : on reprend la **logique** (interfaces, clés, cas limites, raccourcis) et on la réécrit
en C++20 + WIL. Seuls les parseurs de KImageFormats sont portés directement.
Les mentions d'origine sont conservées dans `THIRD_PARTY_NOTICES.md`.

---

## 17. Bonnes pratiques Microsoft à respecter

- Handlers basés sur `IInitializeWithStream`, isolation de processus conservée.
- `GetThumbnail(cx)` : `cx` est la taille maximale des deux dimensions ; renvoyer un `HBITMAP`
  32 bits avec `WTSAT_ARGB` si alpha, `WTSAT_RGB` sinon.
- Ne jamais bloquer longtemps : l'Explorateur attend nos réponses.
- Aucune interface utilisateur, aucun accès réseau depuis un handler.
- Tout `HRESULT` d'échec est propre (pas d'exception C++ traversant la frontière COM :
  `try/catch` à chaque point d'entrée, via WIL).
- 64 bits obligatoire pour l'Explorateur ; build 32 bits optionnel pour les vieilles applis.

---

## 18. Support des formats (cible)

✅ complet · ⚠️ partiel · ❌ non

### Photo

| Format | Module | Lecture | Écriture | Notes |
|---|---|---|---|---|
| HEIC / HEIF | heif | ✅ 8–12 bits, tuiles, séquences | ✅ (`ENCODERS` + `HEVC_SOFTWARE`) | Cartes de profondeur ignorées |
| AVIF | heif | ✅ 8–12 bits, alpha, séquences | ✅ (`ENCODERS`) | — |
| JPEG XL | web | ✅ jusqu'au flottant, animation | ✅ | Recompression JPEG sans perte |
| WebP | web | ✅ alpha, animation | ✅ | — |
| RAW | raw | ✅ aperçu + développement | ❌ | DNG 1.7 JXL : SDK DNG requis |
| BPG | heif | ✅ | ✅ | — |
| JPEG 2000 | pro | ✅ 1–16 bits, HTJ2K | ✅ | — |
| FLIF | web | ✅ | ✅ | — |
| SVG | vector | ✅ statique | ❌ | — |
| EPS | vector | ✅ | ❌ | Hors processus |
| AI | vector | ⚠️ si compatible PDF | ❌ | — |
| PSD / PSB | layers | ✅ composite, 8/16/32 bits | ❌ | — |
| XCF | layers | ⚠️ composition des modes courants | ❌ | — |
| KRA / ORA | layers | ✅ | ❌ | — |
| AFPHOTO | — | ❌ | ❌ | Format fermé |
| OpenEXR | pro | ✅ demi/flottant | ✅ | Tone mapping |
| DPX | pro | ✅ | ✅ | Log → linéaire |
| HDR | pro | ✅ | ✅ | Tone mapping |
| TGA, PCX, XPM, PBM/PGM/PPM | legacy | ✅ | ✅ | — |

### Vidéo (miniatures + propriétés)

| Format | Module | Support | Notes |
|---|---|---|---|
| HEVC, AV1, VP8/VP9, WebM, Ogg, MPEG-1/2, Theora | video | ✅ | Ne pas écraser Windows par défaut |
| MPEG audio, AC-3 | video | ⚠️ propriétés + pochette si présente | — |
| FLV, 3GP, DivX/Xvid | video | ✅ | — |
| RM / RMVB | video | ✅ RealVideo 1–4 et 6 | — |
| SWF | video | ⚠️ flux intégrés | Ruffle hors processus en option |
| VOB / IFO | video | ✅ VOB, ⚠️ IFO | libdvdnav |
| H.266 / VVC | video | ✅ | vvdec en option |
| ProRes, ProRes RAW, DNxHD/HR, CineForm | video | ✅ | FFmpeg ≥ 8.0 pour ProRes RAW |
| BRAW, R3D | video_pro | ✅ | SDK propriétaires |

---

## 19. Modèles de fichiers de suivi

### `docs/DECISIONS.md`
```
## AAAA-MM-JJ — Titre de la décision
Contexte : …
Décision : …
Alternatives écartées : …
Conséquences : …
```

### `docs/PROGRESS.md`
```
| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| legacy | TGA | ✅ terminé | corpus OK, fuzz 1h | — |
```
