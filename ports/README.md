# Ports overlay vcpkg

Ce dossier contient les ports vcpkg absents du registre officiel
(libbpg, libflif, grok, resvg, pdfium-binaries…). Il est déclaré dans
`vcpkg-configuration.json` (`overlay-ports`).

| Port | Version | Pour | Remarques |
|---|---|---|---|
| `libflif` | 0.4 (dernière, projet archivé) | `img_web` (FLIF) | Bibliothèques statiques sans libpng : `flif_dec` (décodeur, Apache-2.0, seule liée dans la DLL) et `flif` (encodeur, LGPL-3.0+, tests seulement) |
