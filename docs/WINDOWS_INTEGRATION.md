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

**État (2026-12-12) : réalisé.** Valeurs relevées dans la documentation Microsoft : `docs/WINDOWS_REFERENCE.md`, « Pack d'icônes ».

- **Logos** : fournis par l'utilisateur (PNG RGBA dans `assets/icons/source/`, provenance dans `THIRD_PARTY_NOTICES.md`).
  `tools/make-icons.py` produit un `.ico` par logo (`assets/icons/ico/<logo>.ico`, images 16, 20, 24, 32, 40, 48, 64
  et 256 px, logo recadré et centré sur un carré transparent sans déformation, netteté retouchée en 16 à 48 px) ;
  les `.ico` sont versionnés, la compilation n'a pas besoin de Python. jpeg et png n'ont pas d'icône (Windows
  les gère). Remplace l'idée d'icônes générées (`gen_icons.py`, abandonnée ; `tools/make-icons.py` convertit les logos).
- **Correspondance** : champ `icon` de chaque format de `formats.toml` (la famille : tous les RAW → `raw`, `.hif` →
  `heic`, `.svgz` → `svg`, `.jpf/.jpx/.j2k…` → `jp2`, `.rgbe/.pic` → `hdr`, `.pnm` → `ppm`), `icon_overrides`
  pour une extension qui a son propre logo (`.psb`). Les formats vidéo n'ont pas d'icône. Les `.ico` sont livrés dans
  le dossier `icons\` du paquet et du runtime (choix motivé dans `docs/DECISIONS.md`).
- **Enregistrement** (option explicite : `install --icons`, retrait `uninstall --icons`), par extension installée :
  - `HKCR\WICKit.<ext>` (clé à nous, supprimée en entier) : `(Par défaut)` et `FriendlyTypeName` = « <EXT> image » ;
    `DefaultIcon` = chemin complet du `.ico` ;
  - `HKCR\.<ext>\OpenWithProgids` : valeur `WICKit.<ext>` (sauvegardée puis restaurée) ;
  - `HKCR\.<ext>` `(Par défaut)` = `WICKit.<ext>` (sauvegardé puis restauré, comme les autres valeurs d'extension :
    la restauration n'a lieu que si la valeur n'a pas changé entre-temps). C'est cette valeur qui donne l'icône.
  - puis `SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL)`.
- **Jamais remplacer une icône existante** : l'icône n'est fournie que si `AssocQueryStringW(ASSOCSTR_DEFAULTICON)`
  échoue pour l'extension **et** que l'extension n'a aucune valeur par défaut (aucun programme associé). Dans une
  racine de test (`--test-root`), la même recherche est faite à la main dans la racine de test (extension →
  ProgID → `DefaultIcon`). Les extensions écartées sont listées dans `icons.skipped` du résultat (`has_icon` :
  Windows affiche déjà une icône, par exemple Adobe pour PSD/AI ou un navigateur pour SVG ; `associated` :
  associée à un programme sans icône, laissée telle quelle). Une extension qui a déjà notre icône la garde
  sans nouvelle question (si un programme s'installe ensuite, sa valeur par défaut gagne et la restauration la laisse).
- **Réversible** : `install.json` (`icons` : dossier, extensions, ProgID ; sauvegardes et clés créées sous le
  propriétaire `@icons`). `uninstall` (tous les modules) et `uninstall --all` retirent aussi les icônes ;
  `install`, `uninstall --modules` et `runtime install` remettent le pack à jour (extensions ajoutées ou retirées,
  chemin des `.ico` suivant le runtime).
- **Application** : logo de chaque format sur les cartes de la page Formats (PNG embarqués), réglage
  « Icônes pour les fichiers » dans la page « Icônes et aperçu » (`install --icons [--replace-icons[=none]] [--icons-exclude=…]` /
  `uninstall --icons`). L'icône ne s'affiche que là où Windows n'a pas de miniature (vues Détails et Liste, petites icônes) :
  elle ne remplace jamais une miniature.
- **Extensions écartées (2026-12-12)** : `--icons-exclude=.pcx,.tga` retire ces extensions du pack ; liste dans
  `install.json` (`icons.excluded`), reprise à chaque mise à jour du pack.
- **Remplacer une icône existante (option, 2026-12-12)** : `install --icons --replace-icons[=all|none|.psd,.ai]`
  (sans valeur : toutes les extensions ; `none` : on arrête ; sans l'option, le choix précédent reste, au départ rien).
  Windows donne l'icône d'une extension par la valeur `DefaultIcon` du ProgID effectif (choix de l'utilisateur dans
  `UserChoice`, sinon valeur par défaut de l'extension, `CurVer` suivi), à défaut `<ext>\DefaultIcon`. Pour ne changer
  **que l'icône**, on réécrit cette valeur `DefaultIcon` (sauvegarde exacte puis restauration, comme une valeur
  d'extension, propriétaire `@icons-replace` dans `install.json` : `icons.replaced`, `icons.replace`). On n'écrit
  jamais `UserChoice` ni l'association : le programme qui ouvre les fichiers reste le même.
  Limites : (1) l'icône est partagée par toutes les extensions du même ProgID ; (2) une icône définie dans
  `HKCU\Software\Classes` (par utilisateur) l'emporte sur `HKLM` : l'extension est écartée (`per_user`) ; (3) un programme
  dont l'icône vient de son paquet ou de son exécutable sans valeur `DefaultIcon` modifiable est écarté
  (`no_icon_key`) ; (4) si le programme se met à jour et réécrit son `DefaultIcon`, notre icône disparaît et la
  restauration laisse la valeur du programme (avertissement `value_changed`) ; (5) une extension « associée sans
  icône » (`associated`) n'est pas concernée. Application : choix « Remplacer aussi l'icône des applications » (page « Icônes et aperçu »)
  avec avertissement et liste des extensions remplacées.

### 6.5 Menu contextuel « Convertir en PNG / JPEG » et commande `convert` (2026-12-12)

- **Commande** : `wickit convert <fichier...> --to png|jpeg [--out dossier] [--quality 1-100] [--json]`
  (`docs/CLI_JSON.md`). Décodage par WIC (donc par nos décodeurs une fois enregistrés), encodage par les encodeurs
  PNG et JPEG de Windows, première image seulement. 8 bits : convertisseur WIC ; 16 bits entiers : arrondi
  `(v×255+32767)/65535` ; HDR (half, float, point fixe, scRGB linéaire) : courbe sRGB puis écrêtage à 1,0 (pas de
  compression de tons). Alpha conservé en PNG, composé sur blanc en JPEG. Profil ICC conservé (PNG `iCCP`, JPEG APP2) pour
  les sources entières ; non conservé pour le HDR linéaire (les pixels sont réécrits en sRGB). Métadonnées : JPEG vers
  JPEG, blocs Exif/XMP/IPTC recopiés ; autre source vers JPEG, arbre TIFF de nos décodeurs (`/ifd/...`) recopié vers
  `/app1/ifd/...` ; **PNG : pas d'Exif** (l'encodeur de Windows ne l'accepte pas), seulement l'ICC. L'orientation Exif est
  appliquée aux pixels (étiquette remise à 1). Jamais d'écrasement : `nom.png`, `nom (2).png`… créé en exclusivité.
- **Verbes** : par extension de nos modules, `HKCR\SystemFileAssociations\<ext>\shell\WICKit.ConvertPng` et
  `...ConvertJpeg` (`MUIVerb`, `Icon`, `command` = `"<runtime>\tools\wickitconvert.exe" --to png "%1"`). `wickitconvert.exe`
  est un petit exécutable sans console (sinon une fenêtre apparaîtrait pour chaque fichier) ; il ne montre un message
  que si un fichier échoue. Option explicite : `install --context-menu` / `uninstall --context-menu`, état
  `install.json` `menu`, `status.context_menu`. Clés à nous supprimées en entier ; `SystemFileAssociations\<ext>` et
  `shell` créés pour nous sont enregistrés et retirés quand ils sont vides. Suit les modules (comme les icônes) et le
  runtime.
- **Limites** : sélection multiple en modèle `Document` : au plus 15 fichiers à la fois (documenté par Microsoft) ;
  l'emplacement `SystemFileAssociations\<ext>\shell` et le placement sous Windows 11 (« Afficher plus d'options »)
  restent à observer (`docs/WINDOWS_REFERENCE.md`, `docs/MANUAL_TESTS.md`).

### 6.6 Colonnes et propriétés dans l'Explorateur, rotation (2026-12-12)

- **Propriétés** : on n'écrit **pas** de gestionnaire de propriétés (`IPropertyStore`). Le gestionnaire photo de Windows
  (`{a38b883c-1682-497e-97b0-0a3a9e801682}`, déjà inscrit sous `PropertySystem\PropertyHandlers\<ext>`) lit le fichier
  par WIC : dimensions, largeur, hauteur, profondeur et résolution viennent du cadre du décodeur, la marque, l'appareil,
  l'objectif, la date de prise de vue, l'exposition, l'ISO et la focale viennent des métadonnées de la trame
  (`IWICMetadataBlockReader`, chemins TIFF grâce à `ContainerAssociations`, voir §6.3). Microsoft décrit ce gestionnaire
  par défaut comme fonctionnant pour tout format WIC à conteneur TIFF ou JPEG (`wic/-wic-integrationregentries`). Un
  second gestionnaire ferait double emploi et ajouterait du code qui analyse des fichiers non fiables dans l'Explorateur.
- **Ce qui manquait** : les listes de propriétés par extension. Elles sont maintenant écrites avec les formats d'image
  (pas les vidéos) : `HKCR\SystemFileAssociations\<ext>` valeurs `FullDetails` (onglet Détails), `PreviewDetails` (volet
  d'aperçu), `InfoTip` (info-bulle) et `ExtendedTileInfo` (vue Mosaïques), reprises mot pour mot de celles que Microsoft
  inscrit pour JPEG XL (relevé, `docs/WINDOWS_REFERENCE.md`). Ce sont des valeurs d'extension ordinaires : sauvegardées avant
  écriture, restaurées à la désinstallation (une liste d'un autre programme est rendue telle quelle). Pas d'option
  séparée : elles suivent les formats, comme le gestionnaire photo (`docs/DECISIONS.md`).
- **Recherche Windows** : l'indexation des propriétés passe par le même gestionnaire (via le filtre de propriétés du
  gestionnaire d'indexation) ; rien de spécifique à écrire. À confirmer en test manuel (`docs/MANUAL_TESTS.md`).
- **Contrôle** : `wickit props <fichier>` lit les propriétés par le système de propriétés du Shell ; le Bac à sable
  vérifie un `.tga` d'exemple (dimensions, profondeur) et la liste enregistrée.
- **Rotation** : Microsoft ne documente pas ce que fait la commande « Faire pivoter » de l'Explorateur (elle écrit
  vraisemblablement l'orientation par le gestionnaire de propriétés ou un encodeur WIC : non vérifié, voir
  `docs/WINDOWS_REFERENCE.md`) ; nos formats n'ont pas d'encodeur WIC. On ne simule donc rien : `wickit rotate` (CLI, `docs/CLI_JSON.md`) change seulement la valeur d'orientation des fichiers à
  structure TIFF classique (NEF, ARW, DNG, PEF, SRW, 3FR, TIFF…), jamais les pixels, par copie temporaire vérifiée puis
  `ReplaceFileW`. Refusé, sans toucher au fichier : JPEG XL (l'orientation est dans l'en-tête binaire du flux de
  code), HEIF et CR3 (boîtes ISO BMFF : ajouter `irot` déplace des offsets), RAF, CRW, ORF, RW2 (structure propre), et tout
  fichier sans entrée d'orientation (en ajouter une déplace des données). Pas de verbe de menu contextuel pour l'instant.

### 6.7 Entrée « Ouvrir avec » et lancement de la Visionneuse de photos Windows (2026-12-12)

**Constat.** L'app Photos de Windows 11 n'ouvre pas nos formats (sa liste d'extensions est figée par Microsoft) ; l'ancienne
Visionneuse de photos Windows les ouvre par WIC. L'entrée « Ouvrir avec » de WICKit envoie donc le fichier à cette visionneuse.

- **Clés écrites** (mode Installer seulement, option `install --open-with`, retrait `uninstall --open-with`, activée par
  défaut à chaque `install` en mode Installer tant que l'utilisateur ne l'a pas retirée) :
  - `HKCR\WICKit.Image` (clé à nous, supprimée en entier) : `(Par défaut)` = « Image (WICKit) » ;
    `shell\open\command` = `"<…>\WICKit.exe" "%1"` (pas de `DefaultIcon`, inutile : voir « Icône » plus bas) ;
  - `HKCR\.<ext>\OpenWithProgids` : valeur `WICKit.Image` (REG_SZ vide), pour chaque extension **d'image** activée
    (formats `picture` de `formats.toml`, pas les vidéos). Valeur sauvegardée avant écriture et retirée à la désinstallation
    comme toute valeur d'extension (si un autre programme l'a modifiée entre-temps, elle est laissée et signalée) ; les
    clés `OpenWithProgids` créées par nous sont supprimées quand elles sont vides ;
  - puis `SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL)`.
- **Jamais** : `HKCR\.<ext>` (Par défaut) n'est pas écrit par cette entrée, `UserChoice` n'est ni lu pour écrire ni écrit :
  le programme par défaut ne change pas. (Le pack d'icônes §6.4, lui, peut donner une valeur par défaut à une extension
  que personne n'ouvre : c'est une option distincte.)
- **Pourquoi `OpenWithProgids` et pas `Applications\WICKit.exe\SupportedTypes`** — relevé dans la documentation Microsoft :
  - « How to Include an Application on the Open With Dialog Box »
    (<https://learn.microsoft.com/en-us/windows/win32/shell/how-to-include-an-application-on-the-open-with-dialog-box>) :
    ajouter son ProgID comme **nom de valeur** sous `HKCR\.ext\OpenWithProgids` (type REG_NONE ou REG_SZ, donnée = chaîne
    vide) ; cette méthode « est préférée » à `OpenWithList` (réservée aux anciens programmes).
  - « File Types and File Associations » (`fa-file-types`, <https://learn.microsoft.com/en-us/windows/win32/shell/fa-file-types>) :
    les entrées de `OpenWithProgids` apparaissent dans le menu « Ouvrir avec » ; un programme qui n'est pas le programme par
    défaut s'y ajoute par cette valeur ; `shell\open\command` du ProgID ; `HKEY_CLASSES_ROOT` est une vue fusionnée
    (une clé par utilisateur va dans `HKCU\Software\Classes`) ; appeler `SHChangeNotify(SHCNE_ASSOCCHANGED)` après un
    changement d'association.
  - « Application Registration » (`app-registration`, <https://learn.microsoft.com/en-us/windows/win32/shell/app-registration>) :
    `Applications\<exe>\SupportedTypes` sert à lister le programme dans le sous-menu « Ouvrir avec » pour des types que
    le programme déclare ; elle n'est pas nécessaire en plus de `OpenWithProgids`, et ajouterait une seconde entrée
    à nettoyer. Non écrite.
  - « Programmatic Identifiers » (`fa-progids`) : `DefaultIcon` (non écrit, voir plus haut) = nom de fichier complet avec indice
    de ressource. `FriendlyTypeName`, que Microsoft demande sous forme de chaîne indirecte (`@fichier,-id`), n'est pas écrit : WICKit n'a pas de
    ressource de chaîne ; la valeur `(Par défaut)`, dépréciée mais lue, porte le libellé. Le nom affiché dans « Ouvrir avec »
    est la description du fichier de l'exe (`FileDescription`), repli documenté de `FriendlyAppName`.
  - Le sens de `%1` n'est pas défini en toutes lettres par ces pages ; les exemples de Microsoft le mettent entre guillemets
    (`"%SystemRoot%\system32\NOTEPAD.EXE" "%1"`), ce que nous faisons.
- **Icône** (observé dans le Bac à sable le 2026-12-12) : dès qu'un ProgID de `OpenWithProgids` a une commande `open`, `AssocQueryStringW(ASSOCSTR_DEFAULTICON)`
  répond avec l'icône de son exe (`WICKit.exe`) ou une icône générique, **même pour `.png` et `.jpg`** dont le programme a sa propre icône
  (réponse de cette fonction seulement : l'icône réellement dessinée par l'Explorateur n'a pas été observée, voir `docs/MANUAL_TESTS.md`).
  Pour que le pack d'icônes §6.4 ne s'y trompe pas, `icons::decide` ignore une icône qui est celle de l'app installée (`isOwnAppIcon`) et
  cherche aussi à la main le `DefaultIcon` du programme (`iconSource`) : une icône d'un autre programme reste respectée comme avant.
  **À vérifier à l'écran** : que l'icône d'un `.png` ou `.jpg` ne change pas une fois « Ouvrir avec » enregistré.
- **Mode Portable : rien.** Le chemin de l'exe n'est pas stable (déplacé, supprimé) : `install --open-with` est refusé
  (`open_with_portable`), un `install` normal n'écrit rien, et `status.open_with.available` est faux.
- **Réversible** : `install.json` clé `openWith` (exe, extensions, clé du ProgID ; sauvegardes et clés créées sous le
  propriétaire `@openwith`) ; `openWithOff` mémorise que l'utilisateur l'a retiré (pas réactivé par un `install` ou une
  mise à jour). `uninstall` (dernier module), `uninstall --all` et `uninstall --open-with` retirent tout ; `install`,
  `uninstall --modules` et `runtime install` mettent la liste à jour (extensions ajoutées ou retirées, chemin de l'app).
  `status.open_with` : `enabled`, `available`, `turned_off`, `extensions`, `exe` ; `doctor` signale la clé absente.
- **Lancement** : `WICKit.exe "<fichier>"` (premier argument qui n'est pas une option) n'initialise **pas** WinUI :
  `Program.Main` (`DISABLE_XAML_GENERATED_MAIN`) appelle `PhotoViewerLauncher` (`WICKit.Core`), qui démarre
  `%SystemRoot%\System32\rundll32.exe "%ProgramFiles%\Windows Photo Viewer\PhotoViewer.dll", ImageView_Fullscreen <chemin complet>`
  (`ProcessStartInfo`, `UseShellExecute = false`, sans shell, chemin absolu même si Explorer en donne un relatif) puis quitte.
  Le chemin suit sans guillemets : rundll32 passe le reste de la ligne tel quel et la visionneuse prend tout le reste (vérifié avec un
  dossier et un fichier contenant des espaces). Si la visionneuse est absente ou ne démarre pas, une fenêtre simple propose
  d'ouvrir le dossier du fichier (`explorer.exe /select,…`). Ce point d'entrée est isolé dans `Program.Main` et
  `PhotoViewerLauncher` pour être remplacé plus tard par une visionneuse WICKit. `ImageView_Fullscreen` n'est pas documenté par
  Microsoft : c'est la commande que Windows inscrit lui-même pour la Visionneuse de photos (relevé local).
- **Limites** : l'entrée n'existe que pour les extensions activées dans WICKit ; la visionneuse ancienne ne montre qu'une image
  (pas de défilement dans le dossier pour les formats qu'elle ne connaît pas) ; sous Windows 11, « Ouvrir avec » est dans
  le menu complet (« Afficher d'autres options ») ; Windows peut masquer ou classer l'entrée selon l'historique d'usage de
  l'utilisateur. L'apparence réelle dans l'Explorateur reste à observer (`docs/MANUAL_TESTS.md`).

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
