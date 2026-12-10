# Ports overlay vcpkg

Ce dossier contient les ports vcpkg absents du registre officiel
(libbpg, libflif, grok, resvg, pdfium-binaries…). Il est déclaré dans
`vcpkg-configuration.json` (`overlay-ports`).

| Port | Version | Pour | Remarques |
|---|---|---|---|
| `libflif` | 0.4 (dernière, projet archivé) | `img_web` (FLIF) | Bibliothèques statiques sans libpng : `flif_dec` (décodeur, Apache-2.0, seule liée dans la DLL) et `flif` (encodeur, LGPL-3.0+, tests seulement) |
| `libheif` | 1.23.7 (copie du port vcpkg, baseline `cdf9806d`) | `img_heif` | Correctif : `LIBHEIF_PLUGIN_PATH` ignoré (aucun plugin chargé depuis un dossier désigné par l'environnement du processus hôte) |
| `resvg` | 0.51.0 (commit `b923c756`, SHA-512 vérifié) | `img_vector` (SVG, SVGZ) | API C (`crates/c-api`) compilée par cargo en bibliothèque statique, CRT statique (`+crt-static`) ; Apache-2.0 OR MIT ; correctif : `<image>` ne lit jamais de fichier ; crates téléchargées par cargo (`--locked`, réseau requis) ; liste des crates et licences dans `share/resvg/crates.txt` |
