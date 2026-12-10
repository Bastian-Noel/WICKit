# Avancement

Dernière mise à jour : 2026-12-10.

État vérifié : presets `dev` (Debug + ASan) et `minimal` (Release, /GL /LTCG /guard:cf) compilés sans avertissement à /W4, 3/3 tests verts (`core.unit` 77 vérifications, `formats.table`, `omniprobe.e2e`).

## Jalon 0 — socle

| Élément | État | Tests | Remarques |
|---|---|---|---|
| Structure du dépôt, `.gitignore`, `CLAUDE.md` | ✅ fait | — | — |
| `formats.toml` (9 modules, 48 formats, 87 extensions) | ✅ fait | `formats.table` | Motifs relus avec `--dump` |
| `tools/check_formats.py` | ✅ fait | `formats.table` + test négatif (doublon) | — |
| CMake, options `OMNI_*`, presets `dev`/`release`/`full`/`minimal` | ✅ fait | build `dev` | Voir DECISIONS (modules non écrits) |
| `vcpkg.json` / `vcpkg-configuration.json` | ✅ fait | build `dev` | Baseline `cdf9806d` |
| `core` : `ByteReader`, `StreamReader`, `ImageBuffer`, limites, texte | ✅ fait | `core.unit` | ASan dans le preset `dev` |
| `omniprobe` (system, inproc, `--list-decoders`, sortie PNG) | ✅ fait | `omniprobe.e2e` (pixels vérifiés) | — |
| `tools/build.ps1` | ✅ fait | builds `dev` et `minimal` | `-Arch arm64` et `-InstallMissing` non testés ; bundles : jalon 3 |
| `tools/fetch_references.ps1` | ✅ écrit | non exécuté | — |
| `tools/sandbox/new-sandbox.ps1` | ✅ écrit | non exécuté (aucun paquet à tester) | — |
| CI GitHub Actions (`.github/workflows/ci.yml`) | ⏳ écrit | jamais exécuté | Pas encore de dépôt GitHub |

## Jalon 1 — en cours

État vérifié (2026-12-10) : preset `dev` (Debug + ASan + fuzzers) 16/16 tests verts ; preset `minimal` (Release, LTCG) 9/9 ;
**test réel dans le Bac à sable** (`tools/sandbox/test-registration.ps1`, legacy + web) : 129/129 vérifications.

| Élément | État | Tests | Remarques |
|---|---|---|---|
| CLSID + GUID de conteneur par format WIC dans `formats.toml` | ✅ fait | `formats.table` (unicité) | Générés une fois, ne jamais les changer |
| `tools/gen_formats_header.py` → `omni/formats_generated.h` | ✅ fait | build | Régénéré quand `formats.toml` change |
| `core` : `com_module` (fabrique multi-CLSID, `DllCanUnloadNow`) | ✅ fait | via `legacy.pnm.e2e` | — |
| `core` : `BufferedReader`, `Backend`, `WicDecoder`/`WicFrame` génériques | ✅ fait | via `legacy.pnm.e2e` | Voir limites ci-dessous |
| `img_legacy.dll` : décodage + `DllRegisterServer`/`DllUnregisterServer` | ✅ fait | e2e, fuzz, Bac à sable (`regsvr32` aller-retour) | — |
| `core` : `registry` (racine redirigeable), `registration` (plan), `installer` (`install.json`, sauvegarde/restauration) | ✅ fait | `core.registration`, `legacy.registration.e2e` | Valeurs relevées dans `docs/WINDOWS_REFERENCE.md` |
| CLI `omnicodec` : `list`, `install` (`--modules`, `--ext ±`, `--dry-run`), `uninstall`, `doctor` | ✅ fait | `legacy.registration.e2e` (racine de test HKCU), Bac à sable (HKLM) | `clear-cache` : pas encore écrit |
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
| web | FLIF | ⏳ décodage + enregistrement OK | e2e 6 fichiers (sans perte exacts, avec perte comparé à la source), 14 corrompus/tronqués, fuzz 20 s, Bac à sable | 8 bits → BGRA, 16 bits → RGBA16, gris, palette, alpha, entrelacé ou non, animation. Fichier tronqué refusé (libflif l'interpolerait). Manque : Explorateur, ICC/EXIF/XMP (lus seulement après décodage complet), décodage réduit, fuzz 1 h |

### Fonctions renvoyant `E_NOTIMPL` ou non prises en charge

- `omnicodec clear-cache` : non écrit (vidage du cache des miniatures, jalon 3 avec l'installeur).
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

- **XPM** : seuls 14 noms de couleurs X11 de base sont reconnus (`black`, `white`, `red`, `gray`…) ; un autre nom
  (`light goldenrod`…) fait échouer le décodage plutôt qu'afficher une mauvaise couleur. `grayN` est arrondi
  au plus proche : peut différer d'une unité de `rgb.txt` pour quelques N. Table X11 complète à ajouter.
- **TGA** : l'index de palette est interprété relativement à « Color Map Origin » (index − origine). Les fichiers
  à origine non nulle sont rares ; à confirmer sur un corpus réel.
- **TGA** : pas de signature ; 14 motifs masqués (type d'image + profondeur) couvrent les combinaisons
  courantes. Un TGA à combinaison rare (ex. palette + type 2) ne sera pas proposé à notre décodeur par WIC
  (il reste lisible par `omniprobe --dll`). Les curseurs Windows (`00 00 02 00`) sont refusés par `QueryCapability`.
- Aucun format legacy n'a encore été testé sur des fichiers réels (corpus à constituer, `tests/corpus/`).

### Limites connues (web)

- **WebP** : le fichier entier est lu en mémoire au décodage (libwebp l'exige), 512 Mo maximum ; `Initialize`
  ne lit que l'en-tête (et le chunk ICCP s'il suit VP8X, comme le veut la spécification).
- **JPEG XL** : un fichier animé est parcouru en entier à l'ouverture pour compter les images (sans décoder
  de pixels). Deux threads de décodage. Pas d'allocateur à budget branché sur libjxl (§7.1) : seule la
  limite de 100 Mpx est appliquée.
- **JPEG XL avec perte** : le décodeur JPEG XL de Windows ne démarre pas sur cette machine (extension du
  Store absente) : seule la comparaison à la source est faite (écart max 24 sur un dégradé 32×24).

## Reste de `core`

- `Registry`, `Log`, `Resize`, `Color` (lcms2), `Exif`.

## Jalons suivants

Jalon 2 et au-delà : voir `CLAUDE.md` §15.
