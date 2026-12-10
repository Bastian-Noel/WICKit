# Mentions des tiers

| Composant | Licence | Utilisation |
|---|---|---|
| WIL (Windows Implementation Libraries) — Microsoft | MIT | En-têtes liés dans `core` |
| libwebp — Google | BSD-3-Clause | Lié dans `img_web.dll` |
| libjxl — JPEG XL authors | BSD-3-Clause | Lié dans `img_web.dll` |
| libflif_dec (FLIF 0.4) — Jon Sneyers, Pieter Wuille | Apache-2.0 | Décodeur seul, lié dans `img_web.dll` |
| libflif (FLIF 0.4, encodeur) — Jon Sneyers, Pieter Wuille | LGPL-3.0-or-later | Seulement dans l'outil de test `make_web_samples`, jamais distribué |
| libheif 1.23.7 — struktur AG | LGPL-3.0-or-later | `heif.dll`, DLL séparée chargée par `img_heif.dll` (remplaçable par l'utilisateur) ; port overlay modifié (`ports/libheif`) |
| dav1d — VideoLAN | BSD-2-Clause | Dans le plugin `heif-dav1d.dll` |
| FFmpeg (libavcodec, libavutil) 9.1 — FFmpeg developers | LGPL-2.1-or-later | Dans le plugin `heif-ffmpegdec.dll` (preset `full`, option `OMNI_HEVC_SOFTWARE`), DLL séparée remplaçable |
| x265 — MulticoreWare | GPL-2.0-or-later | Seulement dans le plugin `heif-x265.dll` copié à côté de l'outil de test `make_heif_samples`, jamais distribué |
| libavif — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |
| libaom — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |

Les mentions des projets dont la logique est reprise (§16 de `CLAUDE.md`) seront
ajoutées ici au fur et à mesure.
