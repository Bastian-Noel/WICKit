# Module `img_vector` — notes des branches `module/vector` et `feat/vector2`

Dernière mise à jour : 2026-12-11. SVG/SVGZ (fusionné dans `main` le 2026-12-10) ; **EPS** (Ghostscript hors
processus, `vector_worker.exe`) et **AI** (PDFium ; AI PostScript par Ghostscript) sur `feat/vector2`
(section « EPS et AI » plus bas).

## Avancement

| Élément | État | Tests | Remarques |
|---|---|---|---|
| Port overlay `ports/resvg` (resvg 0.51.0, API C, bibliothèque statique) | ✅ fait | builds `dev` et `release` | SHA-512 de l'archive vérifié ; correctif `0001-no-external-image-files.patch` |
| `img_vector.dll` : décodeur WIC SVG/SVGZ + `DllRegisterServer`/`DllUnregisterServer` | ⏳ décodage + enregistrement (racine de test) OK | `vector.unit`, `vector.e2e`, `vector.svg.fuzz`, `vector.registration.e2e` | Manque : Bac à sable, Explorateur (manuel), fuzz 1 h, rendu à la taille cible (§7.2) |
| `formats.toml` : motifs SVG, EPS/AI `implemented = false` | ✅ fait | `formats.table`, `vector.registration.e2e` | — |
| EPS (worker Ghostscript), AI (PDFium) | ⏳ décodage OK (`feat/vector2`) | `vector.ps.unit`, `vector.ps.e2e`, `vector.eps.fuzz`, `vector.ai.fuzz`, `vector.ps_parsers.fuzz` | Voir « EPS et AI ». Manque : Bac à sable, Explorateur (manuel), fuzz 1 h |

### Résultats des tests

Voir la section « Résultats » en fin de fichier (chiffres des derniers builds `dev` et `release`).

## Fonctionnement du décodeur SVG

- `open()` (appelé par `QueryCapability` et `Initialize`) :
  1. lit au plus 64 Kio d'en-tête ; si gzip (`1F 8B`), en décompresse au plus 64 Kio ;
  2. vérifie que le **premier élément** est `<svg>` (tout préfixe d'espace de noms accepté), après BOM UTF-8,
     déclaration XML, instructions de traitement, commentaires et DOCTYPE (sous-ensemble interne compris) ;
     sinon `WINCODEC_ERR_UNKNOWNIMAGEFORMAT` : un XML ou un gzip qui n'est pas un SVG est refusé sans analyse ;
  3. lit tout le fichier (≤ 64 Mio), décompresse le SVGZ avec zlib (≤ 64 Mio de texte : bombe gzip refusée) ;
  4. refuse une imbrication d'éléments > 256 (pré-analyse linéaire ; resvg est récursif) ;
  5. analyse le document avec resvg sur un **thread dédié à pile de 16 Mio** (réservation), garde l'arbre ;
  6. taille : `resvg_get_image_size` (width/height, sinon viewBox, sinon 100×100), arrondie au supérieur ;
     si le grand côté dépasse **4096 px**, réduction proportionnelle (au moins 1 px par côté) — toujours bien
     en dessous de la limite de 100 Mpx de `core`.
- `decodeFrame()` : rendu par `resvg_render` (même thread dédié) en RGBA prémultiplié, puis conversion en
  **BGRA non prémultiplié** (`GUID_WICPixelFormat32bppBGRA` est en alpha droit). `hasAlpha = true` (fond transparent).
- Une seule image, 96 dpi, pas de profil ICC, pas de métadonnées.
- Le document est donc analysé deux fois par ouverture WIC (QueryCapability puis Initialize) : l'interface
  `Backend` n'a que `open()`. Coût mesuré faible (quelques ms pour les échantillons) ; à revoir si gênant.

### Ressources externes (CLAUDE.md §9)

- usvg ne fait **jamais** d'accès réseau et ignore les `<use>` vers un autre document ; mais son résolveur
  d'`<image href>` par défaut **lit les fichiers** (chemin absolu, relatif au dossier courant du processus
  hôte, ou UNC → accès SMB). L'API C ne permet pas de le changer : le port applique un correctif de 6 lignes
  à `crates/c-api/lib.rs` (`resolve_string` renvoie `None`) ; seules les URL `data:` sont décodées
  (PNG, JPEG, GIF, WebP, SVG imbriqué). Aucun `resources_dir` n'est défini.
- Vérifié par `vector.e2e` : `<image>` vers un PNG existant (relatif, absolu, `file:///`), `<image>`/`<use>`
  vers `http://127.0.0.1:<port>`, `@import url(http://…)` et `<feImage>` : rien n'est dessiné et aucune
  connexion n'arrive au serveur local ; contrôle positif : le même PNG en URL `data:` est dessiné.

### Polices

- Décision : polices chargées **seulement si le document contient un élément texte** (recherche de `<text`
  ou `:text`), **une fois par processus** (options partagées, `std::call_once`), depuis
  `%WINDIR%\Fonts` uniquement (`GetSystemWindowsDirectoryW`), fichiers `.ttf/.otf/.ttc/.otc`, au plus 4096 fichiers,
  **mappés en mémoire** (fonction `memmap-fonts` de resvg : seules les tables lues sont chargées).
  Jamais le dossier de polices de l'utilisateur, jamais une police désignée par le document (pas de `@font-face`
  dans resvg). Familles génériques : valeurs par défaut de fontdb (Times New Roman, Arial, Courier New…).
- Coût mesuré : premier SVG avec texte ~400 ms (build Debug + ASan), suivants sans surcoût.
- Conséquence : les fichiers de polices restent mappés tant que la DLL est chargée (libérés à son
  déchargement, destructeur statique). Les polices installées par l'utilisateur seul ne sont pas utilisées.

### Délai de rendu (Explorateur)

resvg n'offre ni annulation ni délai. Les limites (64 Mio, 4096 px, imbrication 256, limites internes d'usvg :
profondeur 1024, nombre d'éléments) bornent le coût mais un SVG pathologique (filtres de flou géants, milliers
de motifs) peut prendre plusieurs secondes. Les miniatures de l'Explorateur tournent hors du processus
Explorateur (dllhost/isolation) : un rendu lent ne fige pas l'Explorateur, mais occupe un cœur.
Piste : rendu dans `vector_worker.exe` avec délai et arrêt forcé (prévu pour EPS), si un cas réel le justifie.

### Panique Rust

Une panique dans resvg (bogue) traverse une fonction `extern "C"` : Rust ≥ 1.81 **arrête le processus**
(abort). Le fuzzing (20 s par build, ASan) n'en a pas trouvé ; à suivre avec le fuzzing long.

## EPS et AI (`feat/vector2`)

### Fichiers

- `src/eps.cpp` (EPS et logique PostScript partagée avec l'AI PostScript), `src/ps_parse.cpp` (en-tête DOS EPS,
  commentaires DSC, aperçu EPSI, miniature XMP ; tout sur des tampons bornés, fuzzé directement), `src/ai.cpp`
  (PDFium), `src/wic_image.cpp` (aperçus TIFF/JPEG par les décodeurs de Windows), `src/worker_client.cpp` +
  `worker/vector_worker.cpp` (protocole : `include/vector/worker_protocol.h`).
- `core/external_tools` : recherche de Ghostscript ; `formats.toml` `requires_external` (lu par
  `registration.cpp`, `check_formats.py`, `gen_formats_header.py`, `omnicodec`).
- Port overlay `ports/pdfium-binaries` (chromium/8206, sans V8 ni XFA, SHA-512 vérifié, x64 seulement).

### EPS

- `open()` : en-tête DOS EPS (`C5D0D3C6`, sections vérifiées contre la taille du fichier), puis 64 Kio de la
  section PostScript : première ligne `%!PS-Adobe-n.n EPSF-n.n` exigée (sinon refus : le PostScript ordinaire
  n'est pas une image), `%%BoundingBox` (`%%HiResBoundingBox` si cohérente ; `(atend)` → 64 Kio de fin).
- **Avec Ghostscript** : rendu à la taille de la boîte, 96 ppp, grand côté ≤ 4096 px, fond transparent.
  `decode()` lit la section PostScript (≤ 256 Mio) et l'envoie au worker.
- **Sans Ghostscript** (ou sans boîte) : l'aperçu embarqué est l'image (TIFF du DOS EPS, sinon EPSI, sinon
  miniature XMP). `open()` n'en lit que la taille ; `decode()` décode les pixels. Pas d'aperçu : échec propre
  (`WINCODEC_ERR_COMPONENTINITIALIZEFAILURE`), sans attente.
- Miniature (`embeddedImage`) : même ordre TIFF → EPSI → XMP. L'aperçu WMF n'est pas lu.

### Worker et Ghostscript (CLAUDE.md §9)

- `img_vector.dll` lance `vector_worker.exe` (à côté de la DLL) dans un **objet job** créé pour ce rendu :
  `KILL_ON_JOB_CLOSE`, `DIE_ON_UNHANDLED_EXCEPTION`, 2 processus actifs au plus (worker + Ghostscript : un
  troisième est refusé), 1 Gio de mémoire pour le job, restrictions d'interface (bureau, presse-papiers, handles
  USER…). Seuls les deux tubes et `NUL` sont hérités (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`), job attribué dès la
  création (`PROC_THREAD_ATTRIBUTE_JOB_LIST` : aucun instant hors du job).
- **Délai : 10 s** (horloge murale), un thread de garde appelle `TerminateJobObject` ; à la sortie de
  `renderWithWorker` le job est toujours terminé puis fermé : aucun processus ne survit, même si l'hôte meurt
  (fermeture du handle).
- Le worker lance `gswin64c.exe` (même job) avec `-dSAFER -dBATCH -dNOPAUSE -dNOPROMPT -q -dFIXEDMEDIA
  -sBandListStorage=memory -sDEVICE=pngalpha -g<W>x<H> -r<dpi> -dTextAlphaBits=4 -dGraphicsAlphaBits=4
  -sstdout=%stderr -sOutputFile=%stdout`, environnement minimal (`SystemRoot`, `SystemDrive`, `TEMP`, `TMP`),
  dossier courant = dossier de Ghostscript. Le dessin arrive sur l'entrée standard, exécuté dans `stopped`
  après BeginEPSF (`showpage` neutralisé, origine sur la boîte) : une erreur PostScript garde ce qui est dessiné.
  `%stdout` PostScript part vers `NUL` (il ne peut pas corrompre le PNG).
- **Fichiers temporaires** : aucun. Le PNG passe par un tube, la liste de bandes reste en mémoire
  (`-sBandListStorage=memory`, sinon Ghostscript écrit des fichiers `gs_cl*` dans `TEMP` pour les grandes pages,
  laissés sur place quand le job est tué).
- Le PNG (≤ W×H×4 + marge, sinon arrêt) est décodé par le décodeur PNG de Windows dans le worker ; la DLL ne
  reçoit que du BGRA de la taille demandée (vérifiée).
- **Recherche de Ghostscript** (`core/external_tools`) : `OMNICODEC_GHOSTSCRIPT` (chemin complet, ou `none`),
  puis `<modules>\ghostscript\bin\gswin64c.exe`, puis `Software\GPL Ghostscript\<version>` (HKCU puis HKLM,
  valeur `GS_DLL`, version ≥ 10, la plus récente d'abord). Chemins `X:\…` seulement (pas d'UNC : pas de réseau).
  Dans un processus élevé ou SYSTEM : ni variable d'environnement (sauf `none`) ni HKCU (voir `DECISIONS.md`).
- Testé avec Ghostscript **10.07.0** seulement (machine de développement). Les versions < 10 sont ignorées.
  Les premières 10.x ont des failles connues contournant `-dSAFER` (par ex. CVE-2023-36664, corrigée en 10.01.2 ;
  CVE-2024-29510, en 10.03.1) : le job limite les dégâts mais `omnicodec doctor`/`fetch` devraient exiger une
  version récente (non fait : le minimum reste 10).

### AI

- `%PDF-` (Illustrator ≥ 9) : refusé si rien n'indique Illustrator (1 Mio de tête, 64 Kio de fin : `Adobe
  Illustrator`, `/AIMetaData`, `AIPrivateData`) — WIC propose tous les PDF à ce décodeur (motif `%PDF-`).
  `open()` : `FPDF_LoadCustomDocument` sur l'`IStream` (lecture par blocs, ≤ 4 Gio) et
  `FPDF_GetPageSizeByIndexF` (boîte de rognage, `/Rotate` appliqué) sans analyser le contenu de la page ;
  `decode()` : `FPDF_LoadPage` + `FPDF_RenderPageBitmap` (annotations comprises) en BGRA, fond transparent,
  96 ppp, grand côté ≤ 4096.
- PDFium : `pdfium.dll` en `/DELAYLOAD`, chargé par chemin complet à côté du module (`core/side_by_side`),
  initialisé une fois par processus, un verrou global (PDFium n'est pas thread-safe). Pas de délai : PDFium tourne
  dans l'hôte (comme resvg) ; un PDF pathologique peut occuper un cœur plusieurs secondes.
- `%!PS-Adobe-` (Illustrator ≤ 8, `%%Creator: Adobe Illustrator`) : comme EPS (Ghostscript ou aperçu).
- Miniature : `xmpGImg:image` (JPEG base64 dans le XMP, ≤ 4 Mio, cherché dans les 16 premiers Mio).

## Port `ports/resvg`

- Source : `linebender/resvg`, commit `b923c756ac3fbbbac9d456a1485bdd8158438b7f` (tag v0.51.0, dernière version
  au 2026-12-10), SHA-512 de l'archive GitHub vérifié.
- Construit par `cargo rustc --locked --profile production --crate-type staticlib` sur `crates/c-api`
  (fonctions `text,memmap-fonts,raster-images`, sans `svgz` ni `system-fonts`), cible `x86_64-pc-windows-msvc`
  (`aarch64-pc-windows-msvc` prévue, non testée), `RUSTFLAGS=-C target-feature=+crt-static`.
- **Toolchain** : rustc/cargo 1.92.0 (stable, rustup) déjà installés dans `%USERPROFILE%\.cargo` ; rien
  installé par moi. Le port cherche `cargo` dans le PATH puis `%USERPROFILE%\.cargo\bin` ; MSRV de resvg 0.51 : 1.89.
- **Réseau** : cargo télécharge les crates figées par le `Cargo.lock` d'origine (`--locked`) depuis crates.io,
  dans `CARGO_HOME = <téléchargements vcpkg>\cargo-home` (gardé entre deux builds). Le cache binaire vcpkg
  évite de recompiler ensuite. Un build hors ligne exigerait `cargo vendor` (non fait).
- **CRT** : Rust ne fournit que le CRT statique de release (`libcmt`) ; la même bibliothèque est installée
  pour Debug (`VCPKG_POLICY_SKIP_CRT_LINKAGE_CHECK`) et `modules/vector/CMakeLists.txt` ajoute
  `/NODEFAULTLIB:libcmt.lib` en Debug (le CRT de debug `/MTd` fournit les mêmes symboles). Pas d'avertissement
  LNK4098 observé.
- **Bibliothèques système** (`--print native-static-libs`, relevé du build) :
  `kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib /defaultlib:libcmt` ; la cible
  `unofficial::resvg::resvg` (fichier `unofficial-resvg-config.cmake` installé par le port) ajoute les cinq
  premières. (`ws2_32`, `userenv` viennent de la bibliothèque standard Rust, pas d'un usage réseau de resvg.)
- Liste des crates liées avec leur licence : `share/resvg/crates.txt` (générée par `cargo tree`).

## Licences (pour `THIRD_PARTY_NOTICES.md`, à reporter à la fusion)

- **resvg / usvg / svgtypes / resvg-capi** 0.51.0 : **Apache-2.0 OR MIT** (fichiers `LICENSE-APACHE`,
  `LICENSE-MIT` à la racine, « Copyright 2017 the Resvg Authors » ; identiques dans `crates/c-api`).
  Choix proposé : MIT (mention de copyright + texte MIT dans les notices).
- **zlib** 1.4 (port vcpkg) : licence Zlib.
- **Crates Rust liées** (relevé `crates.txt`, hors macros procédurales utilisées seulement à la compilation :
  `proc-macro2`, `quote`, `syn`, `synstructure`, `*-derive`) : majoritairement MIT et/ou Apache-2.0 ; à citer
  spécifiquement : **tiny-skia / tiny-skia-path 0.12 (BSD-3-Clause)**, **arrayref (BSD-2-Clause)**,
  **foldhash, slotmap (Zlib)**, **yoke, zerofrom (Unicode-3.0)**, `fontdb`, `harfrust`, `imagesize`, `rgb`,
  `simd-adler32`, `strict-num`, `xmlwriter`, `color_quant`, `float-cmp`, `pico-args` (MIT seul),
  `memchr`, `byteorder-lite` (Unlicense OR MIT), `adler2` (0BSD OR MIT OR Apache-2.0).
  Aucune licence copyleft. Les notices doivent reprendre les textes BSD-2/BSD-3/Zlib/Unicode-3.0/MIT.

## Décisions proposées (modèle CLAUDE.md §19)

### 2026-12-10 — SVG : correctif du port resvg pour ignorer les fichiers externes
Contexte : `CLAUDE.md` §9 exige d'ignorer les ressources externes des SVG. usvg ne fait pas de réseau, mais son
résolveur `<image href>` par défaut lit les fichiers (y compris UNC), et l'API C ne permet pas de le remplacer.
Décision : correctif de 6 lignes dans `crates/c-api/lib.rs` (`resolve_string` → `None`) appliqué par le port ;
URL `data:` conservées. Test e2e avec fichiers réels et serveur local.
Alternatives écartées : filtrer le XML en C++ avant resvg (fragile : entités, CSS, espaces de noms) ; écrire un
crate Rust maison (interdit par §4) ; `resources_dir` vers un dossier vide (n'empêche pas les chemins absolus/UNC).
Conséquences : correctif à reporter à chaque mise à jour de resvg (ou proposition en amont d'une option C).

### 2026-12-10 — SVG : motifs WIC sur le début du document et gzip
Contexte : WIC ne propose un flux qu'aux décodeurs dont un motif correspond (relevé du Bac à sable) ; `patterns = []`
rendait le SVG invisible pour WIC.
Décision : motifs `<?xml`, `<svg`, `<!--`, `<!DOCTYPE`, BOM UTF-8 + `<?xml`/`<svg`, et `1F 8B 08` (SVGZ).
`QueryCapability` refuse sans analyse complète ce qui n'est pas un SVG (élément racine vérifié sur 64 Kio).
Alternatives écartées : aucun motif (jamais choisi) ; analyse complète dans `QueryCapability` pour tout XML.
Conséquences : un fichier XML ou gzip quelconque ouvert via WIC passe par notre `QueryCapability` (coût : lecture
et éventuellement décompression de 64 Kio). Un SVG commençant par des espaces ou un saut de ligne n'est pas
reconnu par WIC (rare ; pas de motif à position variable).

### 2026-12-10 — SVG : taille de rendu, polices, pile
Décision : rendu à la taille du document, grand côté limité à 4096 px ; polices de `%WINDIR%\Fonts` chargées une
fois par processus, seulement pour les documents avec du texte ; analyse et rendu sur un thread à pile de 16 Mio ;
imbrication limitée à 256.
Alternatives écartées : `resvg_options_load_system_fonts` (inclut le dossier de polices de l'utilisateur, coût à chaque
ouverture si non partagé) ; aucune police (texte invisible, fréquent dans les schémas) ; rendu sur le thread de
l'hôte (débordement de pile observé sous ASan avec 5000 niveaux de `<g>`).
Conséquences : petits SVG (icônes 16–48 px) rendus à leur taille : miniatures floues dans l'Explorateur tant que
`IWICBitmapSourceTransform` (rendu à la taille cible, §7.2) n'existe pas dans `core`.

## Non implémenté (`E_NOTIMPL` / non pris en charge)

- EPS : aperçu WMF des EPS DOS non pris en charge (lecture GDI dans le processus hôte écartée) ; sans
  Ghostscript, EPS n'est pas enregistré (`requires_external`).
- AI : pages autres que la première ; AI PostScript sans Ghostscript → aperçu seulement (ou échec propre).
- `IWICBitmapSourceTransform` (rendu à la taille cible, §7.2) : absent de `core` (`WicFrame`) ; à ajouter dans `core`.
- Métadonnées (titre/description du SVG), miniature embarquée, profil couleur : non fournis (comportement générique
  de `WicDecoder` : `WINCODEC_ERR_UNSUPPORTEDOPERATION` / `WINCODEC_ERR_CODECNOTHUMBNAIL`).
- Animation SVG (SMIL/CSS) : rendu statique seulement (resvg).
- SVG en UTF-16 : refusé (resvg n'accepte que l'UTF-8).

## Décodeur SVG de Windows

`omniprobe --list-decoders` (Windows 11 26300, machine de développement) : **aucun décodeur WIC SVG** (14 décodeurs :
BMP, GIF, ICO, CUR, JPEG, PNG, TIFF, DNG, WMPhoto, DDS, HEIF, WebP, Raw, JPEG XL). `vector.e2e` le confirme
(`omniprobe` en mode système échoue sur un SVG). `.svg`/`.svgz` sont donc cochés par défaut
(`core/wic_inventory`) ; `vector.registration.e2e` vérifie que l'annonce suit ce que fait WIC.
Remarque : l'Explorateur de Windows 11 n'affiche pas de miniature SVG sans extension tierce ; un logiciel tiers
(PowerToys, Inkscape…) peut fournir son propre `IThumbnailProvider` pour `.svg` : non détecté par
`wic_inventory` (qui ne regarde que WIC) — voir questions ouvertes.

## Modifications hors du module

- `core/` : **aucune**.
- `formats.toml` : entrée `svg` (motifs), `eps` et `ai` (`implemented = false`). CLSID/GUID inchangés.
- `vcpkg.json` : fonction `vector` seulement (`resvg`, `zlib`).
- `ports/resvg/` (nouveau), une ligne dans `ports/README.md`.
- `tests/e2e/test_vector.py`, `tests/e2e/test_vector_registration.py` (nouveaux).

## Questions ouvertes

1. Une miniature SVG fournie par un autre logiciel (`IThumbnailProvider` de PowerToys, Inkscape…) n'est pas un décodeur
   WIC : faut-il que `wic_inventory`/`doctor` la détecte (`ShellEx\{e357fccd…}` de `.svg`) avant de cocher `.svg` ?
2. Faut-il un délai de rendu ferme pour le SVG (rendu dans `vector_worker.exe`) ou les limites actuelles suffisent-elles ?
3. `IWICBitmapSourceTransform` dans `core` : priorité pour SVG (miniatures nettes des petites icônes).
4. Proposer en amont (resvg) une option C pour désactiver la lecture de fichiers, afin de supprimer le correctif.
5. Build hors ligne du port (`cargo vendor` + archive des crates en `vcpkg_download_distfile`) : nécessaire pour la CI ?

## Résultats (2026-12-10)

- **Preset `dev`** (Debug + ASan + fuzzers, `-Modules vector`) : **8/8 tests verts**, aucun avertissement de compilation
  (/W4) ni d'édition de liens.
  - `vector.unit` : 54 vérifications (racine `<svg>`, imbrication, gunzip : bombe/troncature/corruption, taille de sortie,
    rendu sur flux mémoire, fichier externe ignoré + contrôle `data:`, texte : 1er document 70 ms, suivant 3 ms).
  - `vector.e2e` : 14 fichiers valides (pixels vérifiés, tolérance 0 à 4 : formes, alpha 50 %, dégradé, viewBox,
    viewBox seul, SVGZ, BOM + DOCTYPE + commentaire, 1 000 000 px → 4096×2048, PNG en `data:`, ressources externes,
    200 niveaux de `<g>`, texte Arial) ; 14 fichiers invalides → code 2 (XML cassé, XML non SVG, SVG dans HTML,
    taille nulle/négative, vide, octets aléatoires, tronqués SVG/SVGZ, gzip corrompu, gzip non SVG, bombe gzip
    80 Mio, 5000 niveaux d'imbrication) ; « billion laughs » refusé proprement (code 2) ; aucune connexion réseau.
  - `vector.svg.fuzz` : 20 s, ASan, sans plantage. Hors ctest : 471 140 exécutions en 180 s sans plantage.
    ⚠️ resvg (Rust) n'est **pas instrumenté** (ni couverture libFuzzer, ni ASan) : le fuzzer ne guide que sur le
    code C++ ; les plantages Rust (panique → abort) seraient vus, pas les chemins internes. Piste : `cargo fuzz`
    en amont, ou compiler le port avec `-C passes=sancov-module` pour le preset `dev`.
  - `vector.registration.e2e` : refus `+.eps`/`+.ai`, sélection par défaut conforme à WIC, clés du décodeur
    (7 motifs, `32bppBGRA`, `FileExtensions=.svg,.svgz`, `Content Type`), EPS/AI absents, désinstallation propre.
  - Bug trouvé et corrigé pendant les tests : débordement de pile (ASan `stack-overflow`) sur 5000 `<g>` imbriqués
    → limite d'imbrication + thread à grande pile.
- **Preset `release`** (`-Modules vector`) : **7/7 tests verts** (pas de fuzzers dans ce preset), aucun avertissement.
  `img_vector.dll` Release : 4,5 Mo (resvg + polices/HarfRust + décodeurs PNG/JPEG/GIF/WebP des URL `data:`).
