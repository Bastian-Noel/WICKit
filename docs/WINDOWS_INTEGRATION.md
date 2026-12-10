# Intégration Windows : interfaces, performance, couleur

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 6. Interfaces Windows à implémenter

### 6.1 Codec WIC (modules `img_*`)

- `IWICBitmapDecoder` : `QueryCapability`, `Initialize`, `GetContainerFormat`,
  `GetDecoderInfo`, `GetFrameCount`, `GetFrame`, `GetThumbnail`, `GetPreview`,
  `GetColorContexts`, `GetMetadataQueryReader`, `CopyPalette`.
- `IWICBitmapFrameDecode` : `GetSize`, `GetPixelFormat`, `GetResolution`,
  `CopyPixels`, `CopyPalette`, `GetThumbnail`, `GetColorContexts`, `GetMetadataQueryReader`.
- `IWICBitmapSourceTransform` : décodage à taille réduite et rotation (**prioritaire pour les performances**).
- `IWICMetadataBlockReader` : expose les blocs EXIF/XMP bruts ; les lecteurs natifs de WIC les décodent.
- Encodeurs (`IWICBitmapEncoder`, `IWICBitmapFrameEncode`) : jalon 5, formats où c'est possible.

Formats de pixels proposés : `GUID_WICPixelFormat32bppBGRA` (par défaut),
`64bppRGBA` (10 à 16 bits), `64bppRGBAHalf` et `128bppRGBAFloat` (HDR, EXR, JXL flottant).

### 6.2 Shell (modules `video*`, et propriétés d'image si besoin)

- `IThumbnailProvider` + **`IInitializeWithStream`** (jamais `IInitializeWithFile` ;
  ne jamais désactiver l'isolation de processus).
- `IPropertyStore` + `IInitializeWithStream` + `IPropertyStoreCapabilities` :
  `PKEY_Media_Duration` (unités de 100 ns), `PKEY_Video_FrameWidth`, `PKEY_Video_FrameHeight`,
  `PKEY_Video_FrameRate` (images par 1000 s), `PKEY_Video_Compression`, `PKEY_Video_TotalBitrate`,
  `PKEY_Audio_ChannelCount`, `PKEY_Audio_SampleRate`, `PKEY_Title`.
- `IPreviewHandler` : hors périmètre initial.

### 6.3 Enregistrement (à vérifier dans la documentation Microsoft avant usage)

Par décodeur WIC :
- `HKCR\CLSID\{decoder}` : `InprocServer32` (chemin complet), `ThreadingModel=Both`,
  `FriendlyName`, `Author`, `Vendor`, `Version`, `ContainerFormat`, `FileExtensions`,
  `MimeTypes`, `SupportsAnimation`, `SupportsMultiframe`, `SupportsLossless`.
- Sous-clés `Formats` (GUID de formats de pixels) et `Patterns`
  (`Position`, `Length`, `Pattern`, `Mask`, `EndOfStream`).
- Catégorie décodeurs WIC : `HKCR\CLSID\{7ED96837-96F0-4812-B211-F13C24117ED3}\Instance\{decoder}`.
- Catégorie encodeurs WIC : `{AC757296-3522-4E11-9862-C17BE5A1767E}`.

Par extension :
- `HKCR\.ext` : `Content Type`, `PerceivedType`.
- Miniatures : `HKCR\.ext\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}` =
  CLSID du provider (pour les images WIC : le provider photo de Windows ; pour la vidéo : le nôtre).
- Propriétés : `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.ext`.
- Type : `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap` (`picture` / `video`).
- CLSID du provider photo et du gestionnaire de métadonnées photo de Windows,
  valeur `Treatment` pour l'habillage des miniatures vidéo : **à vérifier dans la doc**
  (« How to Write a WIC-Enabled CODEC », « Thumbnail Handlers »).

Règles :
- **Sauvegarder** les valeurs existantes avant d'écrire une clé d'extension, et les restaurer à la désinstallation.
- Ne jamais toucher aux extensions non cochées.
- Après installation ou désinstallation : `SHChangeNotify(SHCNE_ASSOCCHANGED, …)`.

### 6.4 Pack d'icônes (décision du 2026-12-10)

- Par extension : ProgID `OmniCodec.<ext>` avec `DefaultIcon` et `FriendlyTypeName`, ajouté à
  `OpenWithProgids` de l'extension. Noms et emplacements des valeurs **à vérifier dans la doc Microsoft** (règle 9).
- **Ne fournir l'icône que si Windows n'en affiche aucune** : test `AssocQueryStringW(ASSOCSTR_DEFAULTICON)`
  dans la session de l'utilisateur. **Ne jamais remplacer une icône existante** (Adobe pour PSD/AI,
  navigateur ou Inkscape pour SVG, lecteur vidéo associé…).
- Réversible par le même modèle de sauvegarde que les autres clés (`install.json`).
- Icônes par extension (pas selon le contenu) : une couleur par famille, nom du format en badge,
  variantes par extension (`.svgz`, `.psb`…). Champs `icon_family`, `icon_label`, `icon_variant`
  dans `formats.toml`, générées par `tools/gen_icons.py`.

---

## 7. Performance

### 7.1 Règles générales

- `Initialize` ne lit que l'en-tête ; le décodage a lieu au premier `CopyPixels`.
- Lecture directe sur l'`IStream` (lecteurs personnalisés de libheif, libjxl, LibRaw, FFmpeg) ;
  pas de copie complète du fichier sauf si la bibliothèque l'exige.
- Un seul décodage par frame, mis en cache dans l'objet, libéré au destructeur.
- Threads internes limités à 1–2 en contexte miniature (dav1d, libjxl, FFmpeg).
- Limites : 100 Mpx par défaut (configurable), limite mémoire libheif, allocateurs
  personnalisés de libjxl et dav1d branchés sur un budget par décodage.
- Vidéo : délai maximum de 1,5 s par miniature, abandon propre au-delà.

### 7.2 Raccourcis par format (à implémenter systématiquement)

| Raccourci | Formats |
|---|---|
| Miniature embarquée | HEIC, AVIF, RAW, PSD (ressource miniature), EPS (aperçu TIFF/WMF de l'en-tête), AI (miniature XMP), KRA (`preview.png`), EXR (attribut preview) |
| Décodage réduit natif | JPEG XL (DC 1/8), JPEG 2000 (niveaux de résolution), WebP (mise à l'échelle), JPEG embarqués (DCT) |
| Rendu à la taille cible | SVG, AI, EPS |
| Images clés uniquement (`AVDISCARD_NONKEY`), position ~10 %, saut des images noires | Vidéo |
| Pochette intégrée si présente | MKV, MP4, fichiers audio |
| Tuiles en parallèle | HEIC, AVIF, JPEG 2000 |

---

## 8. Couleur, HDR et métadonnées

- Profil ICC exposé via `GetColorContexts` ; profils nclx/CICP convertis en ICC (lcms2).
- Conversion sRGB optionnelle (réglage) pour les applis qui ne gèrent pas la couleur.
- **Orientation** : libheif et libjxl appliquent la rotation ; dans ce cas, annoncer
  l'orientation 1 dans les métadonnées pour éviter une double rotation.
- **EXIF dans HEIF** : sauter les 4 octets d'offset avant de transmettre le bloc.
- Sources des métadonnées : items libheif ; boîtes `Exif`/`xml ` de libjxl ;
  chunks `EXIF`/`XMP `/`ICCP` de WebPDemux ; callbacks et structure TIFF pour les RAW.
- HDR : sortie 16 bits ou flottante quand la source le permet ; pas de réduction 8 bits forcée.
- Métadonnées en lecture seule dans un premier temps.

---

## 17. Bonnes pratiques Microsoft à respecter

- Handlers basés sur `IInitializeWithStream`, isolation de processus conservée.
- `GetThumbnail(cx)` : `cx` est la taille maximale des deux dimensions ; renvoyer un `HBITMAP`
  32 bits avec `WTSAT_ARGB` si alpha, `WTSAT_RGB` sinon.
- Ne jamais bloquer longtemps : l'Explorateur attend nos réponses.
- Aucune interface utilisateur, aucun accès réseau depuis un handler.
- Tout `HRESULT` d'échec est propre (pas d'exception C++ traversant la frontière COM :
  `try/catch` à chaque point d'entrée, via WIL).
- 64 bits obligatoire pour l'Explorateur ; build 32 bits optionnel pour les vieilles applis.
