# Notes du module `img_heif` : réduction rapide (HEIC, HEIF, AVIF)

2026-12-12, branche `feat/heif-cr3`. Code : `modules/heif/src/heif.cpp` (`decodeReduced`), échantillons
`modules/heif/tests/make_heif_samples.cpp`, test `tests/e2e/test_web.py` (`check_reduced`).

## Ce que fait `IWICBitmapSourceTransform`

Le core (`WicFrame::scaledFrame`) essaie dans l'ordre :
1. la miniature intégrée (`thmb`, élément de miniature HEIC) si elle est assez grande : aucun décodage (déjà en place) ;
2. `Backend::decodeReduced` ;
3. le décodage complet puis la réduction (filtre « aire »).

`HeifBackend::decodeReduced` ne s'applique qu'aux images **en tuiles** (grilles HEIC des iPhone et appareils, grilles AVIF) :
`heif_image_handle_get_image_tiling` annonce plus d'une tuile. Chaque tuile est décodée seule
(`heif_image_handle_decode_image_tile`) puis moyennée par blocs de n × n pixels dans l'image réduite, n entier le plus grand
qui garde au moins la taille demandée (au plus 2048) ; la sortie est limitée à 8 Mpx, l'image complète en RGBA n'est jamais allouée.
Les chemins : 8 bits opaque (sommes entières), 8 bits avec alpha et 16 bits (sommes flottantes, alpha pondéré puis
remis en alpha direct, alpha prémultiplié géré). `strict_decoding` : une tuile manquante ou corrompue fait échouer le décodage
(avant, libheif remplissait la tuile en gris : un HEIC/AVIF en grille tronqué donnait une image partielle ; le test
`grid_half.*` l'a révélé).

## Ce que libheif ne permet pas (et qui n'est pas simulé)

- **Image d'un seul tenant** (cas le plus courant des AVIF) : AV1 et HEVC n'ont aucun mode de décodage à échelle réduite ;
  `decodeReduced` renvoie `E_NOTIMPL` et le core décode tout. Seule la miniature intégrée évite le décodage.
- **Même en tuiles, toutes les tuiles doivent être décodées** pour couvrir l'image : on économise de la mémoire (pas d'image
  pleine taille en RGBA, ni de copie de grille, ni de conversion pleine taille) mais **pas de temps**.

## Mesure (4096 × 3072, grille de 512 px, 12,6 Mpx ; miniature 256 px ; preset `release`, `wickitprobe --size 256`, 6 essais)

| Fichier | Par tuiles (`IWICBitmapSourceTransform`) | Décodage complet + réduction WIC |
|---|---|---|
| `big_grid.heic` (x265 → FFmpeg) | 137 à 155 ms (moyenne 144) | 99 à 120 ms + 30 à 42 ms (moyenne 146) |
| `big_grid.avif` (aom → dav1d) | 170 à 183 ms (moyenne 176) | 120 à 143 ms + 32 à 39 ms (moyenne 170) |

Donc **aucun gain de temps** (écart dans le bruit ; la mesure par tuiles passe en premier dans le processus et porte le
démarrage à froid de `heif.dll` et du plugin). Premier essai du preset `dev` (Debug + ASan) : la version par tuiles
était 2 à 3 fois plus lente (boucle flottante non optimisée) ; d'où le chemin entier pour les photos opaques.
Le gain réel est la mémoire (quelques Mo contre ≈ 100 Mo de pic pour 12 Mpx ; non mesuré). Fichiers de mesure :
`make_heif_samples <dossier> <profil.icm> --big` (outil de test, hors `ctest`).
Pistes non faites : décoder plusieurs tuiles en parallèle (le thread de l'Explorateur est seul ; libheif ne garantit pas
l'usage concurrent d'un même `heif_image_handle`).

## Tests

`heif.e2e` : `grid.heic` et `grid.avif` (512 × 384, tuiles de 128 px en damier de teintes). Décodage complet vérifié contre
la source ; `--size 128` (n = 4) : taille 128 × 96 annoncée par le transform, pixels à 40 près de la moyenne par blocs de la source ;
`--size 100` : taille 100 × 75 ; fichiers tronqués (`grid_half.*`) refusés.
