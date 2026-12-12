# Notes du module `img_raw` (branche `module/raw`)

Rédigé par l'agent du module RAW, à fusionner par le coordinateur (`PROGRESS.md`, `DECISIONS.md`,
`THIRD_PARTY_NOTICES.md`). Langue : français ; code et identifiants en anglais.

## 1. État

| Élément | État | Tests | Remarques |
|---|---|---|---|
| `img_raw.dll` : 10 décodeurs WIC (CLSID de `formats.toml` : `raw_canon`, `raw_nikon`, `raw_sony`, `raw_olympus`, `raw_fuji`, `raw_dng`, `raw_panasonic`, `raw_pentax`, `raw_sigma`, `raw_other`) | ✅ | `raw.e2e` | Un seul backend LibRaw, paramétré par famille de marque |
| Lecture par `LibRaw_abstract_datastream` sur `wickit::StreamReader` (sans copie du fichier) | ✅ | `raw.e2e`, `raw.fuzz` | Fenêtre de 64 Ko, lectures > 64 Ko directes |
| Développement complet (`dcraw_process`), orientation appliquée, BGRA 8 bits | ✅ | pixels identiques à LibRaw seul | Voir §3 |
| Miniature / aperçu embarqués (JPEG décodé par le décodeur JPEG de Windows, ou bitmap 8 bits) | ✅ | `raw.e2e` | Nécessite le changement de `core` du §5 |
| `DllRegisterServer` / `DllUnregisterServer` | ✅ | `raw.registration.e2e` (racine HKCU de test) | Jamais exécuté sur HKLM (règle 6) |
| Fuzzing libFuzzer `fuzz_raw` | ✅ 20 s par `ctest` | `raw.fuzz` | Critère « 1 h » de §14.4 non fait |
| Corpus : `tests/corpus/fetch_raw.ps1` (raw.pixls.us, CC0, SHA-256 vérifiés) | ✅ | — | 11 fichiers, 87,6 Mo, dans `<dossier de travail>\donnees\corpus\raw` (non versionné) |
| Motifs WIC des RAW basés sur TIFF (NEF, ARW, DNG, PEF…) | ❓ proposition §6 | — | Non modifié : non vérifiable sans le Bac à sable |
| Explorateur (miniatures, volet de détails) | ⏳ test manuel | — | Après la fusion, `docs/MANUAL_TESTS.md` |

### Résultats des tests (2026-12-10)

- Preset `dev` (Debug + ASan + fuzzers), `-Modules raw` : **7/7** (`raw.e2e` 243 s, `raw.registration.e2e`,
  `raw.fuzz` 20 s ≈ 3 750 exécutions, `core.unit`, `core.registration`, `formats.table`, `wickitprobe.e2e`),
  aucun avertissement à /W4.
- Preset `release` (`/GL /LTCG /guard:cf`), `-Modules raw` : **6/6** (`raw.e2e` 77 s).
- `raw.e2e` : 11 fichiers du corpus (CR2, CR3, NEF, ARW, DNG, ORF, RAF SuperCCD, RW2, PEF, SRW, plus un JPEG
  nommé `.dng`) ; 10 décodés, **pixels identiques** à LibRaw utilisé directement (écart max 0 sur toute
  l'image) ; **16 variantes tournées** (Orientation 6 et 8 écrite dans l'IFD0 : taille inversée, pixels
  identiques, miniature tournée) ; miniature embarquée vérifiée (sens et proportions) ; refus par le décodeur
  d'une autre famille ; 20 copies tronquées (moitié, 4 Ko) et 6 fichiers synthétiques (TIFF RGB ordinaire,
  faux NEF/DNG, vide, en-têtes RAF/CR3 seuls) refusés proprement (exit 2).
- Sans corpus : `raw.e2e` exécute les cas synthétiques puis sort en 77 (« SKIP », affiché comme ignoré par
  `ctest`) ; `raw.registration.e2e` fait les étapes 1, 3, 4 et sort en 77 (étape 2 ignorée, dit pourquoi).
- Fuzzing prolongé : `fuzz_raw` (Debug + ASan) 600 s, 50 241 exécutions, aucun plantage ni erreur ASan (corpus amorcé par `raw.e2e`, `-max_len=65536`). Le critère « 1 h » de §14.4 reste à faire.
- Temps (Release, `wickitprobe` inproc) : `Initialize` 2 à 5 ms ; développement complet 0,8 s (CR2 8 Mpx),
  1,0 s (NEF 12 Mpx), 1,2 s (DNG iPhone 12 Mpx), 2,4 s (SRW 28 Mpx). Debug + ASan : ×3 à ×4.

## 2. Fichiers ajoutés ou modifiés

- `modules/raw/` : `CMakeLists.txt`, `img_raw.def`, `include/raw/backends.h`, `src/dllmain.cpp`,
  `src/raw_backend.cpp`, `src/libraw_stream.{h,cpp}`, `src/develop_params.h`,
  `tests/raw_reference.cpp` (outil de test), `tests/fuzz_raw.cpp` (tous deux dans `modules/raw/`) (harnais libFuzzer).
- `tests/e2e/test_raw.py`, `tests/e2e/test_raw_registration.py`, `tests/corpus/fetch_raw.ps1`.
- `.gitignore` : exception `!/tests/corpus/fetch_raw.ps1` (le dossier `tests/corpus/*` est ignoré).
- `formats.toml` (entrées `module = "raw"` seulement) : `.x3f` et son motif `FOVb` retirés de `raw_other` (puis ajoutés à `raw_sigma` le 2026-12-12, voir §4). Aucun CLSID ni GUID de conteneur changé.
- `vcpkg.json` : inchangé (la feature `raw` déclarait déjà `libraw`, sans fonctions par défaut : ni OpenMP
  ni `dng-lossy`).
- `core/` et `app/wickitprobe/` : voir §5.

## 3. Choix de développement (pixels)

Paramètres communs au backend et à l'outil de référence : `modules/raw/src/develop_params.h`.

- **Balance des blancs de l'appareil** (`use_camera_wb = 1`), matrice de l'appareil, primaires sRGB.
- **Courbe sRGB** (`gamm = 1/2.4, 12.92`) au lieu de la courbe BT.709 par défaut de LibRaw (2,222 ; 4,5) :
  les clients WIC interprètent `32bppBGRA` comme du sRGB. Pas de profil ICC exposé (l'image est en sRGB).
- **Luminosité automatique** de LibRaw (par défaut : 1 % des pixels peuvent saturer), comme un visualiseur.
- Dématriçage **AHD** (qualité par défaut de LibRaw, fixée explicitement) ; X-Trans : méthode X-Trans de LibRaw.
- Rotation des capteurs Fuji SuperCCD et étirement des pixels non carrés appliqués ; **orientation appliquée**
  (`flip` de LibRaw) : la frame est déjà tournée. Il n'y a pas encore de lecteur de métadonnées : aucune
  orientation EXIF n'est exposée, donc pas de risque de double rotation. Quand les métadonnées seront exposées
  (`IWICMetadataBlockReader`), il faudra annoncer l'orientation 1 (`CLAUDE.md` §8).
- **8 bits seulement** (`bgra8`). Le 16 bits (`64bppRGBA`) n'est pas proposé : WIC ne choisit pas le format de
  sortie d'un décodeur (il en annonce un seul par frame), et l'Explorateur, Photos et Paint convertissent
  en 8 bits ; une sortie 16 bits doublerait la mémoire (8 octets/pixel, 190 Mo pour 24 Mpx) pour un gain
  invisible à l'affichage. À reconsidérer avec un réglage utilisateur ou `IWICBitmapSourceTransform`
  (choix du format par le client). Remarque : le 16 bits de LibRaw avec la courbe sRGB serait de toute façon
  une image déjà « développée », pas des données linéaires.
- Mémoire : `max_raw_memory_mb = 1024` (défaut LibRaw : 2048), image développée limitée à 100 Mpx
  (`kDefaultMaxPixels`, refus dès `Initialize`). Pic mémoire ≈ données brutes + 8 octets/pixel (tampon de
  LibRaw) + 3 + 4 octets/pixel ; l'instance LibRaw est libérée avant l'allocation de la sortie.
- Threads : LibRaw compilé sans OpenMP : décodage sur le thread appelant (contexte Explorateur : 1 thread).
- Données capteur tronquées ou corrompues : **échec** du décodage (`WINCODEC_ERR_BADIMAGE`), jamais une
  image partielle. LibRaw ne signale pas toutes les troncatures (le décodeur DNG saute les tuiles absentes,
  d'autres laissent des zéros) : trois contrôles — `error_count()` de LibRaw ; la plage des données capteur
  (`data_offset`, `data_size` de `get_internal_data_pointer()`) doit être dans le fichier ; le datastream
  compte les octets demandés au-delà de la fin (tolérance 1 Mo : le décodeur Olympus lit au-delà de la fin
  d'un ORF complet).
- `Initialize` lit l'en-tête seulement (`open_datastream` + `adjust_sizes_info_only` sur une instance jetée) ;
  le premier `CopyPixels` rouvre le fichier avec une nouvelle instance et développe (`CLAUDE.md` §7.1).
  La taille finale annoncée doit être exactement celle développée (sinon `WINCODEC_ERR_BADIMAGE`) : vérifié
  sur tout le corpus, y compris SuperCCD (S5000) et les variantes tournées.

### Familles de marques

Un seul backend sert les 9 CLSID ; `open()` refuse (`WINCODEC_ERR_UNKNOWNIMAGEFORMAT`) un fichier d'une
autre famille, pour que `GetContainerFormat` dise vrai et que l'arbitrage entre nos propres décodeurs soit
déterministe le jour où des motifs se recouvrent (§6). Classement par `maker_index` de LibRaw :
DNG (toute marque) → `raw_dng` ; Canon → `raw_canon` ; Nikon → `raw_nikon` ; Sony → `raw_sony` ;
Olympus, OM Digital → `raw_olympus` ; Fujifilm → `raw_fuji` ; Panasonic, Leica non DNG → `raw_panasonic` ;
Pentax, Ricoh non DNG → `raw_pentax` ; Sigma, Polaroid (X3F) → `raw_sigma` ; tout le reste → `raw_other`.
Conséquence : un fichier mal nommé (DNG renommé en `.nef`) n'est décodé que par le CLSID de sa famille ;
WIC choisit le décodeur par motif, pas par extension, donc c'est le comportement voulu.

### Miniature et aperçu embarqués

- `IWICBitmapDecoder::GetThumbnail` et `IWICBitmapFrameDecode::GetThumbnail` : le plus petit aperçu dont le
  grand côté fait au moins 256 px (sinon le plus grand) ; `GetPreview` : le plus grand.
- Formats : JPEG (décodé **dans le processus** par le décodeur JPEG de Windows :
  `CreateDecoder(GUID_ContainerFormatJpeg, &GUID_VendorMicrosoft)`), bitmaps 8 bits (PPM, Kodak).
  Non pris en charge : aperçus JPEG XL (DNG 1.7), H.265, 16 bits. En cas d'échec, l'aperçu suivant est essayé.
  Un aperçu annoncé JPEG qui ne commence pas par SOI + marqueur (EOS 20D : SOI suivi de RGB brut) n'est pas
  transmis au décodeur JPEG de Windows, qui écrit sinon « Corrupt JPEG data » sur la sortie d'erreur du
  processus hôte (vérifié : le décodeur JPEG intégré de Windows écrit ces messages libjpeg sur stderr).
- Rotation : l'orientation de l'image principale (`flip` de LibRaw) est appliquée à l'aperçu (les appareils
  enregistrent l'aperçu dans le sens du capteur). L'orientation propre à l'IFD de l'aperçu n'est pas utilisée
  (souvent absente).
- Ne fonctionne que dans un thread où COM est initialisé (toujours le cas d'un hôte WIC).

## 4. Fonctions non prises en charge (`E_NOTIMPL` / `WINCODEC_ERR_*`)

- Métadonnées : voir §9 (EXIF/XMP exposés par le core ; formats TIFF, CR3 et RAF lus ; CRW, MRW, X3F non lus).
- `IWICBitmapSourceTransform` : fait (`decodeReduced`, `half_size` de LibRaw quand la moitié suffit ; sinon le core réduit l'image complète).
- Profil ICC : aucun (sortie sRGB).
- **DNG avec perte** (compression JPEG « lossy DNG ») : non pris en charge, le port vcpkg est compilé sans
  la fonction `dng-lossy` (pas de libjpeg dans LibRaw) ; **DNG 1.7 JPEG XL** : non pris en charge
  (SDK DNG requis, `CLAUDE.md` §18).
- **Sigma X3F (Foveon)** : activé le 2026-12-12. Le registre vcpkg compile LibRaw 0.22.3 sans X3F ; le port overlay
  `ports/libraw` (copie du port, une ligne : `-DENABLE_X3FTOOLS=ON` qui définit `USE_X3FTOOLS` et
  `LIBRAW_USE_X3FTOOLS`) compile le lecteur Foveon de LibRaw (`src/x3f`, BSD, plafond d'allocation
  `LIBRAW_X3F_ALLOC_LIMIT_MB` 512). Format `raw_sigma` : `.x3f`, motif `FOVb` en position 0, **`default = false`** (activable à
  la main), famille `RawFamily::Sigma` (Sigma, et Polaroid dont les appareils ont un capteur Foveon). Échantillon CC0 :
  `sigma_dp1.x3f` (Sigma DP1, 9,8 Mo, raw.pixls.us n° 1116), dans `tests/corpus/fetch_raw.ps1`, décodé par `raw.e2e`
  comme les autres. Les autres échantillons X3F du site sont sous licence CC BY-NC-SA : non utilisés.
- RED (R3D), Redcode : hors périmètre (`video_pro`).
- Fichiers que LibRaw 0.22 refuse : par exemple `samsung_smg973u.dng` du corpus (« Unsupported file format »),
  gardé comme cas d'échec propre.
- Animation, multi-images : non (une frame).

## 5. Changements hors du module (à fusionner avec soin)

1. **`core/include/wickit/core/backend.h`** (additif) : `enum class Backend::EmbeddedImage { Thumbnail, Preview }`
   et `virtual HRESULT embeddedImage(StreamReader&, EmbeddedImage, ImageBuffer&)`, qui renvoie
   `WINCODEC_ERR_CODECNOTHUMBNAIL` par défaut. Aucun autre backend n'a besoin de changer.
2. **`core/src/wic_decoder.cpp`** : `WicDecoder::GetThumbnail`, `GetPreview` et `WicFrame::GetThumbnail`
   (frame 0) appellent ce point d'entrée sous le verrou du décodeur et renvoient un `IWICBitmap`
   (`CreateBitmapFromMemory`, pixels copiés). Sans image embarquée : `WINCODEC_ERR_CODECNOTHUMBNAIL`
   (miniatures, comme avant) et `WINCODEC_ERR_UNSUPPORTEDOPERATION` (`GetPreview`, comme avant) :
   comportement inchangé pour legacy et web. Le module heif (miniatures HEIF/AVIF) peut l'utiliser tel quel ;
   **risque de conflit de fusion** si la branche `module/heif` a ajouté un mécanisme équivalent.
3. **`app/wickitprobe/main.cpp`** (correctif) : l'affichage des miniatures appelait
   `printThumbnail(label, decoder->GetThumbnail(&thumb), thumb.get())` ; l'ordre d'évaluation des arguments
   n'étant pas spécifié, MSVC évaluait `thumb.get()` (nul) avant l'appel et affichait « none (0x00000000) »
   même quand la miniature existait. Le `HRESULT` est maintenant stocké avant. Invisible jusqu'ici (aucun
   décodeur ne fournissait de miniature).

## 6. Motifs WIC des RAW basés sur TIFF — proposition (non appliquée)

Constat (registre de cette machine, lecture seule) : le « Microsoft Raw Image Decoder »
`{41945702-8302-44A6-9445-AC98E8AFA086}` déclare 15 motifs, dont **`49492A00` et `4D4D002A` à la position 0**
(simple en-tête TIFF, masque plein), plus `IIRO`, `IIRS`, `MMOR`, `MMSR` (ORF), `IIU\0\x08` et `IIU\0\x18`
(RW2), `FUJIFILM` (RAF), `\0MRM` (MRW), `FOVb` (X3F), `ftypcrx` à 4 (CR3), `II\x1a\0\0\0HE` (CRW),
et deux motifs masqués à la position 8 (`IIII\0wR` / `MMMMRaw` de Leaf/Mamiya) ; il déclare
`ArbitrationPriority = 10` (la valeur la plus basse en priorité). Documentation Microsoft :
- « How the Windows Imaging Component works » : si plusieurs décodeurs ont un motif qui correspond, WIC
  appelle `QueryCapability` de chacun pour choisir le meilleur ;
- « General Registry Entries » : `ArbitrationPriority` (0 à 10, défaut 0) place un codec derrière ceux
  de valeur plus faible, **avant** l'arbitrage par `QueryCapability`.
Le décodeur RAW de Microsoft se met donc volontairement derrière le décodeur TIFF de Windows (priorité 0)
et laisse `QueryCapability` trancher.

Observé sur cette machine (`wickitprobe` en mode `system`, img_raw non enregistrée, extension « Raw Image »
du Store présente) : NEF, ARW, PEF, SRW et CR2 sont attribués au « Microsoft Raw Image Decoder » malgré
sa priorité 10 et la présence du décodeur TIFF (priorité 0, même motif `II*\0`) : le décodeur TIFF de
Windows refuse donc ces fichiers à l'arbitrage, et un décodeur à motif TIFF strict peut gagner. C'est un
indice favorable à la proposition, pas une preuve pour notre décodeur.
Le DNG de l'iPhone est attribué à un décodeur intégré « DNG Decoder » `{981D9411-909E-42A7-8F5D-A747FF052EDB}`
(windowscodecs.dll, absent de `HKCR\CLSID` : composant interne) qui ne renvoie que l'aperçu embarqué
(852×640 au lieu de 4032×3024).

```
## 2026-12-10 — RAW basés sur TIFF : motif d'en-tête TIFF et arbitrage par QueryCapability
Contexte : NEF, NRW, ARW, SRF, SR2, DNG, PEF, SRW, 3FR, MEF, MOS, ERF, KDC, DCR, IIQ n'ont pas de signature
propre (en-tête TIFF). Sans motif, CreateDecoderFromStream ne choisit jamais nos décodeurs (décision du
2026-12-09) ; l'extension n'intervient pas.
Décision proposée : ajouter `II*\0` et `MM\0*` (position 0) à raw_nikon, raw_sony, raw_dng, raw_pentax et
raw_other, sans ArbitrationPriority (0) ; notre QueryCapability est strict : il refuse tout fichier que
LibRaw n'identifie pas comme un RAW de sa famille (TIFF ordinaire refusé, testé par `raw.e2e` avec un TIFF
RGB construit à la main), donc le décodeur TIFF de Windows reste seul candidat pour les TIFF.
À vérifier dans le Bac à sable avant d'adopter : (1) un NEF/ARW/DNG est attribué à notre décodeur et pas au
décodeur TIFF de Windows (qui peut annoncer « CanDecodeSomeImages » sur l'IFD0 d'un NEF) ; (2) des TIFF
ordinaires (8/16 bits, multipages, LZW, JPEG) restent au décodeur TIFF ; (3) coût de QueryCapability
(ouverture LibRaw de l'en-tête) sur un dossier de gros TIFF ; (4) avec le décodeur RAW de Microsoft actif,
lequel gagne (le sien est en priorité 10, le nôtre en 0).
Alternatives écartées : motifs plus longs (aucune signature fixe : la marque est dans une entrée d'IFD à
position variable) ; ArbitrationPriority > 0 (nous placerait derrière le décodeur TIFF de Windows) ;
association par extension (WIC ne l'utilise pas pour CreateDecoderFromStream).
Conséquences : nos décodeurs RAW reçoivent un QueryCapability pour chaque TIFF ouvert via WIC.
```

Ce qui est vérifié ici : la stricte sélectivité de `QueryCapability` (TIFF ordinaire, fichiers d'une autre
famille, fichiers corrompus refusés). Ce qui ne l'est pas : le comportement réel de l'arbitrage de WIC (règle 9 :
pas de motif écrit sans vérification ; le Bac à sable est réservé au coordinateur).

Remarque : les formats qui ont déjà un motif propre (CR2 masqué, CR3, CRW, ORF, RAF, RW2) recouvrent ceux du
décodeur RAW de Microsoft ; avec notre priorité 0 contre sa priorité 10, nous devrions être choisis quand
l'utilisateur force ces extensions (non vérifié, Bac à sable). Par défaut, l'installeur ne coche pas une
extension qu'un décodeur Windows qui démarre déclare déjà (décision du 2026-12-10 pour WebP/JXL) : voir
`raw.registration.e2e` pour ce que fait cette machine.

## 7. Licences (à ajouter à `THIRD_PARTY_NOTICES.md`)

Liés statiquement dans `img_raw.dll` :
- **LibRaw 0.22.3** — choisi sous **CDDL-1.0** (double licence LGPL-2.1 / CDDL-1.0). Copyright (C) 2008-2025
  LibRaw LLC. Reprendre `COPYRIGHT` et `LICENSE.CDDL` de la source 0.22.3 (non modifiée ; port vcpkg,
  `https://github.com/LibRaw/LibRaw/archive/0.22.3.tar.gz`). Mentions incluses dans `COPYRIGHT` :
  code de dcraw.c (Dave Coffin) ; DCB et FBDD (Jacek Gozdz, BSD 3 clauses) ; morceaux du DNG SDK 1.4
  (Adobe, MIT). La bibliothèque X3F (Roland Karlsson, BSD) est compilée par le port overlay `ports/libraw`.
- **Little CMS 2 (lcms2)** — MIT (dépendance de LibRaw via vcpkg).
- **zlib** — licence zlib (DNG deflate).
Le port tire aussi **JasPer** (licence JasPer 2.0) pour la compilation, mais LibRaw est compilé sans
`USE_JASPER` (RedCine désactivé) : JasPer n'est pas lié dans la DLL (vérifié par la liste des
dépendances de la cible et `libraw_config.h`).
Corpus de test (non distribué) : fichiers raw.pixls.us sous CC0 1.0.

## 8. Questions ouvertes

1. Adopter la proposition du §6 (motifs TIFF) après vérification dans le Bac à sable ?
2. Sortie 16 bits optionnelle (réglage de l'installeur) ou seulement 8 bits ?
3. `half_size` pour les miniatures quand `core` aura `IWICBitmapSourceTransform` : le développement complet
   coûte ~1 s (Release) à ~3 s (Debug + ASan) pour 8 à 28 Mpx ; acceptable pour une visionneuse, long
   pour un dossier de miniatures si l'Explorateur n'utilise pas `GetThumbnail`.
4. Faut-il un réglage pour la luminosité automatique et la balance des blancs (as shot / auto) ?
5. Fichiers à orientation réelle (portrait) : le corpus n'en a aucun ; les variantes tournées sont créées
   en modifiant la balise Orientation de l'IFD0 (vérifié pour les fichiers où LibRaw lit cette balise).
6. **Sélection par défaut** (décision du 2026-12-10, WebP/JXL) : sur cette machine, `install --modules raw`
   ne coche **aucune** extension RAW, car le « Microsoft Raw Image Decoder » (et pour `.dng` le
   « DNG Decoder » intégré) démarrent. Or le décodeur DNG intégré ne donne que l'aperçu basse définition.
   Faut-il une exception (cocher `.dng` par défaut), ou un test de qualité (taille de la frame comparée à
   celle annoncée par LibRaw) dans `wic_inventory` ? Sans extension du Store (Windows 10, Bac à sable),
   toutes les extensions RAW seraient cochées.
7. Le fichier raw.pixls.us « Samsung SM-G973U » (`.dng`) est en réalité un JPEG JFIF : à signaler à
   raw.pixls.us ? Gardé comme cas négatif.

## 9. Métadonnées EXIF / XMP (2026-12-12)

Exposées par le core (`Backend::metadata`, `IWICMetadataBlockReader` et lecteur de requêtes : `/ifd/...`, `/ifd/exif/...`,
`/ifd/{ushort=34853}` pour le GPS, XMP en balise 700), orientation annoncée **1** (l'image est déjà tournée).
- **Formats TIFF** (CR2, NEF, ARW, DNG, ORF, PEF, RW2…) : le fichier est la structure TIFF (`exif::rebuild`).
- **CR3** (`modules/raw/src/container_meta.cpp`) : ISO BMFF, `ftyp` de marque `crx ` ; `moov` → boîte `uuid`
  `85C0B687-820F-11E0-8111-F4CE462B6A48` → `CMT1` (IFD0 : marque, modèle, date, artiste…), `CMT2` (IFD Exif : exposition,
  ouverture, ISO, focale, objectif…), `CMT4` (IFD GPS) ; `CMT3` (note de fabricant Canon) non lue. XMP : boîte `uuid`
  `BE7ACFCB-97A9-42E8-9C71-999491E3AFAC` de premier niveau. Les IFD sont recopiés dans un `exif::Builder` (valeurs
  re-encodées en little-endian) ; pointeurs de sous-IFD, données d'image et note de fabricant ne sont pas copiés.
- **RAF** : en-tête `FUJIFILMCCD-RAW ` ; décalage et longueur (big-endian, 0x54 et 0x58) du JPEG intégré ; segments
  APP1 du JPEG : `Exif\0\0` + TIFF (reconstruit par `exif::rebuild`), ou paquet XMP s'il y en a un.
- Bornes (fichiers non fiables) : 256 boîtes par niveau, CMTn ≤ 256 Kio, XMP ≤ 4 Mio, 512 entrées par IFD, valeurs ≤ 8 Kio,
  64 segments JPEG, tous les décalages et tailles comparés à la taille du flux ; une erreur donne « pas de métadonnées »
  (`S_FALSE`), jamais un échec du décodage. Le harnais `fuzz_raw` appelle `readContainerMetadata` sur chaque entrée,
  sans attendre que LibRaw accepte le fichier.
- Test : `raw.e2e` (valeurs vérifiées sur `canon_eosr6.cr3` et `fujifilm_s5000.raf` : marque, modèle, date, ISO, exposition,
  focale, objectif, GPS, XMP, orientation 1).
