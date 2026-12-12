# Mentions des tiers

WICKit est publié sous **GPL-3.0-or-later** (voir `LICENSE`). Les composants ci-dessous gardent leur propre licence ;
toutes sont compatibles avec la GPL-3.0-or-later (analyse et obligations : `docs/LICENSING.md`). Les textes complets
des licences des composants livrés sont dans le dossier `licenses\` des paquets (`tools/collect-licenses.ps1`).

| Composant | Licence | Utilisation |
|---|---|---|
| WIL (Windows Implementation Libraries) — Microsoft | MIT | En-têtes liés dans `core` |
| libwebp — Google | BSD-3-Clause | Lié dans `img_web.dll` |
| libjxl — JPEG XL authors | BSD-3-Clause | Lié dans `img_web.dll` |
| libflif_dec (FLIF 0.4) — Jon Sneyers, Pieter Wuille | Apache-2.0 | Décodeur seul, lié dans `img_web.dll` |
| libflif (FLIF 0.4, encodeur) — Jon Sneyers, Pieter Wuille | LGPL-3.0-or-later | Seulement dans l'outil de test `make_web_samples`, jamais distribué |
| libheif 1.23.7 — struktur AG | LGPL-3.0-or-later | `heif.dll`, DLL séparée chargée par `img_heif.dll` (remplaçable par l'utilisateur) ; port overlay modifié (`ports/libheif`) |
| dav1d — VideoLAN | BSD-2-Clause | Dans le plugin `heif-dav1d.dll` |
| FFmpeg (libavcodec, libavutil) 9.1 — FFmpeg developers | LGPL-2.1-or-later | Dans le plugin `heif-ffmpegdec.dll` (preset `full`, option `WICKIT_HEVC_SOFTWARE`), DLL séparée remplaçable |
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
| LibRaw 0.22.3 — LibRaw LLC (inclut du code de dcraw, DCB/FBDD BSD-3-Clause, extraits du SDK DNG d'Adobe MIT) | Double licence LGPL-2.1 / CDDL-1.0 : **LGPL-2.1 retenue** (la CDDL est incompatible avec la GPL pour une œuvre combinée ; la LGPL-2.1 permet le passage à la GPL) | Lié statiquement dans `img_raw.dll` (avec le lecteur X3F de Roland Karlsson, licence BSD, `ENABLE_X3FTOOLS`) ; COPYRIGHT, LICENSE.LGPL et LICENSE.CDDL à joindre ; code source : ce dépôt et `ports/libraw` |
| Little CMS (lcms2) — Marti Maria | MIT | Dépendance de LibRaw, liée dans `img_raw.dll` |
| KImageFormats — KDE (xcf.cpp : © 2001 lignum Computing Inc., © 2004 Melchior Franz) | LGPL-2.1-or-later | Le parseur XCF de `modules/layers/src/xcf.cpp` en est **porté** (hors Qt), en-tête SPDX d'origine conservé ; pour PSD, TGA, PCX, HDR, ORA/KRA : lu seulement pour des cas limites, aucun code repris |
| Logos des formats (`assets/icons/source`, `assets/icons/ico`, `ui/.../Assets/Logos`) | Créés par l'auteur de WICKit, sous la licence du projet (GPL-3.0-or-later) ; les noms de formats et les marques qu'ils évoquent appartiennent à leurs détenteurs | Icônes des types de fichier et logos de la page Formats |
| nlohmann/json — Niels Lohmann | MIT | En-têtes, outils |
| Highway (Google), Brotli (les auteurs de Brotli) | Apache-2.0 ou BSD-3-Clause ; MIT | Dépendances de libjxl, liées dans `img_web.dll` |
| JasPer 4.x — Michael D. Adams et al. | JasPer License 2.0 (MIT-like) | Dépendance de LibRaw (lecture R3D), liée dans `img_raw.dll` |
| PDFium — The PDFium Authors, binaires de bblanchon/pdfium-binaries (sans V8) | BSD-3-Clause, Apache-2.0, MIT et licences des composants intégrés (FreeType sous FTL, ICU, lcms, OpenJPEG, libjpeg-turbo, zlib, abseil…) ; textes dans `licenses/` du port | `pdfium.dll`, DLL séparée chargée par `img_vector.dll` (AI compatible PDF) |
| Microsoft Windows App SDK / WinUI 3 2.7.2 | Termes de licence Microsoft (propriétaire, redistribuable avec l'application) ; `license.txt` et `NOTICE.txt` du paquet à joindre | Interface de `WICKit.exe` (autonome, embarqué dans l'exe unique) ; voir `docs/LICENSING.md` § 7 |
| .NET runtime 10 — .NET Foundation et contributeurs | MIT | Embarqué dans `WICKit.exe` |
| Ghostscript — Artifex Software | AGPL-3.0 (ou licence commerciale) | **Non livré** : installé par l'utilisateur, lancé comme programme séparé par `vector_worker.exe` pour EPS |
| Blackmagic RAW SDK, RED SDK | Propriétaires | **Non livrés** : téléchargés par l'utilisateur chez l'éditeur |
| libavif — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |
| libaom — AOMedia | BSD-2-Clause | Seulement dans l'outil de test `make_heif_samples`, jamais distribué |

Les projets de `docs/REFERENCES.md` dont seule la logique a été lue (OpenHEIC, jxl-winthumb, Icaros, etc.) ne sont pas
repris ; un fichier qui en serait porté doit être ajouté ici avec sa licence d'origine.
