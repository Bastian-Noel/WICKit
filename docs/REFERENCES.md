# Références GitHub

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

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
