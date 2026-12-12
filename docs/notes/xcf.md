# Notes du décodeur XCF (GIMP) de `img_layers` (branche `feat/xcf`)

Dernière mise à jour : 2026-12-10. Travail en parallèle : ce fichier tient lieu de `PROGRESS.md` /
`DECISIONS.md` pour XCF jusqu'à la fusion (le coordinateur reporte). Compilé et testé avec le preset **`dev`
uniquement** (Debug + ASan + fuzzers) ; ni preset `release`, ni Bac à sable Windows pour l'instant.

## Avancement

| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| layers | XCF | ⏳ décodage + enregistrement OK (preset `dev`) | e2e 23 fichiers générés comparés au pixel (tolérance du manifeste), 67 refusés (18 générés + 2 troncatures par fichier + 3 bruits) ; 27 fichiers d'essai de KImageFormats ; fuzz 20 s ; registre (racine HKCU) | Composite des calques visibles. Manque : preset `release`, Bac à sable, Explorateur (manuel), fichiers GIMP réels plus variés, fuzz 1 h |

### Résultats des tests (2026-12-10, preset `dev`, `build.ps1 -Preset dev -Modules layers`)

Dernière exécution complète (`journaux/xcf-build-1.log`, 2026-12-10, preset `dev`) : 11 tests sur 12 verts ;
`layers.xcf.kimageformats` a échoué parce que le clone de référence sous `%LOCALAPPDATA%\WICKit\reference`
disparaît pendant l'exécution (fichier PNG introuvable, pas un défaut du décodeur) ; relancé à la main sur
`donnees/reference/kimageformats` : 27 fichiers, 0 échec. Détail :

- `layers.xcf.e2e` : **vert** — 23 échantillons décodés et comparés au compositeur de référence du générateur,
  67 fichiers refusés proprement (sortie 2 d'`wickitprobe`). Aucun décodeur de Windows ne lit ces fichiers.
- `layers.xcf.fuzz` : 20 s, corpus amorcé par `layers.xcf.e2e`, aucun plantage ni rapport ASan
  (~14 600 exécutions : le rendu en bandes flottantes est lent sous ASan + Debug).
- `layers.xcf.kimageformats` : 27 fichiers ; 23 sans aucun pixel au-delà de 3 niveaux ; les 4 `fruktpilot`
  à précision entière perceptuelle à 4,35 % (voir « Écarts avec KImageFormats »). Ce test échouait aussi avant
  correction parce que `tests/e2e/pngread.py` ne lisait pas les PNG à palette (4 images de référence).
- `layers.e2e`, `layers.psd/ora/kra.fuzz`, `layers.registration.e2e` (XCF compris), `core.unit`,
  `core.registration`, `formats.table`, `wickitprobe.e2e` : verts. Aucun avertissement /W4.

### Bogues corrigés le 2026-12-10

1. **Calques à décalage négatif** (`rgba_rle_tiles_v3.xcf`, pixel (0, 0) sans le calque du haut) : dans
   `forEachTile`, le début de la tuile en coordonnées du canevas (`item.x + tileX`, négatif pour la première
   colonne d'un calque décalé de −20) était converti en `uint32_t` avant `std::max` : la valeur bouclait à ~4·10⁹,
   l'intervalle devenait vide et toute la tuile était ignorée. Le découpage se fait désormais en `int64_t`.
   Ni le RLE ni la version 3 n'étaient en cause (vérifié : le fichier généré est conforme — opérations
   courtes/longues, flux par octet de pixel, pointeurs 32 bits, terminateurs à 0).
2. **Tuile tronquée hors du canevas** (`bad_short_tile.xcf`) : seules les tuiles qui recoupent le canevas sont
   lues ; la dernière tuile (non compressée, un octet manquant) est hors canevas, le fichier était donc accepté.
   `readHierarchy` vérifie maintenant, pour chaque niveau d'un calque visible ou masque, que le pointeur de la
   dernière tuile existe et, sans compression, que cette tuile tient entièrement dans le fichier (coût O(1)
   par niveau, pas de lecture de pixels). GIMP charge toutes les tuiles et devrait donc lui aussi refuser ces
   fichiers (non vérifié avec GIMP).

## Ce qui est implémenté (`modules/layers/src/xcf.cpp`)

- En-tête `gimp xcf file` (version 0) et `gimp xcf vNNN` jusqu'à la version 27 ; pointeurs 32 bits jusqu'à la
  version 10, 64 bits à partir de 11 ; tous les pointeurs bornés par la taille du flux.
- Précisions : entiers 8/16/32 bits, demi-flottant, flottant, double, linéaires ou non (normalisation des codes
  des versions 4 à 6). RVB, niveaux de gris, indexé (palette, y compris l'ancienne longueur 3n erronée).
- Tuiles 64 × 64 : non compressées, RLE (flux par octet, opérations courtes et longues), zlib. Aucune taille
  annoncée n'est crue : sortie bornée à la taille de la tuile, données compressées bornées par la tuile suivante.
- Composition en flottant, lumière linéaire, alpha droit, par bandes horizontales (mémoire bornée) ; opacité,
  visibilité, décalages, masques de calque (linéaires), groupes (pile isolée, projection stockée ignorée,
  « pass-through »), modes GIMP 2.10 (espaces de mélange et de composition, modes de composition) et modes
  hérités (≤ 2.8) avec leur formule ; le mode du calque visible le plus bas est ignoré, comme dans GIMP.
- Sorties : 8 bits → `32bppBGRA` (sRGB) ; 16/32 bits entiers → `64bppRGBA` ; demi → `64bppRGBAHalf` ;
  flottant/double → `128bppRGBAFloat` (scRGB linéaire). Profil ICC (parasite `icc-profile`) exposé s'il est RVB et
  la sortie entière ; résolution (`PROP_RESOLUTION`) ; unité utilisateur lue (longueur non crue).
- Limites : 524 288 px par côté, 100 Mpx en sortie, 65 536 calques / propriétés, 64 niveaux de groupes,
  4·10⁹ pixels composés au total.

## Fonctions non implémentées (`E_NOTIMPL` ou rendues autrement)

- `E_NOTIMPL` à l'ouverture : version > 27 ; précision inconnue ; plus de 8 bits dans les versions 7 à 11
  (versions de développement de GIMP, ordre des octets inconnu) ; compression 3 (« fractale », jamais utilisée).
- Rendus comme « Normal » : Dissolve, Color erase, Erase, Merge, Split, modes inconnus. Espace de composition LAB
  remplacé par linéaire. Effets de calque de GIMP 3 (filtres non destructifs) ignorés.
- Pas de miniature embarquée exposée ; pas de décodage réduit (XCF n'est pas listé au §7.2).
- Métadonnées EXIF/XMP (parasites) non exposées (même limite que les autres backends du module).

## Écarts avec KImageFormats

KImageFormats compose avec QPainter sur des valeurs perceptuelles 8 bits ; GIMP 2.10 (et ce décodeur) compose
les calques « Normal » et la plupart des modes en lumière linéaire. Pour `fruktpilot` (calque « yellow » à 60 %
et calque « Darken only »), les images attendues de KImageFormats pour les versions gamma et linéaire **de la même
image** diffèrent entre elles sur 4,4 % des pixels (jusqu'à 74 niveaux), alors que nos rendus des deux versions
sont identiques (écart ≤ 1) et correspondent aux références linéaires. Les quatre fichiers gamma ont donc une
limite de 5 % dans `LIMITS` (`tests/e2e/test_xcf_kimageformats.py`) au lieu de 0,5 %.

## Fichiers touchés

`modules/layers/src/xcf.cpp` (nouveau), `modules/layers/tests/make_xcf_samples.cpp` (nouveau),
`tests/e2e/test_xcf.py`, `tests/e2e/test_xcf_kimageformats.py` (nouveaux), `tests/e2e/pngread.py` (lecture des
PNG à palette, additif), `formats.toml` (XCF : `pixel_formats`, plus `implemented = false`),
`modules/layers/CMakeLists.txt`, `modules/layers/include/layers/backends.h`, `modules/layers/src/dllmain.cpp`,
`tests/e2e/test_layers_registration.py`.

## Reste à faire

- Preset `release` et Bac à sable Windows en fin de jalon (règle : `dev` seulement pendant le développement).
- Fuzz d'au moins 1 h (§14.4) : le débit sous ASan est faible, prévoir une exécution longue dédiée.
- Fichiers GIMP réels (2.8, 2.10, 3.x : groupes, masques, modes variés, très grandes images) dans
  `tests/corpus/local/` ; validation des écarts de couleur contre un export PNG de GIMP lui-même.
- Tests manuels Explorateur (miniature, volet de détails, Photos/Paint) après installation dans le Bac à sable.
- Mettre à jour `docs/notes/layers.md` (ligne XCF encore « non écrit ») et `PROGRESS.md` / `DECISIONS.md` à la fusion.
