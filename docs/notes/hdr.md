# Notes — métadonnées, réduction et miniatures intégrées

- Code : `core/src/embedded.cpp` (JPEG via WIC, orientation, rapport d'aspect), `core/src/wic_decoder.cpp` (`embeddedForSize`, `ensureMetadata`), `core/src/exif.cpp` (`rebuild`, `summarize`, `Builder`).
- Un backend peut fournir `embeddedImage(Thumbnail|Preview)`, `decodeReduced(minW, minH)` et `metadata()`.
- Orientation : si le backend l'applique, l'EXIF et le XMP annoncent 1.
- JXL : `JxlDecoderSetProgressiveDetail(kDC)` puis `JxlDecoderFlushImage` ; résultat à taille pleine (plus rapide, pas plus petit).
- JP2 : parcours des boîtes de premier niveau (256 au plus, charge utile ≤ 8 Mio) ; uuid XMP `BE7ACFCB-97A9-42E8-9C71-999491E3AFAC`, uuid EXIF « JpgTiffExif->JP2 ».
- Bogue connu hors périmètre : `web.flif.fuzz` plante dans libflif (entrée `donnees/fuzz-hdr/flif-crash-1.flif`, FLIF entrelacé 16 bits à 4 canaux), identique sur `main`.
- À tester à la main : voir la checklist du compte rendu (`docs/MANUAL_TESTS.md`).
