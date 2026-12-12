# Notes du format BPG (module `img_heif`, branche `feat/bpg`)

Langue : français ; code et identifiants en anglais. À fusionner par le coordinateur
(`PROGRESS.md`, `DECISIONS.md`, `THIRD_PARTY_NOTICES.md`).

## 1. État

Décodeur BPG (spécification 0.9.5) dans `modules/heif/src/bpg.cpp`, enregistré dans `img_heif.dll`.
Le conteneur est analysé dans `bpg.cpp` (lectures bornées) ; le flux HEVC est décodé par le plugin
libheif `heif-ffmpegdec.dll` (libavcodec), piloté directement par son interface de plugin
(`library.cpp/.h`). Le décodeur de libbpg (fork non maintenu de 2014) n'est pas utilisé.
Sans plugin HEVC (preset `release`, CLAUDE.md §3.3), `open()` échoue et `formats.toml`
(`requires_any = ["heif-ffmpegdec.dll"]`) laisse `.bpg` non enregistré.

## 2. Fonctionnalités prises en charge

- Tous les formats de pixels BPG : gris, 4:2:0 (deux positions de chroma), 4:2:2, 4:4:4, RGB (4:4:4),
  alpha simple ou prémultiplié, plan « W » (CMYK, converti en RGB par R*W, G*W, B*W).
- Espaces de couleur YCbCr BT.601/709/2020, YCgCo, RGB ; plage limitée ou complète.
- Profondeur 8 bits (sortie BGRA8) et 9 à 12 bits (sortie RGBA16).
- Profil ICC (extension 2) ; vignette incorporée (extension 4, BPG imbriqué).
- Animations : toutes les images exposées (durées, nombre de boucles, EXIF et XMP non exposés :
  pas encore de lecteur de métadonnées dans le noyau).
- Suréchantillonnage de chroma et conversions couleur reproduisant libbpg 0.9.8.

## 3. Cas refusés

- Profondeur 13 et 14 bits (libavcodec décode le HEVC jusqu'à 12 bits).
- Fichier tronqué : les tailles de l'en-tête ne sont jamais crues (longueur d'extension, longueur
  des données, nombre d'images alpha/W égal à celui des images couleur). Quand
  `picture_data_length = 0` (cas de `bpgenc`), les données vont jusqu'à la fin du fichier et un
  fichier coupé reste bien formé ; libavcodec masque alors la fin manquante. `BpgImage::checkTail`
  décode le dernier NAL une seconde fois avec 16 octets sentinelles ajoutés : une tranche complète
  ne lit rien après son bit d'arrêt, donc l'image est identique ; une tranche coupée donne une image
  différente et le décodage échoue (`WINCODEC_ERR_BADIMAGE`, wickitprobe code 2). Même principe que FLIF
  (`modules/web/src/flif.cpp`). Coût : décodage doublé jusqu'à l'unité d'accès finale.
- En-têtes absurdes (dimensions, tailles ue7 non minimales, extensions hors du fichier), JUNK.

## 4. Correction des pixels sans perte

`bpgenc -lossless` active `implicit_rdpcm` avec `cu_transquant_bypass`. libavcodec n'implémente pas
`disableIntraBoundaryFilter` (H.265 8.4.4.2.6) : les modes verticaux et horizontaux recevaient un
filtre de bord qui fausse les pixels de ces fichiers (écart max 15 sur un échantillon animé).
Le correctif est le patch `ports/ffmpeg/0100-hevc-disable-intra-boundary-filter.patch` (port overlay
`ports/ffmpeg`, copie du port vcpkg 9.1). La cause est donc dans le décodeur de référence
utilisé, pas dans la conversion ni dans la référence du test.

## 5. Tests (preset `dev` uniquement, 2026-12-10)

Commande : `tools/build.ps1 -Preset dev -Modules heif` (journal `journaux/bpg-build-1.log`).
Résultat : `100% tests passed, 0 tests failed out of 9`, ASan actif :
`heif.e2e`, `heif.bpg.e2e` (pixels ≤ tolérance 2, fichiers tronqués à la moitié refusés avec code 2,
fichiers corrompus, profondeur 14 bits refusée), `heif.avif.fuzz`, `heif.bpg.fuzz`, `heif.heic.fuzz`
(20 s chacun), `core.unit`, `core.registration`, `formats.table`, `wickitprobe.e2e`.
Échantillons générés par `modules/heif/tests/make_bpg_samples.cpp` (encodeur de référence `bpgenc`).
Aucun avertissement `/W4` dans le journal. Pas de build `release` ni de bac à sable.

## 6. Licences libbpg à ajouter à THIRD_PARTY_NOTICES.md (à ne pas éditer ici)

- libbpg 0.9.8 (`bpgenc`, glue) — Fabrice Bellard : MIT ; tests seulement (`make_bpg_samples`), jamais distribué.
- Encodeur HEVC JCTVC (HM) inclus dans libbpg — ITU/ISO/IEC : BSD-3-Clause ; tests seulement.
- Port overlay `ports/libbpg` : encodeur seul ; le décodeur LGPL de libbpg et la glue x265 (GPL) ne sont pas compilés.
- FFmpeg est déjà listé (LGPL-2.1-or-later) ; ajouter la mention du patch `0100-hevc-disable-intra-boundary-filter.patch`.
- Dépendances de test : libpng, libjpeg-turbo, zlib (déjà couvertes si listées).

## 7. Reste à faire

- Métadonnées : EXIF, XMP, durées d'images et boucle des animations quand le noyau aura un lecteur.
- BPG 13 et 14 bits (hors de portée de libavcodec).
- Tester le chemin Windows réel (galerie Photos, Explorateur) ; vérifier le preset `full` avec le plugin livré.
- Évaluer le coût du double décodage de contrôle de troncature sur de grandes images ; proposer le
  patch RDPCM en amont de FFmpeg.
- Build `release` et bac à sable en fin de jalon.
