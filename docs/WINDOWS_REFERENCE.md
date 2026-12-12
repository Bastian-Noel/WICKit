# Valeurs Windows vérifiées

Règle 9 de `CLAUDE.md` : toute valeur de registre ou GUID utilisée dans le code doit figurer ici
avec sa source. Relevé du 2026-12-09 sur learn.microsoft.com.

Sources :
- [A] How to Write a WIC-Enabled CODEC — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-howtowriteacodec
- [B] IWICBitmapDecoder::QueryCapability — https://learn.microsoft.com/en-us/windows/win32/api/wincodec/nf-wincodec-iwicbitmapdecoder-querycapability
- [D] IWICBitmapSource::CopyPixels — https://learn.microsoft.com/en-us/windows/win32/api/wincodec/nf-wincodec-iwicbitmapsource-copypixels
- [E] Installing and registering a codec — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-codecinstallandreg
- [F] General registry entries — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-generalregentries
- [G] Decoder registry entries — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-decoderregentries
- [H] Integration registry entries — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-integrationregentries
- [I] Implementing IWICBitmapDecoder — https://learn.microsoft.com/en-us/windows/win32/wic/-wic-imp-iwicbitmapdecoder
- SDK : `wincodec.h` (10.0.26100.0)

## Comportement des décodeurs

| Sujet | Règle | Source |
|---|---|---|
| `QueryCapability` | Sauvegarder puis restaurer la position du flux ; vérifier que le flux est bien du format ; capacité 0 si rien n'est décodable (code de retour non précisé : on renvoie `S_OK`) | [B], [I] |
| `Initialize` | Position du flux à l'entrée et appels multiples : non précisés. On prend la position courante comme origine ; second appel → `WINCODEC_ERR_WRONGSTATE` | [I] |
| `CopyPixels` | `prc == NULL` = image entière ; le rectangle doit être contenu dans l'image ; n'écrire que `(Width*bpp+7)/8` octets par ligne | [D] |
| Capacités | `SameEncoder=0x1`, `CanDecodeAllImages=0x2`, `CanDecodeSomeImages=0x4`, `CanEnumerateMetadata=0x8`, `CanDecodeThumbnail=0x10` | SDK |
| Après (dés)enregistrement | `SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL)` | [E] |

## Clés d'un décodeur — `HKCR\CLSID\{decoder}`

Valeurs listées par [F] : `Author`, `Description`, `FriendlyName`, `Date` (mm-dd-yyyy), `Vendor`,
`ContainerFormat`, `Version`, `SpecVersion`, `MimeTypes`, `FileExtensions`, `SupportAnimation`,
`SupportChromakey`, `SupportLossless`, `SupportMultiframe` (0|1), `ArbitrationPriority` (0–10, Windows 8+),
sous-clé `Formats\{GUID de format de pixel}`.
Obligatoires selon [F] : FriendlyName, Vendor, ContainerFormat, MimeTypes, FileExtensions, Formats.

⚠️ La doc écrit `SupportAnimation` (sans « s »), alors que `CLAUDE.md` §6.3 écrit `SupportsAnimation` :
on suit la doc. Les types de valeurs (REG_SZ / REG_DWORD) ne sont pas précisés : à relever sur un codec
Windows installé (`HKCR\CLSID\{6B462062-7CBF-400D-9FDB-813DD10F2778}`, décodeur BMP) avant d'écrire `Registry`.

`InprocServer32` / `ThreadingModel` : non décrits dans [E]–[I] ; convention COM standard.

### Motifs — `Patterns\{0}`, `{1}`… [G]

`Position` (offset), `Length`, `Pattern` (octets), `Mask` (ET logique), `EndOfStream` (0|1, optionnel :
position comptée depuis la fin du flux). Les quatre premières valeurs sont obligatoires pour chaque motif.
Sens exact de `Position` avec `EndOfStream=1` : non précisé → pas de motif de fin (TGA) pour l'instant.

### Catégorie — [G]

`HKCR\CLSID\{7ED96837-96F0-4812-B211-F13C24117ED3}\Instance\{decoder}` : `CLSID = {decoder}`, `FriendlyName`.

## Intégration Shell — [H] (page de l'époque Vista)

| Entrée | Valeur |
|---|---|
| `HKCR\.ext` → `Content Type` | `image/<sous-type>` |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap` → `.ext` | `Picture` |
| `HKCR\SystemFileAssociations\.ext\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}` (IID IThumbnailProvider) | `{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}` (fournisseur standard du système) |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PhotoPropertyHandler\.ext` | `{a38b883c-1682-497e-97b0-0a3a9e801682}` (TIFF/JPEG uniquement selon [H]) |
| Aperçu / Visionneuse : `ShellEx\ContextMenuHandlers\ShellImagePreview` et `DropTarget` | `{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}` |

`PerceivedType` : non décrit dans [H] ; valeur `image` à confirmer en relevant une extension image de Windows.
Le chemin `PropertySystem\PropertyHandlers` (cité dans `CLAUDE.md` §6.3) n'apparaît pas dans [H] : à vérifier
sur le système avant usage.

## Relevé sur le système (2026-12-09, Windows 11 26300, lecture seule)

Les décodeurs intégrés de `windowscodecs.dll` (BMP…) n'ont que `InProcServer32` dans le registre : WIC les
connaît en interne. Deux décodeurs Microsoft sont enregistrés complètement, comme le serait un codec tiers :
JPEG XL `{fc6ceece-aef5-4a23-96ec-5984ffb486d9}` et Raw `{41945702-8302-44A6-9445-AC98E8AFA086}`.
**C'est le modèle suivi par WICKit.** Toutes les clés sont sous `HKLM\SOFTWARE\Classes` (vue de `HKCR`).

### `CLSID\{decoder}` (JPEG XL)

| Valeur | Type | Exemple |
|---|---|---|
| `Author`, `Description`, `FriendlyName`, `Version`, `SpecVersion`, `ColorManagementVersion` | REG_SZ | `Microsoft Corporation`, `10.0.26100.1`, `1.0.0.0` |
| `ContainerFormat` | REG_SZ | `{fec14e3f-…}` |
| `Vendor` | REG_SZ | un GUID (`{F0E749CA-EDEF-4589-A73A-EE0E626A2A2B}` pour Microsoft) |
| `FileExtensions`, `MimeTypes` | REG_SZ | liste séparée par des virgules **sans espace** : `.3FR,.ARI,.ARW` |
| `SupportAnimation`, `SupportChromaKey`, `SupportLossless`, `SupportMultiframe` | REG_DWORD | 0 ou 1 |
| `ArbitrationPriority` | REG_DWORD | `0xa` |
| `Flags` | REG_DWORD | `0x1` — non documenté : **non utilisé** |
| `Formats\{GUID de format de pixel}` | clé vide | — |
| `InprocServer32` (défaut) | REG_EXPAND_SZ chez Microsoft ; REG_SZ chez nous (chemin complet absolu) | — |
| `InprocServer32` → `ThreadingModel` | REG_SZ | `Both` |
| `Patterns\0`, `Patterns\1`… (noms **sans accolades**) | `Position`, `Length` REG_DWORD ; `Pattern`, `Mask` REG_BINARY | — |

Catégorie : `CLSID\{7ED96837-…}\Instance\{decoder}` → `CLSID` (REG_SZ), `FriendlyName` (REG_SZ). Confirmé.

### Extension (`.jxl`, enregistrée par le codec JPEG XL de Microsoft)

| Clé | Valeur | Type | Donnée |
|---|---|---|---|
| `HKLM\SOFTWARE\Classes\.jxl` | `Content Type` | REG_SZ | `image/JXL` |
| idem | `PerceivedType` | REG_SZ | `image` |
| `…\.jxl\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}` | (défaut) | REG_SZ | `{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}` |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap` | `.jxl` | REG_SZ | `picture` (minuscules) |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.jxl` | (défaut) | REG_SZ | `{a38b883c-1682-497e-97b0-0a3a9e801682}` |
| `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\PhotoPropertyHandler\.jxl` | (défaut) | REG_SZ | même CLSID (absent pour `.bmp`) |
| `HKLM\SOFTWARE\Classes\SystemFileAssociations\.jxl` | `FullDetails`, `PreviewDetails`, `InfoTip`, `ExtendedTileInfo` | REG_SZ | listes `prop:System.…` |

Le chemin `PropertySystem\PropertyHandlers` de `CLAUDE.md` §6.3 existe bien (présent pour `.jxl` et `.bmp`).
Non repris pour l'instant : `PhotoPropertyHandler` (doublon), les listes `SystemFileAssociations` (colonnes du
volet de détails, à évaluer au test manuel), `ImageOptionFlags` (non documenté).

⚠️ Windows 11 fournit déjà un décodeur JPEG XL (`windowscodecs.dll`) : à prendre en compte pour `img_web`.

## Comportement observé dans le Bac à sable (2026-12-09)

- `IWICImagingFactory::CreateDecoderFromStream` ne propose un fichier qu'aux décodeurs dont un motif
  `Patterns` correspond : un décodeur sans motif n'est jamais choisi, quelle que soit l'extension
  (`WINCODEC_ERR_COMPONENTNOTFOUND`, 0x88982F50).
- Les motifs masqués fonctionnent comme `(octets & Mask) == Pattern` : TGA et PCX reconnus avec des masques
  à zéro sur les octets variables.
- Un décodeur enregistré sous `HKLM\SOFTWARE\Classes` (valeurs ci-dessus) est vu par WIC sans redémarrage ;
  `GetDecoderInfo` renvoie alors notre `FriendlyName`.
- Après installation, les fichiers CUR, ANI, ICO, JPEG, PNG et GIF de Windows restent décodés par les
  décodeurs Windows.

## Décodeurs WebP et JPEG XL de Windows (relevé du 2026-12-10)

- Listés par WIC sur Windows 11 (`InprocServer32` = `windowscodecs.dll`) :
  `{7693E886-51C9-4070-8419-9F70738EC8FA}` « Microsoft Webp Decoder » (`.webp`) ;
  `{FC6CEECE-AEF5-4A23-96EC-5984FFB486D9}` « Microsoft JPEG XL Decoder » (`.JXL`, `ArbitrationPriority` = 10,
  `SupportAnimation` = 1, `SupportMultiframe` = 0).
- Sans l'extension du Store correspondante, `CreateDecoderFromStream` échoue avec
  `WINCODEC_ERR_COMPONENTINITIALIZEFAILURE` (0x88982F8B) : c'est le cas des deux dans le Bac à sable, et de JPEG XL
  sur la machine de développement. `IWICBitmapDecoderInfo::CreateInstance` permet de le savoir sans fichier.
- Le décodeur WebP de Windows renvoie du `24bppBGR` pour un WebP sans alpha, et un contexte couleur EXIF
  (espace 1) que l'encodeur PNG de WIC refuse ensuite à `WriteSource` (0x88982F0C) : wickitprobe ne recopie
  plus que les profils ICC.

## Entrée Paramètres › Applications (relevé du 2026-12-10, agent `cli`)

Sources : « Windows Installer Properties for the Uninstall Registry Key », « ARPNOMODIFY property »,
« ARPNOREMOVE property », « ARPSIZE property », « Configuring Add/Remove Programs with Windows Installer »
(learn.microsoft.com, msi).

- Clé : `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\<sous-clé>` (Windows Installer y met le code
  produit ; la doc ne prescrit pas le nom pour un programme sans MSI). WICKit : sous-clé `WICKit`.
- Valeurs écrites (toutes nommées dans la page « Uninstall Registry Key ») : `DisplayName`, `DisplayVersion`,
  `Publisher`, `InstallLocation`, `UninstallString` (REG_SZ) ; `EstimatedSize` (REG_DWORD, **kilo-octets** :
  ARPSIZE « estimated size of the application in kilobytes ») ; `NoModify` (REG_DWORD 1 : nom donné par la page
  ARPNOMODIFY, le **type et la donnée ne sont pas écrits dans la doc** — 1 en DWORD est la convention MSI, à
  confirmer dans le Bac à sable que le bouton « Modifier » disparaît).
- Non écrites : `NoRepair` (le nom n'apparaît pas dans les pages Microsoft consultées, seulement la propriété
  ARPNOREPAIR) ; `DisplayIcon` (non documenté dans ces pages) ; `InstallDate`, `VersionMajor`/`VersionMinor`
  (format/type non documentés) ; `ModifyPath` (l'app est portable : pas de chemin stable).
- `UninstallString` : `"C:\Program Files\WICKit\tools\wickit.exe" uninstall --all --elevate`.

## Nettoyage de disque : cache des miniatures (relevé du 2026-12-10, agent `cli`)

Source : « Creating a Disk Cleanup Handler » (learn.microsoft.com, lwef), `emptyvc.h` (SDK 10.0.26100).

- Un gestionnaire est une sous-clé de `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\VolumeCaches` ;
  sa valeur par défaut (REG_SZ) est le CLSID d'un objet `IEmptyVolumeCache` (seule valeur obligatoire).
- Relevé sur la machine de développement (Windows 11, lecture seule) : sous-clé `Thumbnail Cache`, défaut
  `{889900c3-59f3-4c2f-ae21-a409ea01e605}`, `InprocServer32` = `C:\Windows\System32\thumbcache.dll`,
  `ThreadingModel` = `Both`, valeurs `Autorun` = 3, `ReserveIDHint` = 2.
- Appel comme le gestionnaire de nettoyage : `Initialize(clé du gestionnaire, volume "C:\", …)`,
  `GetSpaceUsed`, `Purge`, `Deactivate` (le rappel `IEmptyVolumeCacheCallBack` est `_in_opt` dans `emptyvc.h`).
  `Initialize` peut renvoyer `S_FALSE` (rien à nettoyer).
- Fichiers : `%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db` (16, 32, 48, 96, 256, 768, 1280,
  1920, 2560, idx, sr, wide, wide_alternate, exif, custom_stream) ; ouverts par l'Explorateur tant qu'il tourne.
- Redémarrage de l'Explorateur : Restart Manager (`RmStartSession`, `RmRegisterResources` sur les fichiers
  verrouillés, `RmShutdown`, `RmRestart`), API documentée prévue pour ce cas.

## Pack d'icônes (relevé du 2026-12-12, agent `icons`)

Sources (learn.microsoft.com, lues le 2026-12-12) :
- « How to Assign a Custom Icon to a File Type » (`win32/shell/how-to-assign-a-custom-icon-to-a-file-type`) : sous-clé
  `DefaultIcon` de `HKCR\.ext` (association de type de fichier) ou de `HKCR\ProgID` ; sa valeur par défaut est un
  REG_SZ « chemin complet du fichier qui contient l'icône » ; `.ico`, `.exe` et `.dll` conviennent ; un chemin
  seul désigne l'icône d'un `.ico` (virgule + index seulement s'il y a plusieurs icônes) ; appeler ensuite
  `SHChangeNotify`. Exemple de la page : `.myp` `(Par défaut)` = `MyProgram.1`, `DefaultIcon` = `C:\MyDir\MyProgram.exe,2`.
- « ProgIDs » (`win32/shell/fa-progids`) : `FriendlyTypeName` (REG_SZ ou REG_EXPAND_SZ, de préférence une chaîne
  indirecte `@dll,-id` ; une chaîne simple est lue aussi), `DefaultIcon`.
- « File Types » (`win32/shell/fa-file-types`) : `OpenWithProgids` est une sous-clé de l'extension, « liste des ProgID
  alternatifs » ; le type des valeurs n'y est pas précisé (le tableau de la page dit « REG_SZ ») : **nous écrivons
  du REG_SZ vide**. Sans `SHChangeNotify` le changement peut n'être pris en compte qu'au redémarrage.
- `SHChangeNotify` (`win32/api/shlobj_core/nf-shlobj_core-shchangenotify`) : `SHCNE_ASSOCCHANGED` avec `SHCNF_IDLIST`,
  `dwItem1` et `dwItem2` à NULL ; invalide le cache des icônes et des miniatures.
- `ASSOCSTR_DEFAULTICON` (`win32/api/shlwapi/ne-shlwapi-assocstr`) : « chemin des ressources d'icône par défaut de
  l'association » (`chemin,index`). Appelée avec `AssocQueryStringW` (`win32/api/shlwapi/nf-shlwapi-assocquerystringw`)
  et `ASSOCF_INIT_IGNOREUNKNOWN` (0x400, `ne-shlwapi-assocf` ; Shlwapi.h : « dont use the "Unknown" progid, instead
  fail ») : échec pour une extension inconnue, chemin pour une extension qui a une icône. Avec `ASSOCF_NONE`, une
  extension inconnue renvoie l'icône générique de la classe `Unknown`. Et une extension dont seul le `PerceivedType`
  est posé (le nôtre : `image`) renvoie l'icône générique du type perçu, `HKCR\SystemFileAssociations\image\DefaultIcon`
  (`shell32.dll,-16823`) ; `ASSOCF_IGNOREBASECLASS` n'y change rien. Ce résultat-là ne compte donc pas comme une icône
  (comparaison avec cette valeur). Constaté dans le Bac à sable le 2026-12-12 : sans ces deux règles, toutes les
  extensions étaient écartées.
- Non documenté : `DefaultIcon` sous `HKCR\SystemFileAssociations\.ext` (aucune page lue ne le décrit) : **non utilisé**.

Choix : ProgID `WICKit.<ext>` (`DefaultIcon` = `.ico` complet, `FriendlyTypeName` = « <EXT> image »), valeur
`OpenWithProgids\WICKit.<ext>` et, seulement si l'extension n'a aucune valeur par défaut, `HKCR\.ext` = ce ProgID.

## Remplacement d'icône et menu contextuel « Convertir » (2026-12-12)

Pages lues le 2026-12-12 (learn.microsoft.com/en-us/windows/win32/shell/) :

- `how-to-assign-a-custom-icon-to-a-file-type` : `DefaultIcon` (REG_SZ, `"chemin,index"`) se crée sous `HKCR\.extension`
  **ou** sous `HKCR\<ProgID>` ; la page ne dit pas lequel l'emporte si les deux existent ; elle demande `SHChangeNotify`
  pour rafraîchir le cache d'icônes. Choix : on réécrit la valeur qui fournit déjà l'icône (celle du ProgID effectif en
  premier, sinon celle de l'extension), jamais l'association.
- `fa-file-types` : `HKCR` « est destiné à être lu, pas écrit » (on écrit `HKLM\SOFTWARE\Classes`) ;
  `SHChangeNotify(SHCNE_ASSOCCHANGED)` après un changement d'association. La page ne mentionne pas `UserChoice` : sa
  protection par hachage n'est pas documentée par Microsoft, donc **on ne l'écrit jamais**, on lit seulement
  `...\Explorer\FileExts\<ext>\UserChoice\ProgId` pour savoir quel ProgID est utilisé.
- `fa-verbs` et `context-menu-handlers` : verbes statiques = sous-clé `shell\<verbe>\command` sous le ProgID ;
  `%1` = nom du fichier ; `MultiSelectModel` (`Single`, `Document`, `Player`), limite de **15 éléments** en modèle
  `Document` (au-delà le verbe n'apparaît pas) ; `MUIVerb` documenté pour les menus en cascade (REG_SZ affiché comme nom).
- **Non confirmé par ces pages** : `HKCR\SystemFileAssociations\.ext\shell\<verbe>` (emplacement par extension,
  utilisé par Windows lui-même, à contrôler en test manuel), la valeur `Icon` d'un verbe, et le fait que Windows 11
  range les verbes statiques sous « Afficher plus d'options » (page non trouvée). Ces trois points sont écrits dans
  `docs/MANUAL_TESTS.md` comme à observer.

## Entrée « Ouvrir avec » (2026-12-12)

Pages lues le 2026-12-12 (learn.microsoft.com/en-us/windows/win32/shell/) ; détail et choix dans `WINDOWS_INTEGRATION.md` §6.7.

- `how-to-include-an-application-on-the-open-with-dialog-box` : `HKCR\.ext\OpenWithProgids`, valeur nommée d'après le
  ProgID, type REG_NONE ou REG_SZ, donnée = chaîne vide ; méthode « préférée » à `OpenWithList`. Exemple de la page :
  `HKCR\.xml\OpenWithProgids` contient `InfoPath.Document.3` et `VisualStudio.xml.10.0` (REG_SZ).
- `fa-file-types` : les valeurs de `OpenWithProgids` « apparaissent dans le menu Ouvrir avec » ; `shell\open\command` sous
  le ProgID. `app-registration` : `Applications\<exe>` (`SupportedTypes`, `FriendlyAppName`, `DefaultIcon` REG_EXPAND_SZ) est une
  autre voie, non nécessaire avec `OpenWithProgids`. `fa-progids` : `DefaultIcon` = nom complet + indice ; `FriendlyTypeName` =
  chaîne indirecte (non écrit).
- **Non documenté par Microsoft** : `ImageView_Fullscreen` de `PhotoViewer.dll` (commande de la Visionneuse de photos
  lancée par `rundll32.exe`, relevée sur la machine) ; la place exacte de l'entrée dans le menu de Windows 11 ; la définition
  de `%1` (les exemples le mettent entre guillemets).

## Propriétés d'image et rotation (2026-12-12)

Pages lues le 2026-12-12 (learn.microsoft.com/en-us/windows/win32/) :

- `properties/building-property-handlers-property-lists` : une liste de propriétés est une chaîne `prop:` suivie de noms
  canoniques séparés par `;`, chacun pouvant être précédé de `*` (« ne pas afficher dans le volet d'aperçu si la valeur
  n'est pas définie » ; seul drapeau défini). Valeurs : `FullDetails` (onglet Détails), `PreviewDetails` (volet d'aperçu),
  `PreviewTitle`, `TileInfo`, `ExtendedTileInfo`, `InfoTip`, `QuickTip`. Elles se stockent « par le système d'association
  de fichiers du Shell sous `HKEY_CLASSES_ROOT` », sur l'extension ou sur un ProgID ; l'exemple de la page utilise un ProgID.
  **Non documenté** : l'ordre exact de recherche, et `SystemFileAssociations` (n'apparaît que dans la page suivante pour
  `ShellEx`). Choix : on écrit sous `SystemFileAssociations\<ext>`, **comme Microsoft pour JPEG XL** (relevé ci-dessous :
  `FullDetails`, `PreviewDetails`, `InfoTip`, `ExtendedTileInfo`, `ImageOptionFlags`, `SetDefaultsFor`) ; `ImageOptionFlags` et
  `SetDefaultsFor` (non documentés) ne sont pas repris.
- `wic/-wic-integrationregentries` : pour Explorateur et Galerie de photos, un codec doit fournir `IThumbnailProvider` et
  `IPropertyStore` ; le système fournit des implémentations par défaut ; **le gestionnaire de propriétés par défaut
  fonctionne pour tout format WIC à conteneur TIFF ou JPEG** (autre conteneur : écrire son propre `IPropertyStore`) ;
  `ContainerAssociations` = GUID TIFF indique que le conteneur utilise les chemins de métadonnées TIFF ; le gestionnaire
  garde synchronisées les propriétés équivalentes de plusieurs formats de métadonnées. Rien sur « Faire pivoter », une
  orientation ou un encodeur.
- `properties/props-system-photo-orientation` : `System.Photo.Orientation`, `{14B81DA1-0135-4D31-96D9-6CBFC9671A99}, 274`,
  UInt16, valeur Exif stockée ; permet d'orienter l'image « sans ré-orienter les pixels ni la ré-enregistrer, ce qui
  perdrait en fidélité ». Valeurs : 1 normal, 2 miroir horizontal, 3 rotation 180°, 4 miroir vertical, 5 transposition,
  6 « Rotate270 », 7 transversale, 8 « Rotate90 » (noms de Microsoft : ils désignent la transformation à appliquer aux
  données pour retrouver l'image, d'où 6 = quart de tour horaire à l'affichage ; la page ne le précise pas, on s'appuie sur
  la définition Exif de l'étiquette 274 : 6 = ligne 0 à droite, colonne 0 en haut).
- `shell/fa-file-types`, `shell/fa-perceivedtypes` : rien sur les listes de propriétés ni sur « Faire pivoter ».
- `wic/photo-metadata-policies` : page vide (une phrase). Pages introuvables (404) : `wic/-wic-codec-fastmetadataencoder`,
  `wic/-wic-codec-metadataencoder`. **Aucune page trouvée** sur le fonctionnement de la commande « Faire pivoter » de
  l'Explorateur : ce qu'elle exige d'un codec n'est pas documenté.

Relevé sur la machine (lecture seule) : `PropertySystem\PropertyHandlers\<ext>` = le gestionnaire photo pour `.arw`, `.cr2`,
`.dds`, `.heic`, `.avif`, `.jxl`, `.bmp`, `.ico`, `.webp` ; `SystemFileAssociations\.jxl` et `.arw` portent des listes
`FullDetails`/`PreviewDetails`/`InfoTip`/`ExtendedTileInfo` (celle de `.jxl`, générique image : dimensions, résolution,
profondeur, appareil, exposition…, est celle que nous reprenons) ; `SystemFileAssociations\image` n'en porte pas (`Treatment`,
`TypeOverlay` seulement).
