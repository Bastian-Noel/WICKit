# Notes du module `img_pro` (branche `module/pro`)

Document de travail pour le coordinateur (fusion de `PROGRESS.md`, `DECISIONS.md`, `THIRD_PARTY_NOTICES.md`).

## Avancement

| Format | État | Tests |
|---|---|---|
| Radiance HDR | ✅ décodage | e2e 13 fichiers (valeurs flottantes exactes), 12 corrompus + 26 tronqués, fuzz 20 s |
| OpenEXR | ✅ décodage | e2e 9 fichiers (valeurs half/float exactes, YC avec tolérance), 3 invalides + 18 tronqués, fuzz 20 s |
| JPEG 2000 (JP2/JPX/JPF + codestream) | ✅ décodage | e2e 9 fichiers (sans perte exacts, sYCC ±1, avec perte ±16), 4 invalides + 18 tronqués, réduction 1/2 et 1/4 (`pro.backends`), fuzz 20 s ×2 |
| DPX | ✅ décodage | e2e 12 fichiers (8/10/12/16 bits, packing A/B, BE/LE, orientations 0–3, padding de fin de ligne, valeurs 16 bits exactes), 10 invalides + 24 tronqués, fuzz 20 s |

Total e2e (`pro.e2e`) : 43 fichiers valides, 115 fichiers corrompus/tronqués (tous en code 2), 0 échec.
Build `dev` (ASan) : 12/12 tests CTest verts (pro.e2e, pro.backends, 5 fuzzers, pro.registration.e2e,
core.unit, core.registration, formats.table, wickitprobe.e2e).
Build `release` (/W4, LTCG) : 0 avertissement, 7/7 tests verts (les fuzzers ne sont construits qu'en `dev`).

Pour chaque format : enregistrement vérifié dans la racine de test HKCU (`pro.registration.e2e`), décodeur WIC
chargé sans enregistrement (`wickitprobe --dll`), valeurs natives comparées par `pro_dump` (outil de test qui
écrit les pixels dans le format natif : flottant, half, 16 bits ; un PNG écrêterait les valeurs HDR).
**Windows n'a aucun décodeur** pour ces formats sur la machine de développement (`wickitprobe --list-decoders` :
BMP, GIF, ICO, CUR, JPEG, PNG, TIFF, DNG, WMPhoto, DDS, HEIF, WebP, RAW, JPEG XL) ; le test e2e essaie aussi
le mode `system` sur chaque fichier : aucun n'est décodé par Windows. Tous les formats restent cochés par défaut.

Reste à faire pour « terminé » au sens de CLAUDE.md §14.4 : test manuel Explorateur, corpus réel, fuzz 1 h,
raccourcis rapides (§7.2) branchés sur WIC.

## Radiance HDR

- Parseur maison écrit depuis la description du format Radiance (en-tête, `FORMAT=`, ligne de résolution,
  RLE ancien et nouveau) ; KImageFormats (`hdr.cpp`) lu seulement pour les cas limites.
- Sortie `128bppRGBAFloat` linéaire, alpha = 1.
- Conversion RGBE → flottant : `m × 2^(e−136)` (comme `rgbe.c` de G. Ward, stb_image, OpenImageIO) ;
  Radiance (`colr_color`) ajoute 0,5 à la mantisse : non retenu (1,0 codé `128 128 128 129` reste exactement 1,0).
- **EXPOSURE** : non appliqué (valeurs stockées telles quelles, comme les visionneuses de Radiance, stb, OIIO).
  Les valeurs du fichier ont déjà été mises à l'échelle pour l'affichage par `pfilt -e` ; diviser par EXPOSURE
  (ce que fait KImageFormats) rendrait des images trop sombres ou trop claires. `COLORCORR`, `PIXASPECT`
  et `PRIMARIES` sont aussi ignorés.
- XYZE (`32-bit_rle_xyze`) converti en RGB avec les primaires standard de Radiance (blanc E), pour que
  XYZ (1,1,1) donne RGB (1,1,1).
- Les 8 orientations suivent `pix2loc` de Radiance (`resolu.c`). **Écart relevé** : KImageFormats associe
  `-X … +Y` à une rotation de 90° qui place le début de chaque colonne en haut ; d'après `pix2loc`, `+Y`
  croît vers le haut, donc la colonne commence en bas. Nous suivons Radiance (à confirmer sur un fichier réel
  produit par `pfilt -r 90` ou `protate`).
- Toute première ligne `#?…` est acceptée par le décodeur ; WIC ne propose le fichier que pour `#?RADIANCE`
  et `#?RGBE` (motifs de `formats.toml`).
- Bornes : ligne d'en-tête ≤ 4 Kio, en-tête ≤ 1 Mio, 100 Mpx, au moins 4 octets par ligne de balayage
  annoncée (refus avant allocation), comptes de répétition et de RLE vérifiés contre la longueur de ligne.

## OpenEXR

- OpenEXR 3.5.5 (vcpkg, BSD-3) et ses dépendances Imath (BSD-3), libdeflate (MIT), OpenJPH (BSD-2), zstd (BSD-3),
  liés statiquement.
- Lecture par un `Imf::IStream` sur `wickit::StreamReader` (pas de copie du fichier), taille fournie (`size()`)
  pour que le cœur vérifie les offsets des blocs.
- **Limites par fichier** : `Imf::ContextInitializer` (`setMaxImageSize(65536, 65536)`, `setMaxTileSize(16384,
  16384)`, gestionnaire d'erreurs muet) passé à `Imf::InputFile`. Aucun réglage global d'OpenEXR n'est modifié.
  Remarque : OpenEXR étant lié statiquement, son état « global » (pool de threads, limites par défaut) est de
  toute façon privé à `img_pro.dll`.
- **Threads** : 0 (décodage dans le thread appelant). Le pool d'Imf est global à la bibliothèque : le passer à
  1–2 threads exigerait `setGlobalThreadCount`, qui crée des threads survivant au décodeur (problème pour
  `DllCanUnloadNow` dans l'Explorateur). À revoir si le décodage d'EXR volumineux est trop lent.
- Première partie seulement (`InputFile` ouvre la partie 0 d'un fichier multipart). Données profondes (deep) :
  `E_NOTIMPL` (drapeau « non-image » de l'en-tête pour un fichier à une partie ; une partie 0 profonde dans un
  multipart échoue à l'ouverture).
- Canaux : R, G, B (manquants = 0), A (absent = 1), Y et YA (gris), Y + RY/BY (luminance/chrominance,
  converti par `Imf::RgbaInputFile`, qui n'accepte pas de `ContextInitializer` : l'en-tête a été validé par
  `open()` avec les limites, et on vérifie qu'il n'a pas changé). Calques seuls (`diffuse.R`…), noms
  arbitraires, canaux RGB sous-échantillonnés : `E_NOTIMPL`.
- Sortie : la **display window** ; les pixels hors data window sont noirs transparents, la data window hors
  display window est rognée. `64bppRGBAHalf` si tous les canaux lus sont half, `128bppRGBAFloat` sinon
  (UINT converti en flottant). Valeurs linéaires (scRGB) ; l'attribut `chromaticities` est ignoré (à convertir
  en profil ICC plus tard).
- Fichier incomplet (`isComplete()` faux) ou erreur de lecture : `WINCODEC_ERR_BADIMAGE`.
- **Attribut preview** (`Header::hasPreviewImage()`, `previewImage()` : RGBA 8 bits déjà corrigé pour
  l'affichage) : candidat naturel pour `GetThumbnail` (§7.2) dès que `core` exposera une miniature embarquée
  dans `Backend` ; lisible sans décoder l'image (il est dans l'en-tête). Non branché.

## JPEG 2000

- OpenJPEG 2.5.4 (vcpkg, BSD-2), lié statiquement (pas Grok, AGPL : décision du 2026-12-10).
- Deux formats WIC (`jp2` : boîte signature JP2, `.jp2/.jpf/.jpx` ; `j2k` : codestream `FF4FFF51`,
  `.j2k/.j2c/.jpc/.jhc`), un backend paramétré.
- Lecture par callbacks de flux OpenJPEG sur `StreamReader` ; `open()` lit seulement l'en-tête principal.
- **Mode strict** (`opj_decoder_set_strict_mode`) : un codestream tronqué échoue au lieu de rendre une image
  partielle (WIC ne sait pas signaler une image incomplète). 2 threads (`opj_codec_set_threads`, pool propre au
  codec, détruit avec lui).
- Palette (`pclr`), `cmap`, `cdef` appliqués par OpenJPEG ; alpha = composante marquée par `cdef`, sinon la 2ᵉ
  de 2 ou la 4ᵉ de 4.
- Couleur : sRGB / gris / non précisé tels quels ; sYCC (énuméré, ou deviné pour un codestream à chroma
  sous-échantillonnée, comme `opj_decompress`) converti en RGB (coefficients BT.601) ; profil ICC (`colr`
  méthode 2) exposé par `GetColorContexts`. CMYK, e-sYCC, CIELab : `E_NOTIMPL`. Les composantes
  sous-échantillonnées sont agrandies au plus proche voisin.
- Sortie : `32bppBGRA` si toutes les composantes ont ≤ 8 bits, `64bppRGBA` sinon ; mise à l'échelle sur toute
  la plage (composantes signées décalées).
- **Décodage réduit** : `createJpeg2000Backend(container, reduce)` (niveaux de résolution écartés, taille
  `⌈w/2^r⌉`) ; testé par `pro.backends` (1/2, 1/4, refus au-delà du nombre de niveaux). À brancher sur
  `IWICBitmapSourceTransform` quand `core` l'aura.
- HTJ2K : OpenJPEG 2.5 le décode (non testé : OpenJPEG n'encode pas en HT ; OpenJPH, déjà présent comme
  dépendance d'OpenEXR, pourrait produire un échantillon `.jhc`).
- Bornes : 100 Mpx en sortie, 400 M échantillons au total sur toutes les composantes.

## DPX

- Parseur maison écrit depuis SMPTE 268M (aucun code tiers ; FFmpeg `dpx.c` consulté de mémoire seulement
  pour l'ordre des échantillons 10 bits, aucune copie).
- Deux ordres d'octets (`SDPX` / `XPDS`), 8/10/12/16 bits, descripteurs 50 (RGB), 51 (RGBA), 52 (ABGR), 6 (luma) ;
  remplissage méthode A (bourrage dans les bits de poids faible) et B (poids fort) ; lignes alignées sur
  32 bits, plus le bourrage de fin de ligne s'il est défini ; repli sur des lignes non alignées pour 8/16 bits
  si le fichier est trop court pour l'alignement (comme FFmpeg) ; orientations 0 à 3 (miroirs).
- Sortie : `32bppBGRA` pour 8 bits, `64bppRGBA` sinon.
- **Politique log → linéaire** : aucune conversion ; les valeurs de code sont restituées telles quelles,
  quel que soit le champ « transfer » (densité d'impression / logarithmique Cineon). Une image log paraît donc
  terne, comme dans FFmpeg et la plupart des visionneuses. Conversion Cineon possible plus tard (option) :
  `lin = (10^((code − 685) × 0,002 / 0,6) − offset) / (1 − offset)`, noir 95, blanc 685, gamma 0,6 (valeurs
  usuelles, à vérifier dans la spécification Kodak avant implémentation).
- `E_NOTIMPL` : éléments d'image autres que le premier (canal alpha séparé, etc.), descripteurs autres
  (R/G/B/A isolés, profondeur, YCbCr 4:2:2 et 4:4:4, composite, utilisateur), 1 / 32 / 64 bits (dont flottant),
  données signées, compression RLE, 10/12 bits « packed » (packing 0, ordre des bits non vérifié dans la
  norme), orientations transposées 4 à 7.

## Liste des `E_NOTIMPL` et limites

- HDR : aucune (format complet) ; EXPOSURE/COLORCORR/PRIMARIES ignorés.
- EXR : deep, calques/noms arbitraires, RGB sous-échantillonné, parties autres que la première, multivues ;
  miniature preview non exposée ; `chromaticities` ignoré.
- JPEG 2000 : CMYK, e-sYCC, CIELab ; un seul codestream des JPX multi-codestreams ; pas de décodage par région.
- DPX : voir ci-dessus.
- `WicDecoder` (core) : pas de miniature embarquée ni d'`IWICBitmapSourceTransform`.

## Changements dans `core`

Aucun.

## Fichiers modifiés hors du module

- `vcpkg.json` : feature `pro` → `openexr`, `openjpeg`.
- `formats.toml` (entrées `pro` seulement) : `pixel_formats` (`hdr` : rgbafloat ; `exr` : rgbahalf + rgbafloat ;
  `jp2`/`j2k`/`dpx` : bgra8 + rgba16). Aucun GUID ni motif modifié.
- `tests/e2e/test_pro.py`, `tests/e2e/test_pro_registration.py` (nouveaux).

## Propositions (non appliquées)

- `formats.toml` : ajouter `.jph` (HTJ2K dans un conteneur JPH, même boîte signature que JP2, marque `jph `)
  au format `jp2`, et le type MIME `image/jph`. OpenJPEG lit ce conteneur.
- `.pic` sans en-tête `#?` : certains anciens fichiers Radiance commencent directement par des lignes de variables ;
  ils ne sont proposés par WIC à aucun motif. Ajouter un motif `#?` (2 octets) serait trop générique ;
  laisser tel quel.
- Motif HDR supplémentaire `#?` + nom de programme quelconque (ex. `#?AUTOPANO`) : à évaluer sur un corpus réel.

## Décisions proposées (modèle §19)

## 2026-12-10 — Radiance HDR : valeurs stockées, sans EXPOSURE
Contexte : le format Radiance enregistre dans `EXPOSURE` le facteur déjà appliqué aux pixels ; les lecteurs
divergent (KImageFormats divise, stb/OIIO/Radiance n'appliquent rien).
Décision : sortie flottante des valeurs stockées, `m × 2^(e−136)`, sans EXPOSURE ni COLORCORR ; XYZE converti
avec les primaires standard de Radiance ; orientations selon `pix2loc`.
Alternatives écartées : diviser par EXPOSURE (images trop sombres ou claires à l'affichage) ; `(m + 0,5)` de
`colr_color` (1,0 ne serait plus exact).
Conséquences : mêmes valeurs que la plupart des outils ; une option « radiance absolue » reste possible.

## 2026-12-10 — OpenEXR : limites par fichier, aucun thread, display window
Contexte : nous vivons dans l'Explorateur et d'autres applications.
Décision : `ContextInitializer` par fichier (taille max 65536², tuile max 16384²) ; décodage sans thread
(le pool d'Imf est global) ; sortie de la display window, transparente hors data window ; half si tous les
canaux le sont, flottant sinon ; première partie seulement.
Alternatives écartées : `setGlobalThreadCount` (threads survivant au décodeur), sortie de la data window.
Conséquences : EXR volumineux décodés sur un seul cœur.

## 2026-12-10 — JPEG 2000 : mode strict, sortie 8 ou 16 bits
Décision : OpenJPEG en mode strict (fichier tronqué refusé) ; `32bppBGRA` jusqu'à 8 bits, `64bppRGBA` au-delà ;
sYCC converti en RGB ; CMYK/e-sYCC/CIELab `E_NOTIMPL` ; facteur de réduction disponible dans le backend.

## 2026-12-10 — DPX : valeurs de code sans conversion log → linéaire
Décision : les valeurs de code sont restituées telles quelles (8 bits → BGRA, 10/12/16 → RGBA 16 bits),
quel que soit le champ transfer ; 10/12 bits « packed » non pris en charge (ordre des bits non vérifié).
Alternatives écartées : conversion Cineon systématique (fausse pour les fichiers vidéo/linéaires, paramètres
noir/blanc propres à chaque production).

## Mentions de licence à ajouter (`THIRD_PARTY_NOTICES.md`)

- OpenEXR 3.5.5 — BSD-3-Clause, © Contributors to the OpenEXR Project.
- Imath 3.2.3 — BSD-3-Clause, © Contributors to the OpenEXR Project.
- OpenJPH 0.32 — BSD-2-Clause, © Aous Naman et al. (dépendance d'OpenEXR, compression HTJ2K).
- libdeflate 1.27 — MIT, © Eric Biggers.
- zstd — BSD-3-Clause (option GPL-2.0 non retenue), © Meta Platforms, Inc.
- OpenJPEG 2.5.4 — BSD-2-Clause, © Université catholique de Louvain (UCL) et contributeurs.
- KImageFormats (LGPL) : lu seulement pour les cas limites du HDR, aucun code repris (mention facultative).

## Questions ouvertes

- Orientation des HDR « colonne d'abord » (`±X … ±Y`) : confirmer sur un fichier réel (écart avec KImageFormats).
- DPX 10/12 bits packing 0 : trouver le texte de SMPTE 268M (figure du « packed ») ou des fichiers réels.
- EXR : faut-il exposer la data window plutôt que la display window pour les rendus recadrés ?
- `GetColorContexts` pour les sorties flottantes : WIC considère 128bppRGBAFloat comme scRGB ; pour EXR avec
  `chromaticities` non sRGB, générer un profil ICC (lcms2) ?
