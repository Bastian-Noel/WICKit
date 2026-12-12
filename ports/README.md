# Ports overlay vcpkg

Ce dossier contient les ports vcpkg absents du registre officiel
(libbpg, libflif, grok, resvg, pdfium-binaries…). Il est déclaré dans
`vcpkg-configuration.json` (`overlay-ports`).

| Port | Version | Pour | Remarques |
|---|---|---|---|
| `ffmpeg` | 9.1 (copie du port vcpkg 9.1#3, registre `fca880ab`) | `img_heif` (plugin `heif-ffmpegdec.dll` : HEIC, BPG) | Correctif `0100-hevc-disable-intra-boundary-filter.patch` : H.265 8.4.4.2.6 `disableIntraBoundaryFilter` (RDPCM implicite + `cu_transquant_bypass`), absent de libavcodec ; sans lui les BPG sans perte de `bpgenc` sont mal décodés (`docs/notes/bpg.md`) |
| `libbpg` | 0.9.8 (archive bellard.org, SHA-512 vérifié) | tests de `img_heif` (BPG) | Encodeur seulement (`bpgenc` + encodeur HEVC JCTVC), bibliothèque statique pour `make_bpg_samples`, jamais livrée ; MIT + BSD-3-Clause. Le décodeur de libbpg (fork LGPL de libavcodec) n'est pas compilé |
| `libflif` | 0.4 (dernière, projet archivé) | `img_web` (FLIF) | Bibliothèques statiques sans libpng : `flif_dec` (décodeur, Apache-2.0, seule liée dans la DLL) et `flif` (encodeur, LGPL-3.0+, tests seulement) |
| `libraw` | 0.22.3 (copie du port vcpkg, baseline `cdf9806d`) | `img_raw` | `-DENABLE_X3FTOOLS=ON` : décodeur Sigma/Foveon X3F (`.x3f`) compilé ; reste identique au port du registre |
| `libheif` | 1.23.7 (copie du port vcpkg, baseline `cdf9806d`) | `img_heif` | Correctif : `LIBHEIF_PLUGIN_PATH` ignoré (aucun plugin chargé depuis un dossier désigné par l'environnement du processus hôte) |
| `resvg` | 0.51.0 (commit `b923c756`, SHA-512 vérifié) | `img_vector` (SVG, SVGZ) | API C (`crates/c-api`) compilée par cargo en bibliothèque statique, CRT statique (`+crt-static`) ; Apache-2.0 OR MIT ; correctif : `<image>` ne lit jamais de fichier ; crates téléchargées par cargo (`--locked`, réseau requis) ; liste des crates et licences dans `share/resvg/crates.txt` |

Les fichiers de ces ports (`portfile.cmake`, `vcpkg.json`, `usage`, scripts) sont dérivés des ports du registre vcpkg
(MIT, Copyright Microsoft Corporation) ou écrits dans le même format ; les correctifs (`*.patch`) suivent la licence du
logiciel qu'ils modifient. Voir `docs/LICENSING.md`.
