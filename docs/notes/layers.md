# Notes du module `img_layers` (branche `module/layers`)

Dernière mise à jour : 2026-12-10. Travail en parallèle (DECISIONS 2026-12-10) : ce fichier remplace
`PROGRESS.md` / `DECISIONS.md` pour ce module jusqu'à la fusion.

## Avancement

| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| layers | PSD / PSB | ⏳ décodage + enregistrement OK | dev + release ; e2e 19 fichiers pixels exacts (ou tolérance d'arrondi du détourage), 13 refusés générés + troncatures, fuzz 20 s, registre (racine HKCU) | Composite seulement. Bitmap, gris, indexé, RVB ; 8/16/32 bits ; RAW et PackBits ; PSB. Manque : Explorateur (manuel), fichiers Photoshop réels, fuzz 1 h |
| layers | ORA | ⏳ décodage + enregistrement OK | e2e 4 fichiers pixels exacts, 5 refusés (dont 2 bombes zip) + troncatures, fuzz 20 s, registre | `mergedimage.png` 8/16 bits, gris, palette + tRNS, iCCP, pHYs, descripteurs de données ZIP. Manque : Explorateur, fichiers réels (MyPaint, GIMP, Krita) |
| layers | KRA | ⏳ décodage + enregistrement OK | e2e 2 fichiers pixels exacts, 4 refusés (dont 2 bombes zip) + troncatures, fuzz 20 s, registre | Même chemin que ORA ; `preview.png` comme miniature. Manque : Explorateur, fichiers Krita réels |
| layers | XCF | ⏳ décodage OK | e2e, fuzz 20 s | Parseur porté de KImageFormats ; une partie des modes de fusion des calques seulement |

### Résultats des tests

- Preset `dev` (Debug + ASan + fuzzers), `build.ps1 -Modules layers` : **9/9 tests verts**
  (`layers.e2e`, `layers.psd.fuzz`, `layers.ora.fuzz`, `layers.kra.fuzz`, `layers.registration.e2e`, `core.unit`,
  `core.registration`, `formats.table`, `wickitprobe.e2e`).
  - `layers.e2e` : 25 fichiers décodés (pixels comparés au manifeste), 75 fichiers refusés proprement (sortie 2) :
    22 générés (modes non pris en charge, bombes zip, PackBits corrompu…) + 2 troncatures par fichier valide + 3 fichiers de bruit.
  - Fuzzers : 20 s chacun, corpus amorcé par `layers.e2e` ; le harnais appelle aussi `Backend::thumbnail`.
- Fuzz manuel de 10 min par backend (preset `dev`, ASan, corpus copié de `layers.e2e`) : PSD 6,5 M exécutions,
  ORA 3,2 M, KRA 3,5 M, **aucun plantage ni fuite**. Le critère « fuzz 1 h » de §14.4 reste à faire.
- Preset `release` (`build.ps1 -Preset release -Modules layers`, /GL /LTCG /guard:cf) : **6/6 tests verts**
  (`layers.e2e`, `layers.registration.e2e`, `core.unit`, `core.registration`, `formats.table`, `wickitprobe.e2e` ;
  les fuzzers ne sont construits qu'en `dev`). Aucun avertissement à /W4.

### Décodeurs de Windows

`wickitprobe --list-decoders` (machine de développement) : **aucun** décodeur WIC pour `.psd`, `.psb`, `.ora`,
`.kra`, `.xcf`. Le mode « system » d'`wickitprobe` échoue sur tous les échantillons ; `install --dry-run` sélectionne
donc les quatre extensions implémentées par défaut.

## Ce qui est implémenté

### PSD / PSB (`modules/layers/src/psd.cpp`)

Écrit depuis la spécification Adobe (« Photoshop File Formats Specification »).

- En-tête : signature `8BPS`, version 1 (PSD, 30 000 px max par côté) ou 2 (PSB, 300 000 px), 1 à 57 canaux
  (la spécification dit 56 ; Photoshop en écrit 56 + transparence), profondeurs 1/8/16/32.
- Sections sautées par leur longueur (jamais par l'analyse de leur contenu) : données de mode de couleur (palette
  lue pour l'indexé : 256 R, 256 V, 256 B), ressources, calques et masques (longueur sur 8 octets en PSB).
- Ressources lues : 1005 (résolution, 16.16 en pixels par pouce), 1036 (miniature JPEG ou RVB brut), 1033 (miniature
  Photoshop 4, BVR), 1039 (profil ICC), 1047 (index transparent), 1057 (« hasRealMergedData »). Tout autre bloc est sauté.
  Une section de ressources abîmée arrête la lecture des ressources, sans faire échouer le fichier.
- Données d'image : brut ou PackBits (compteurs sur 2 octets, 4 en PSB). Seuls les canaux utilisés sont lus
  (couleur + éventuellement transparence, qui sont les premiers) : table des compteurs bornée en mémoire.
- Sorties : 8 bits → `32bppBGRA` ; 16 bits → `64bppRGBA` ; 32 bits (flottant, linéaire chez Photoshop) →
  `128bppRGBAFloat` (scRGB, convention WIC). Bitmap (1 = noir) et indexé → BGRA. Gris → répliqué sur R, V, B.
  Flottants non finis remplacés par 0.
- **Sémantique de l'alpha** (spécification + cas limites relevés dans KImageFormats) : le premier canal
  supplémentaire n'est la transparence du composite **que** si la section des calques le signale :
  nombre de calques négatif (« the first alpha channel contains the transparency data for the merged result »),
  ou clé d'information additionnelle `Mtrn`/`Mt16`/`Mt32`, ou nombre négatif dans `Lr16`/`Lr32` (documents
  16/32 bits). Sinon les canaux supplémentaires sont des sélections enregistrées ou des couches de ton direct :
  ignorés (image opaque). La ressource 1053 (« alpha identifiers ») n'est pas utilisée (sémantique ambiguë, voir
  questions ouvertes).
- Quand l'alpha est présent, les couleurs du composite sont « détourées sur blanc » par Photoshop
  (stocké = couleur × alpha + blanc × (1 − alpha)) : le décodeur rend l'alpha droit (non prémultiplié),
  couleur = 0 quand alpha = 0. Arrondi au plus proche : écart ≤ 2 sur 8 bits pour alpha ≥ 64 (tolérance des tests).
- Indexé : l'index désigné par la ressource 1047 devient transparent.
- Profil ICC exposé (`GetColorContexts`) seulement s'il est de type RVB (`RGB ` à l'offset 16) et que la sortie n'est
  pas flottante : un profil gris ne décrit pas la sortie BGRA, et la sortie flottante est en scRGB linéaire.
- Miniature embarquée (§7.2) : 1036 prioritaire sur 1033 ; JPEG décodé par le décodeur JPEG de **Windows** (WIC,
  `CreateDecoder(GUID_ContainerFormatJpeg)`), RVB brut décodé directement ; 4096 px max par côté, 16 Mo max.

### ORA / KRA (`modules/layers/src/zip_image.cpp`)

- minizip-ng (lecture seule) sur un flux personnalisé (`mz_stream_vtbl`) qui lit le `IStream` WIC : pas de copie du
  fichier en mémoire. libspng lit l'entrée PNG en flux (`spng_set_png_stream`).
- Validation : premier en-tête local `PK\3\4`, entrée `mimetype` présente et égale à `image/openraster` ou
  `application/x-krita` (espaces/retours de fin tolérés), 64 octets max.
- Image : `mergedimage.png` (les deux formats). Sorties : PNG ≤ 8 bits → `32bppBGRA`, 16 bits → `64bppRGBA`
  (gris, palette, tRNS développés par libspng). iCCP → `GetColorContexts`. pHYs (unité mètre) → DPI.
- Miniature : `Thumbnails/thumbnail.png` (ORA), `preview.png` (KRA), 4096 px max. **Jamais** utilisée à la place
  d'une image fusionnée absente : sans `mergedimage.png`, `Initialize` renvoie `E_NOTIMPL` (composition des calques
  non écrite).
- **Bombes zip**, quatre garde-fous : taille déclarée ≤ 1 Gio ; jamais plus d'octets lus que la taille déclarée
  (même si le flux deflate en contient plus) ; entrées > 16 Mio refusées si le taux de compression dépasse 100:1
  (le contenu est un PNG déjà compressé : un tel taux ne vient que d'une bombe) ; limites libspng
  (300 000 px par côté, puis 100 Mpx par `checkedImageSize`, 16 Mo par bloc auxiliaire conservé, 64 Mo au total).
  Méthodes acceptées : stockée et deflate ; entrées chiffrées refusées.
- L'archive est rouverte à chaque appel (`open`, `decodeFrame`, `thumbnail`) : le `StreamReader` est déplacé par
  `WicDecoder` après `open`, le backend ne garde aucun pointeur dessus.

### Échantillons de test (`modules/layers/tests/make_layers_samples.cpp`)

PSD/PSB écrits par le générateur selon la spécification (pas par Photoshop) ; ORA/KRA écrits par un petit écrivain
ZIP indépendant (zlib en deflate brut, descripteurs de données en option) avec des PNG libspng ; miniature JPEG
encodée par WIC. Cas couverts : RVB 8 bits brut/RLE (avec résolution, ICC, miniature brute), RVBA 8 bits (nombre de
calques négatif), sélection enregistrée ignorée, RVBA 16 bits (`Mt16`, `Lr16`), RVB 16 bits RLE, RVB 32 bits flottant,
RVBA 32 bits RLE, gris 8/16, gris + alpha (`Mtrn`), indexé + index transparent, bitmap brut/RLE, PSB (RLE + `Mtrn`
à longueur sur 8 octets, brut), miniatures JPEG et Photoshop 4 ; ORA RVBA 8, RVB 16 + pHYs, palette + tRNS,
iCCP + descripteurs de données ; KRA RVBA 8 + preview, gris 16 stocké.
Refusés : CMYK, Lab, bichromie, pas de données fusionnées réelles, compression ZIP, largeur > 30 000, PSB 300 000²,
profondeur 4, indexé sans palette, RVB à 2 canaux, ligne PackBits trop longue / trop courte, données brutes
tronquées ; ORA sans `mergedimage.png`, mauvais `mimetype`, KRA donné au décodeur ORA, KRA sans `mimetype`,
`mergedimage.png` qui n'est pas un PNG, bombes (taille déclarée 4 Go, taille déclarée mensongère, bloc PNG de 64 Mo
compressé ~1000:1, IHDR 30 000 × 30 000).

## Fonctions non implémentées (`E_NOTIMPL` ou non prises en charge)

- PSD : modes **CMYK, Lab, multicanal, bichromie** → `E_NOTIMPL` dans `open` (QueryCapability ne revendique pas
  le fichier). Une conversion correcte exige un moteur de gestion de couleur (CMYK avec le profil ICC du fichier,
  encres de bichromie) ou n'est pas écrite (Lab → sRGB, faisable mathématiquement : candidat pour la suite).
- PSD : compression **ZIP** (2, 3) des données fusionnées → `E_NOTIMPL` (définie pour les canaux de calques, jamais vue
  dans le composite).
- PSD sans « Maximize compatibility » (ressource 1057, `hasRealMergedData` = 0) → `E_NOTIMPL` : il faudrait composer
  les calques. La miniature embarquée n'est alors pas exposée non plus (l'ouverture échoue).
- ORA / KRA sans `mergedimage.png` → `E_NOTIMPL` (composition depuis `stack.xml` / `maindoc.xml` non écrite).
- XCF : décodeur en place depuis le 2026-12-11 (composite recalculé ; modes de fusion partiels).
- Métadonnées (EXIF/XMP des ressources PSD 1058/1060, `documentinfo.xml` de KRA) : non exposées (le `WicDecoder` commun
  n'a pas encore de lecteur de métadonnées).
- `GetPreview` : non pris en charge (comme les autres modules).
- `IWICBitmapSourceTransform` / décodage réduit : absent.
- Pas de gestion du gAMA / cHRM des PNG (comme le décodeur PNG de Windows).

## Changements dans `core/` et hors du module (à fusionner avec soin)

1. **`core/include/wickit/core/backend.h`** : nouvelle méthode virtuelle
   `Backend::thumbnail(StreamReader&, ImageBuffer&)`, par défaut `WINCODEC_ERR_CODECNOTHUMBNAIL` (additif : aucun
   backend existant ne change de comportement).
2. **`core/src/wic_decoder.cpp`** : `IWICBitmapDecoder::GetThumbnail` et `IWICBitmapFrameDecode::GetThumbnail`
   (frame 0 seulement) appellent `Backend::thumbnail` ; résultat 32bppBGRA mis en cache dans le décodeur et renvoyé
   comme nouvel `IWICBitmap` (copie, via `CreateBitmapFromMemory`). Les échecs ne sont pas mis en cache.
   **Risque de conflit** : d'autres modules (heif, raw…) ont pu ajouter leur propre mécanisme de miniature
   embarquée ; à unifier lors de la fusion.
3. **`tests/fuzz/fuzz_backend.cpp`** : le harnais appelle aussi `Backend::thumbnail` (additif).
4. **`app/wickitprobe/main.cpp`** : correction d'un bogue — l'affichage des miniatures évaluait `thumb.get()` avant
   `GetThumbnail(&thumb)` (ordre d'évaluation des arguments non spécifié, MSVC de droite à gauche) : `wickitprobe`
   affichait toujours « none (0x00000000) » même quand une miniature existait.
5. **`formats.toml`** (entrées `layers` uniquement) : `pixel_formats` pour PSD (`bgra8`, `rgba16`, `rgbafloat`), ORA et
   KRA (`bgra8`, `rgba16`) ; XCF `implemented = false`. Aucun GUID modifié.
6. **`vcpkg.json`**, feature `layers` : `minizip-ng` **sans ses fonctions par défaut** (bzip2, lzma, zstd, pkcrypt,
   wzaes), avec `zlib` seulement : ORA et KRA n'utilisent que stocké/deflate, et cela évite de compiler et lier
   quatre bibliothèques de plus ; `libspng` inchangé.

## Décisions proposées (modèle `CLAUDE.md` §19)

## 2026-12-10 — PSD : transparence du composite seulement si la section des calques la signale
Contexte : un PSD peut avoir des canaux supplémentaires qui ne sont pas de la transparence (sélections enregistrées,
tons directs). La spécification dit que le premier canal alpha est la transparence du composite quand le nombre de
calques est négatif ; Photoshop ajoute aussi les clés `Mtrn`/`Mt16`/`Mt32`.
Décision : alpha = premier canal supplémentaire si nombre de calques < 0 (section principale, `Lr16` ou `Lr32`) ou clé
`Mtrn`/`Mt16`/`Mt32` ; sinon image opaque. Couleurs « dé-détourées » du blanc ; alpha droit en sortie.
Alternatives écartées : tout 4e canal = alpha (rendrait transparentes des images dont le 4e canal est une sélection) ;
ressource 1053 (sémantique de l'identifiant 0 non confirmée par la spécification).
Conséquences : un PSD écrit par un outil tiers qui met un alpha sans le signaler sera affiché opaque (à vérifier sur
un corpus réel, `tests/corpus/local/`).

## 2026-12-10 — Miniatures embarquées dans le décodeur WIC commun
Contexte : `CLAUDE.md` §7.2 (miniature PSD, `preview.png` KRA). Le `WicDecoder` commun renvoyait toujours
`WINCODEC_ERR_CODECNOTHUMBNAIL`.
Décision : `Backend::thumbnail` (par défaut « pas de miniature ») ; `GetThumbnail` du décodeur et de la frame 0 rendent
un `IWICBitmap` 32bppBGRA. La miniature JPEG de PSD est décodée par le décodeur JPEG de Windows (WIC), pas par
libjpeg-turbo (pas de dépendance de plus dans `img_layers`).
Alternatives écartées : libjpeg-turbo dans `img_layers` (dépendance pour quelques Ko de JPEG) ; miniature lue mais non
exposée.
Conséquences : non vérifié que l'Explorateur (fournisseur de miniatures photo de Windows) utilise
`IWICBitmapFrameDecode::GetThumbnail` : test manuel.

## 2026-12-10 — ORA/KRA : bornes contre les bombes zip
Décision : taille déclarée ≤ 1 Gio, lecture jamais au-delà de la taille déclarée, taux de compression ≤ 100:1 au-delà de
16 Mio, limites libspng (taille d'image, blocs auxiliaires). Une entrée chiffrée ou d'une autre méthode que stockée/deflate
est refusée.
Alternatives écartées : seulement les limites libspng (libspng saute les blocs inconnus quelle que soit leur taille :
un bloc de 64 Mo de zéros, compressé à ~64 Ko, coûtait 0,4 s par décodage ; 1 Gio coûterait plusieurs secondes dans
l'Explorateur).

## 2026-12-10 — PSD : CMYK, Lab, multicanal et bichromie non pris en charge
Décision : `E_NOTIMPL` à l'ouverture : `QueryCapability` ne revendique pas ces fichiers (le motif `8BPS` correspond, mais WIC ne trouve alors aucun décodeur).
Alternatives écartées : conversion naïve CMYK → RVB (couleurs fausses), bichromie affichée en gris (rendu faux).
Conséquences : à reprendre avec lcms2 (`core` `Color`, `CLAUDE.md` §13) ; Lab → sRGB peut être écrit sans lcms2.

## Licences (pour `THIRD_PARTY_NOTICES.md`, à reporter à la fusion)

- **minizip-ng** 4.1.0 (port vcpkg) — licence zlib. Liée statiquement dans `img_layers.dll`. Mention :
  « Copyright (C) Nathan Moinvaziri, https://github.com/zlib-ng/minizip-ng » + texte de la licence zlib.
- **libspng** 0.7.4 (port vcpkg) — BSD-2-Clause ; contient du code dérivé de libpng (licence libpng-2.0). Liée
  statiquement. Mentions : copyright Randy (randy408) + texte BSD-2 ; texte de la licence PNG Reference Library.
- **zlib** (port vcpkg, dépendance des deux) — licence zlib (Jean-loup Gailly, Mark Adler). Liée statiquement.
- **KImageFormats** (LGPL-2.0-or-later) : uniquement lu pour les cas limites (détourage blanc, drapeau
  « hasRealMergedData », 57 canaux, bloc de 112 octets des images 32 bits dans la section de mode de couleur) ;
  aucun code copié ; mention dans l'en-tête de `psd.cpp` et `zip_image.cpp`.
- Le générateur d'échantillons (test seulement) n'est pas distribué.

## Questions ouvertes

1. **Ressource 1053 (alpha identifiers)** : la spécification dit « 4 bytes of length, followed by 4 bytes each for every
   alpha identifier » ; KImageFormats considère que le premier identifiant = 0 signale la transparence. Non utilisé
   faute de confirmation : à vérifier sur des fichiers Photoshop réels.
2. **Contenu de `Lr16`/`Lr32`** : supposé commencer directement par le nombre de calques (même structure que la section
   « layer info » sans sa longueur). À confirmer sur un fichier Photoshop 16/32 bits réel.
3. **Versions de Krita sans `mergedimage.png`** : Krita écrit `mergedimage.png` depuis une version 2.x
   (non vérifiée ici, pas de source fiable consultée) ; les fichiers plus anciens n'ont que `preview.png` et
   sont refusés (`E_NOTIMPL`). De même, les ORA antérieurs à la version 0.0.5 de la spécification
   (qui a rendu `mergedimage.png` obligatoire) peuvent ne pas l'avoir. Faut-il composer les calques
   (PNG de `stack.xml`, mode normal seulement) pour ces fichiers ?
4. **Motifs WIC ORA/KRA** : le motif à la position 30 suppose un champ « extra » vide dans l'en-tête local de
   `mimetype` (exigé par la spécification ORA). Un fichier écrit avec un champ extra n'est pas proposé par WIC à notre
   décodeur (il reste lisible avec `wickitprobe --dll`). À vérifier sur des fichiers Krita/MyPaint/GIMP réels.
5. **PSD : Explorateur et miniature** : le fournisseur de miniatures photo de Windows appelle-t-il `GetThumbnail` de la
   frame (raccourci §7.2) ou décode-t-il toujours l'image complète ? Test manuel (`docs/MANUAL_TESTS.md`).
6. **Profil ICC gris** des PSD en niveaux de gris : non exposé (sortie BGRA). Convertir le profil gris en profil RVB
   équivalent (comme KImageFormats) ou sortir en `8bppGray` / `16bppGray` (nouveaux formats de pixels dans `core`) ?
7. **Miniatures** : seules les tailles sont vérifiées par les tests (`wickitprobe` n'écrit pas les pixels des
   miniatures) ; l'inversion R/B de la ressource 1033 n'est donc pas vérifiée au pixel près.

## Tests manuels à prévoir (pour `docs/MANUAL_TESTS.md` à la fusion)

- PSD/PSB réels (Photoshop, GIMP, Krita, Affinity, Photopea) : 8/16/32 bits, transparence, avec et sans
  « Maximize compatibility », très grands PSB ; ORA de MyPaint/Krita/GIMP ; KRA de plusieurs versions de Krita.
- Miniatures et ouverture dans Photos/Paint après installation dans le Bac à sable.
