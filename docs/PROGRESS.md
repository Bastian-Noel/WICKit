# Avancement

Dernière mise à jour : 2026-12-12 (les tableaux des jalons ci-dessous datent des dates indiquées ; pour l'application, la CLI et
l'installateur, l'état à jour est dans `docs/INSTALLER.md` §10.5 ; pour les formats, dans `formats.toml` et les notes `docs/notes/`).

État vérifié : presets `dev` (Debug + ASan) et `minimal` (Release, /GL /LTCG /guard:cf) compilés sans avertissement à /W4, 3/3 tests verts (`core.unit` 77 vérifications, `formats.table`, `wickitprobe.e2e`).

## Jalon 0 — socle

| Élément | État | Tests | Remarques |
|---|---|---|---|
| Structure du dépôt, `.gitignore`, `CLAUDE.md` | ✅ fait | — | — |
| `formats.toml` (9 modules, 49 formats, 87 extensions) | ✅ fait | `formats.table` | Motifs relus avec `--dump` |
| `tools/check_formats.py` | ✅ fait | `formats.table` + test négatif (doublon) | — |
| CMake, options `WICKIT_*`, presets `dev`/`release`/`full`/`minimal` | ✅ fait | build `dev` | Voir DECISIONS (modules non écrits) |
| `vcpkg.json` / `vcpkg-configuration.json` | ✅ fait | build `dev` | Baseline `cdf9806d` |
| `core` : `ByteReader`, `StreamReader`, `ImageBuffer`, limites, texte | ✅ fait | `core.unit` | ASan dans le preset `dev` |
| `wickitprobe` (system, inproc, `--list-decoders`, sortie PNG) | ✅ fait | `wickitprobe.e2e` (pixels vérifiés) | — |
| `tools/build.ps1` | ✅ fait | builds `dev` et `minimal` | `-Arch arm64` et `-InstallMissing` non testés ; bundles : jalon 3 |
| `tools/fetch_references.ps1` | ✅ écrit | non exécuté | — |
| `tools/sandbox/new-sandbox.ps1` | ✅ écrit | non exécuté (aucun paquet à tester) | — |
| CI GitHub Actions (`.github/workflows/ci-native.yml`, `ci-app.yml`) | ⏳ en place | `formats.toml` et tests C# verts sur GitHub (2026-12-12) ; compilation Windows `dev` jamais allée au bout (annulée) | Dépôt SHA-256 : récupération du code en `git` simple (`actions/checkout` ne gère pas SHA-256) |
| Publication GitHub : licence GPL-3.0-or-later, README (EN/FR), `CONTRIBUTING`, `SECURITY`, `CHANGELOG`, modèles d'issues/PR, `release.yml`, `docs/LICENSING.md`, `docs/RELEASING.md` | ✅ publié (2026-12-12) | dépôt public Bastian-Noel/WICKit ; README court + wiki GitHub (18 pages) | `docs/LICENSING.md` §7 réglé (logos de l'auteur, exception GPL § 7) ; `release.yml` jamais exécuté (aucune version publiée) |

## Jalon 1 — en cours

État vérifié (2026-12-10) : preset `dev` (Debug + ASan + fuzzers) 16/16 tests verts ; preset `minimal` (Release, LTCG) 9/9 ;
**test réel dans le Bac à sable** (`tools/sandbox/test-registration.ps1`, legacy + web) : 129/129 vérifications.

| Élément | État | Tests | Remarques |
|---|---|---|---|
| CLSID + GUID de conteneur par format WIC dans `formats.toml` | ✅ fait | `formats.table` (unicité) | Générés une fois, ne jamais les changer |
| `tools/gen_formats_header.py` → `wickit/formats_generated.h` | ✅ fait | build | Régénéré quand `formats.toml` change |
| `core` : `com_module` (fabrique multi-CLSID, `DllCanUnloadNow`) | ✅ fait | via `legacy.pnm.e2e` | — |
| `core` : `BufferedReader`, `Backend`, `WicDecoder`/`WicFrame` génériques | ✅ fait | via `legacy.pnm.e2e` | Voir limites ci-dessous |
| `img_legacy.dll` : décodage + `DllRegisterServer`/`DllUnregisterServer` | ✅ fait | e2e, fuzz, Bac à sable (`regsvr32` aller-retour) | — |
| `core` : `registry` (racine redirigeable), `registration` (plan), `installer` (`install.json`, sauvegarde/restauration) | ✅ fait | `core.registration`, `legacy.registration.e2e` | Valeurs relevées dans `docs/WINDOWS_REFERENCE.md` |
| CLI `wickit` : `list`, `install` (`--modules`, `--ext ±`, `--dry-run`), `uninstall`, `doctor` | ✅ fait | `legacy.registration.e2e` (racine de test HKCU), Bac à sable (HKLM) | `clear-cache` : pas encore écrit |
| Test réel automatisé dans le Bac à sable (`wsb`) | ✅ fait | 61 vérifications : WIC choisit nos décodeurs (34 fichiers, pixels identiques), formats Windows intacts (12 fichiers), registre identique après désinstallation | — |
| Miniatures et volet de détails dans l'Explorateur | ⏳ test manuel à faire | `docs/MANUAL_TESTS.md` | `test-registration.ps1 -KeepInstalled` |
| `img_web.dll` : WebP (libwebp 1.6.0), JPEG XL (libjxl 0.13.0), FLIF (libflif 0.4) + `DllRegisterServer` | ✅ fait | `web.e2e`, fuzz, `web.registration.e2e`, Bac à sable (`regsvr32` aller-retour sur les deux DLL) | — |
| Sélection par défaut selon la machine (`core/wic_inventory`) | ✅ fait | `web.registration.e2e`, Bac à sable | Une extension déjà décodée par un décodeur **qui démarre** n'est pas cochée ; `--ext +.webp` force |
| Port overlay `ports/libflif` (v0.4, SHA-512 vérifié) | ✅ fait | builds `dev` et `minimal` | `flif_dec` (Apache-2.0) dans la DLL ; `flif` (LGPL, encodeur) seulement dans `make_web_samples` |
| Arbitrage WIC quand le décodeur WebP de Windows **fonctionne** et le nôtre est forcé | ❓ non vérifié | — | Impossible dans le Bac à sable (extension du Store absente, réseau coupé) ; jamais sur la machine réelle (règle 6) |

### Formats

| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| legacy | PBM (P1, P4) | ⏳ décodage + enregistrement OK | e2e pixels exacts, fuzz 20 s, Bac à sable | Manque : Explorateur (manuel), fuzz 1 h, corpus réel |
| legacy | PGM (P2, P5, 8/16 bits) | ⏳ décodage + enregistrement OK | idem | idem |
| legacy | PPM/PNM (P3, P6, 8/16 bits) | ⏳ décodage + enregistrement OK | idem | idem |
| legacy | PAM (P7, alpha, 8/16 bits) | ⏳ décodage + enregistrement OK | idem | idem |
| legacy | TGA | ⏳ décodage + enregistrement OK | e2e 13 fichiers pixels exacts + 10 corrompus, fuzz 20 s | Types 1/2/3/9/10/11, 15/16/24/32 bits, gris+alpha, 4 origines, extension TGA 2.0 (alpha « retain », prémultiplié) |
| legacy | PCX | ⏳ décodage + enregistrement OK | e2e 9 fichiers pixels exacts + 8 corrompus, fuzz 20 s | 1 bit (1/4 plans), 2/4/8 bits, 24/32 bits, RLE et brut, runs à cheval sur deux lignes, DPI |
| legacy | XPM | ⏳ décodage + enregistrement OK | e2e 2 fichiers pixels exacts + 9 corrompus, fuzz 20 s | XPM3, 1 à 8 car./pixel, clés c/g/g4/m/s, `#RGB`…`#RRRRGGGGBBBB`, `None`, `grayN` |
| web | WebP | ⏳ décodage + enregistrement OK | e2e 6 fichiers (sans perte exacts, avec perte comparés au décodeur WebP de Windows), 18 corrompus/tronqués, fuzz 20 s, Bac à sable | Avec/sans perte, alpha, animation (images composées sur le canevas), ICC. Manque : Explorateur, décodage réduit (§7.2), métadonnées EXIF/XMP, fuzz 1 h |
| web | JPEG XL | ⏳ décodage + enregistrement OK | e2e 8 fichiers (sans perte exacts, avec perte comparé à la source), 18 corrompus/tronqués, fuzz 20 s, Bac à sable | 8 bits → BGRA, 9–16 bits → RGBA16, flottant → RGBA float (scRGB), gris, alpha, orientation, animation, ICC (P3…). Lecture par morceaux. Manque : Explorateur, DC 1/8 (§7.2), métadonnées, budget mémoire libjxl, fuzz 1 h |
| web | FLIF | ⏳ décodage + enregistrement OK | e2e 6 fichiers (sans perte exacts, avec perte comparé à la source), 14 corrompus/tronqués, 20 fichiers de régression, fuzz 20 s + 600 s sans plantage, Bac à sable | **Décoché par défaut** (non recommandé) ; 2 défauts libflif corrigés par patch (`docs/notes/web.md`). 8 bits → BGRA, 16 bits → RGBA16, gris, palette, alpha, entrelacé ou non, animation. Fichier tronqué refusé (libflif l'interpolerait). Manque : Explorateur, ICC/EXIF/XMP (lus seulement après décodage complet), décodage réduit, fuzz 1 h |

### Métadonnées, réduction rapide et miniatures intégrées (branche `feat/hdr`)

Mise à jour 2026-12-11. Tests : `core.wic`, `pro.backends`, `layers.e2e` ; fuzz 20 s (`metadata()` et `embeddedImage()` sont appelés par `fuzz_backend`).
Dimensions et profondeur viennent du cadre WIC (affichées par le gestionnaire de propriétés photo) : **à confirmer dans l'Explorateur** (`docs/MANUAL_TESTS.md`).

| Format | Méta (EXIF/XMP/IPTC) | Réduc. (`IWICBitmapSourceTransform`) | Miniature intégrée |
|---|---|---|---|
| WebP | ✅ EXIF/XMP | ✅ décodeur natif à l'échelle | ➖ aucune dans le format |
| JPEG XL | ✅ boîtes Exif/xml | ✅ image DC seule (≥ 8× plus petit) | ➖ aucune |
| HEIF/AVIF | ✅ EXIF/XMP | ✅ images en tuiles/grilles : décodage tuile par tuile moyenné dans la petite image (mémoire bornée, **pas plus rapide** : AV1/HEVC n'ont pas de décodage partiel) ; image d'un seul tenant : la miniature `thmb` sert si elle est assez grande, sinon décodage intégral | ✅ élément `thmb` |
| BPG | ✅ extensions EXIF/XMP | ➖ pas de décodage partiel dans libbpg | ✅ extension 4 |
| FLIF | ➖ les métadonnées ne sont lisibles qu'après le décodage complet | ❌ non fait (`flif_decoder_set_scale` : entrelacé seulement, à expérimenter) | ➖ aucune |
| RAW | ✅ (RAW basés TIFF ; CR3 : boîtes CMT1/2/4 + XMP ; RAF : JPEG intégré ; CRW, MRW, X3F : non lus) | ✅ demi-taille LibRaw | ✅ aperçu JPEG, repli sur l'IFD1 EXIF |
| PSD | ✅ ressources 1058/1060/1028 | ➖ le coût est la lecture des calques/plans | ✅ ressource 1036 |
| XCF | ✅ parasites exif/xmp/commentaire | ➖ idem | ➖ aucune |
| KRA / ORA | ➖ `maindoc.xml`/`stack.xml` : pas de champs standard | ➖ | ✅ `preview.png` / `Thumbnails/thumbnail.png` |
| EXR | ✅ attributs standard → EXIF | ➖ décodage intégral (zip par blocs) | ✅ attribut `preview` |
| JPEG 2000 | ✅ boîtes uuid EXIF/XMP, `xml ` | ✅ niveaux de résolution | ➖ aucune |
| DPX | ✅ chaînes de l'en-tête | ➖ I/O dominante | ➖ aucune |
| TGA | ✅ zone d'extension 2.0 | ➖ | ➖ aucune |
| HDR (Radiance), PCX, PNM, XPM | ➖ pas de métadonnées standard | ➖ | ➖ aucune |
| SVG | ➖ | ✅ rendu à la taille demandée | ➖ |

Repli commun (cœur) : vignette JPEG de l'IFD1 EXIF, pivotée comme l'image principale. Toute image intégrée est validée sur les pixels décodés : même rapport largeur/hauteur (à 1 px près), jamais plus grande que l'image principale, assez grande pour la taille demandée, sinon décodage complet.

### Fonctions renvoyant `E_NOTIMPL` ou non prises en charge

- `wickit clear-cache` : non écrit (vidage du cache des miniatures, jalon 3 avec l'installeur).
- `WicDecoder` : métadonnées (`WINCODEC_ERR_UNSUPPORTEDOPERATION`), miniature embarquée (`WINCODEC_ERR_CODECNOTHUMBNAIL`),
  `IWICBitmapSourceTransform` absent (inutile pour les formats legacy, prioritaire pour web/heif).
- FLIF : tout le fichier est lu et décodé (toutes les images d'une animation) au premier `CopyPixels` ;
  limite : 100 Mpx au total sur l'ensemble des images. Profil ICC et métadonnées non exposés.
- Animation WebP/JXL/FLIF : les images sont exposées comme frames composées, sans délais ni boucle
  (pas de lecteur de métadonnées : `/grctlext` etc. non fournis).
- `GetDecoderInfo` ne fonctionne qu'une fois le décodeur enregistré (WIC lit le registre) : vérifié dans le Bac à sable.
- Non écrits à l'enregistrement : `ArbitrationPriority`, `PhotoPropertyHandler`, listes `SystemFileAssociations`
  (colonnes du volet de détails) : à décider après le test manuel de l'Explorateur.

### Limites connues (legacy)

- **Profondeur de couleur affichée** : les décodeurs legacy rendent du 32bppBGRA ; la colonne « Profondeur de couleur » de l'Explorateur indique donc 32 pour un TGA 24 bits (contrôle du Bac à sable aligné, 2026-12-12).
- **XPM** : seuls 14 noms de couleurs X11 de base sont reconnus (`black`, `white`, `red`, `gray`…) ; un autre nom
  (`light goldenrod`…) fait échouer le décodage plutôt qu'afficher une mauvaise couleur. `grayN` est arrondi
  au plus proche : peut différer d'une unité de `rgb.txt` pour quelques N. Table X11 complète à ajouter.
- **TGA** : l'index de palette est interprété relativement à « Color Map Origin » (index − origine). Les fichiers
  à origine non nulle sont rares ; à confirmer sur un corpus réel.
- **TGA** : pas de signature ; 14 motifs masqués (type d'image + profondeur) couvrent les combinaisons
  courantes. Un TGA à combinaison rare (ex. palette + type 2) ne sera pas proposé à notre décodeur par WIC
  (il reste lisible par `wickitprobe --dll`). Les curseurs Windows (`00 00 02 00`) sont refusés par `QueryCapability`.
- Aucun format legacy n'a encore été testé sur des fichiers réels (corpus à constituer, `tests/corpus/`).

### Limites connues (web)

- **WebP** : le fichier entier est lu en mémoire au décodage (libwebp l'exige), 512 Mo maximum ; `Initialize`
  ne lit que l'en-tête (et le chunk ICCP s'il suit VP8X, comme le veut la spécification).
- **JPEG XL** : un fichier animé est parcouru en entier à l'ouverture pour compter les images (sans décoder
  de pixels). Deux threads de décodage. Pas d'allocateur à budget branché sur libjxl (§7.1) : seule la
  limite de 100 Mpx est appliquée.
- **JPEG XL avec perte** : le décodeur JPEG XL de Windows ne démarre pas sur cette machine (extension du
  Store absente) : seule la comparaison à la source est faite (écart max 24 sur un dégradé 32×24).

## Jalon 2 — en cours

Développement en parallèle (branches `module/*`, voir `docs/DECISIONS.md` 2026-12-10) : `heif` ici,
`raw`, `pro`, `layers`, `vector` dans des copies de travail séparées, fusionnées après relecture
(`layers`, `pro`, `vector`, `raw` fusionnées le 2026-12-10 ; notes détaillées dans `docs/notes/`).

État vérifié (2026-12-10) : preset `dev` 39/39 (legacy, web, heif + HEVC, raw, pro, layers, vector) ; preset `release`
(legacy, web, heif, pro, layers, vector) 18/18 ; **Bac à sable** : 244/244 vérifications (enregistrement réel, WIC
choisit nos décodeurs, formats de Windows intacts, registre identique après désinstallation). `raw` et HEIC (plugin
HEVC) : Bac à sable **299/299** avec les sept modules et `heif-ffmpegdec.dll` (preset `release -WithHevc`) :
RAW réels (CR2, CR3, NEF, ARW, ORF, RAF, RW2, PEF, SRW) décodés par nos décodeurs, DNG laissé au « DNG Decoder »
de Windows (sélection par défaut), HEIC décodé par le nôtre, TIFF ordinaires toujours à Windows.

| Élément | État | Tests | Remarques |
|---|---|---|---|
| `core/side_by_side` : chargement par chemin complet à côté du module + hook `/DELAYLOAD` | ✅ fait | via `heif.e2e`, `heif.avif.fuzz` | `LoadLibraryExW(LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | SYSTEM32)`, jamais de recherche |
| Port overlay `ports/libheif` (1.23.7, `heif.dll` LGPL, plugin `heif-dav1d.dll`) | ✅ fait | build `dev` | Correctif : `LIBHEIF_PLUGIN_PATH` ignoré ; plugins chargés par chemin complet |
| `img_heif.dll` : AVIF | ⏳ décodage + enregistrement OK | `heif.e2e` 9 fichiers + 2 corrompus, `heif.avif.fuzz` 20 s, Bac à sable 159/159 | Voir format ci-dessous |
| `img_heif.dll` : HEIC / HEIF | ⏳ décodage OK | `heif.e2e` 3 fichiers + troncatures, `heif.heic.fuzz` 20 s, `core.unit` (plugin absent → non enregistré) | Plugin HEVC `heif-ffmpegdec.dll` (libavcodec seul) du preset `full`/`dev` ; sans lui `.heic`/`.heif` ne sont ni cochés ni enregistrés (`requires_any`). Bac à sable : à faire avec un paquet qui contient le plugin |
| `formats.toml` : champ `requires_any` (plugins requis à côté de la DLL) | ✅ fait | `core.unit`, `formats.table` | `wickit install --ext +.heic` sans plugin : erreur explicite |
| `img_heif.dll` : BPG | ❌ pas commencé | — | `implemented = false` : port overlay libbpg à écrire |

| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| heif | AVIF | ⏳ décodage OK | e2e 9 fichiers (sans perte exacts : alpha, opaque, ICC, rotation irot, 10 et 12 bits, gris 4:0:0, alpha prémultiplié ; avec perte 4:2:0 comparé à la source et au décodeur AV1 de Windows), 2 corrompus, fuzz 20 s | Image principale seulement ; 8 bits → BGRA, 9–16 bits → RGBA16 ; alpha prémultiplié converti ; limites de sécurité libheif imposées par contexte (l'environnement `LIBHEIF_SECURITY_LIMITS` ne les relâche pas), 100 Mpx. Réduction rapide : grilles décodées tuile par tuile, sans gain de temps (`docs/notes/heif.md`). Manque : séquences (avis), nclx → ICC, Bac à sable, Explorateur, fuzz 1 h |

| heif | HEIC | ⏳ décodage OK | e2e : sans perte 8 bits exacts (alpha, opaque), avec perte 4:2:0 comparé à la source et au décodeur HEIF de Windows | Image principale, grilles de tuiles (libheif). Pas d'échantillon 10 bits (x265 de vcpkg en 8 bits seulement). Réduction rapide par tuiles (`docs/notes/heif.md`). Manque : nclx → ICC, Bac à sable, Explorateur, fuzz 1 h |

| layers | PSD / PSB | ⏳ décodage OK (branche fusionnée) | e2e (générés d'après la spécification, pixels exacts), corrompus et bombes, fuzz 20 s + 10 min | Composite 8/16/32 bits, bitmap/gris/indexé/RVB, ICC, miniatures 1036/1033. `E_NOTIMPL` : CMYK, Lab, multicanal, bichromie, données ZIP, fichiers sans « Maximiser la compatibilité ». Détails : `docs/notes/layers.md` |
| layers | ORA / KRA | ⏳ décodage OK | idem | `mergedimage.png` lu en flux, 16 bits, iCCP, pHYs, miniature ; bornes anti-bombe zip |
| layers | XCF | ⏳ décodage OK | e2e, fuzz 20 s | Parseur porté de KImageFormats (LGPL-2.1+, voir `docs/LICENSING.md` §4) ; une partie des modes de fusion des calques seulement (`docs/ROADMAP.md`) |
| pro | HDR (Radiance) | ⏳ décodage OK | `pro.e2e` 13 fichiers + corrompus, fuzz 20 s | Flottant, RLE ancien/nouveau, XYZE, 8 orientations. Détails : `docs/notes/pro.md` |
| pro | OpenEXR | ⏳ décodage OK | 9 fichiers | Half/float, RGB/Y/YC, display window. `E_NOTIMPL` : deep, multi-parties, multi-vues, canaux nommés seuls |
| pro | JPEG 2000 (JP2/J2K/JPF) | ⏳ décodage OK | 9 fichiers | OpenJPEG strict, 8/16 bits, sYCC, réduction dans le backend (inaccessible sans `IWICBitmapSourceTransform`) |
| pro | DPX | ⏳ décodage OK | 12 fichiers | RGB/RGBA/ABGR/luma 8–16 bits, valeurs de code (log → linéaire à faire, écart §18) |
| vector | SVG / SVGZ | ⏳ décodage OK | `vector.e2e` 14 fichiers + 14 piégés, aucune ressource externe lue, fuzz 20 s + 3 min | resvg 0.51 (port overlay, correctif `<image>`), grand côté ≤ 4096, polices système. Miniatures floues sans `IWICBitmapSourceTransform`. Une panique Rust arrêterait l'hôte. Détails : `docs/notes/vector.md` |
| vector | EPS | ⏳ décodage OK (`feat/vector2`) | `vector.ps.unit`, `vector.ps.e2e` (Ghostscript 10.07 réel : rendu, erreurs PS, `-dSAFER`, boucle infinie tuée à 10 s, boîte géante), fuzz 20 s | Ghostscript hors processus (`vector_worker.exe`, job, 10 s, mémoire 1 Gio, aucun fichier temporaire), jamais fourni (AGPL) : non enregistré sans lui. Sans Ghostscript : aperçu embarqué. Pas d'aperçu WMF. Détails : `docs/notes/vector.md` |
| vector | AI | ⏳ décodage OK (`feat/vector2`) | idem, PDF Illustrator + AI PostScript | PDFium (port `pdfium-binaries`, en différé, sans V8) pour l'AI compatible PDF, page 1 ; AI PostScript par Ghostscript. Pas de délai pour PDFium (dans l'hôte). Manque : Bac à sable, Explorateur, fuzz 1 h |
| raw | CR2/CR3/CRW, NEF/NRW, ARW/SRF/SR2, ORF, RAF, DNG, RW2/RWL, PEF, SRW/3FR/MEF/MOS/ERF/KDC/DCR/IIQ | ⏳ décodage OK | `raw.e2e` 10 fichiers réels (raw.pixls.us, CC0, `tests/corpus/fetch_raw.ps1`) identiques à LibRaw direct, orientations 6/8, 26 corrompus/tronqués, fuzz 20 s + 600 s | LibRaw 0.22.3 (CDDL), développement complet 8 bits sRGB, miniature/aperçu embarqués (JPEG via WIC). X3F (`.x3f`, Sigma/Foveon) activé, décoché par défaut (`raw_sigma`, LibRaw avec `ENABLE_X3FTOOLS`, échantillon CC0 `sigma_dp1.x3f`). Motifs TIFF ajoutés (Bac à sable OK). EXIF/XMP et demi-taille faits (CR3/RAF : `container_meta.cpp`, 2026-12-12). Manque : DNG avec perte/JXL, Bac à sable, Explorateur. Sur cette machine le décodeur Raw de Microsoft et le « DNG Decoder » intégré prennent déjà toutes les extensions : rien n'est coché par défaut. Détails : `docs/notes/raw.md` |

### Limites connues (heif)

- Échantillons AVIF produits par libavif + aom (`make_heif_samples`, outil de test, jamais distribué).
- Avec perte en 4:2:0, libheif et l'extension AV1 de Windows sur-échantillonnent la chrominance différemment :
  écart max 13 entre eux, chacun à ~3,5 en moyenne de la source.
- HEIC avec perte : le décodeur HEIF de Windows est plus loin de la source (moyenne 5,8, max 20) que libheif + FFmpeg
  (moyenne 2,7, max 12) ; écart toléré entre eux : 24.
- FFmpeg du port vcpkg : `avcodec` seul, mais tous ses décodeurs (taille de `heif-ffmpegdec.dll`) ; un FFmpeg
  minimal (décodeur hevc seul, §11.2) reste à faire avec le port overlay du module vidéo.
- `heif_load_plugin` passe par `LoadLibraryA` : un dossier d'installation non représentable dans la page de
  code ANSI désactive le plugin (AVIF refusé proprement au décodage).

## Reste de `core`

- `Registry`, `Log`, `Resize`, `Color` (lcms2), `Exif`.

## Jalons suivants

Jalon 2 et au-delà : voir `CLAUDE.md` §15.
