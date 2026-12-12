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
| OpenEXR 3.5.5, Imath 3.2.3 — Contributors to the OpenEXR Project | BSD-3-Clause | Liés dans `img_pro.dll` |
| OpenJPH 0.32 — Aous Naman et al. | BSD-2-Clause | Dépendance d'OpenEXR, liée dans `img_pro.dll` |
| libdeflate 1.27 — Eric Biggers | MIT | Dépendance d'OpenEXR, liée dans `img_pro.dll` |
| zstd — Meta Platforms, Inc. | BSD-3-Clause (option GPL-2.0 non retenue) | Dépendance d'OpenEXR, liée dans `img_pro.dll` |
| OpenJPEG 2.5.4 — Université catholique de Louvain et contributeurs | BSD-2-Clause | Lié dans `img_pro.dll` |
| minizip-ng 4.1.0 — Nathan Moinvaziri | Zlib | Lié dans `img_layers.dll` |
| libspng 0.7.4 — Randy (randy408) | BSD-2-Clause, plus licence libpng-2.0 pour le code dérivé de libpng | Lié dans `img_layers.dll` |
| zlib — Jean-loup Gailly, Mark Adler | Zlib | Lié dans `img_layers.dll` et `img_vector.dll` |
| resvg / usvg / svgtypes 0.51.0 — the Resvg Authors | Apache-2.0 OR MIT (MIT retenu) | API C liée dans `img_vector.dll` ; port overlay modifié (`ports/resvg` : `<image>` ne lit aucun fichier) |
| Crates Rust de resvg (tiny-skia BSD-3-Clause, arrayref BSD-2-Clause, foldhash et slotmap Zlib, yoke et zerofrom Unicode-3.0, autres MIT et/ou Apache-2.0) | voir `share/resvg/crates.txt` du port | Liées dans `img_vector.dll` ; aucune licence copyleft |
| LibRaw 0.22.3 — LibRaw LLC (inclut du code de dcraw, DCB/FBDD BSD-3-Clause, extraits du SDK DNG d'Adobe MIT) | CDDL-1.0 (double licence LGPL-2.1/CDDL, CDDL retenue) | Lié statiquement dans `img_raw.dll` (avec le lecteur X3F de Roland Karlsson, licence BSD, `ENABLE_X3FTOOLS`) ; COPYRIGHT et LICENSE.CDDL à joindre |
| Little CMS (lcms2) — Marti Maria | MIT | Dépendance de LibRaw, liée dans `img_raw.dll` |
| KImageFormats — KDE | LGPL-2.0-or-later | Lu seulement pour des cas limites (PSD, HDR) ; aucun code repris |
| Logos des formats (`assets/icons/source`, `assets/icons/ico`, `ui/.../Assets/Logos`) | Fournis par l'utilisateur du projet pour OmniCodec ; licence de redistribution à confirmer par lui avant toute publication | Icônes des types de fichier et logos de la page Formats |
| libavif — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |
| libaom — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |

Les mentions des projets dont la logique est reprise (§16 de `CLAUDE.md`) seront
ajoutées ici au fur et à mesure.
