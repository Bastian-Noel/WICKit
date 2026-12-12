# Décisions

## 2026-12-09 — C++23 activé
Contexte : CLAUDE.md §4 prévoit C++20, ou C++23 si disponible pour `std::expected`.
Décision : `cxx_std_23` sur toutes nos cibles (MSVC 14.44 : `/std:c++latest`). `std::print` et `std::format` sont utilisés dans les outils.
Alternatives écartées : C++20 seul (pas de `std::expected` ni de `std::print`).
Conséquences : VS 2022 17.10 ou plus récent requis. Le code COM reste sur des `HRESULT` (WIL), pas d'exception à la frontière COM.

## 2026-12-09 — Un module n'est compilé (et ses dépendances vcpkg installées) que si ses sources existent
Contexte : les presets `release`/`full` activent des modules pas encore écrits ; activer leur *feature* vcpkg ferait télécharger et compiler libheif, libjxl, etc. pour rien.
Décision : `cmake/WickitOptions.cmake` n'active la feature vcpkg d'un module (et `add_subdirectory`) que si l'option est ON **et** `modules/<nom>/CMakeLists.txt` existe. Les modules activés mais absents sont listés à la configuration (« modules not written »).
Alternatives écartées : erreur fatale (empêcherait d'utiliser les presets pendant le développement) ; features toujours actives (builds de 30 à 60 min inutiles).
Conséquences : à retirer quand tous les modules existeront. Aucun changement pour l'utilisateur final.

## 2026-12-09 — Dépendances de `core` ajoutées au fur et à mesure
Contexte : CLAUDE.md §3.2 liste libjpeg-turbo, libspng, lcms2 et minizip-ng dans `core`.
Décision : au jalon 0, `core` ne dépend que de WIL. Chaque bibliothèque est ajoutée à `vcpkg.json` avec le premier code qui l'utilise (libjpeg-turbo et lcms2 au jalon 1 ou 2).
Alternatives écartées : tout déclarer dès maintenant (temps de build sans code qui les utilise).
Conséquences : `vcpkg.json` ne déclare que des ports dont le nom est vérifié par un build ; les features `vector`, `video`, `video-pro`, `hevc-software`, `encoders` n'ont pas encore de dépendances (ports overlay à écrire).

## 2026-12-09 — `formats.toml` : motifs texte et formats sans motif
Contexte : saisir des motifs hexadécimaux à la main est source d'erreurs (une erreur trouvée sur ORF dès la première vérification).
Décision : un motif peut s'écrire `text = "..."` (ASCII) au lieu de `pattern = "hex"` ; `check_formats.py --dump` affiche chaque motif décodé pour relecture. Aucun motif pour les formats dont la signature est générique (RAW basés sur TIFF, AI = PDF/PS, SVG texte, TGA) : détection par extension uniquement, pour ne jamais capter des fichiers que Windows décode déjà.
Conséquences : le motif de pied de page TGA 2.0 (`EndOfStream`) n'est pas déclaré tant que la sémantique exacte de `Position` avec `EndOfStream` n'est pas vérifiée dans la documentation Microsoft (règle 9).

## 2026-12-09 — Extensions déjà gérées par Windows décochées par défaut
Contexte : §1 (non-objectifs) et §18 (« Ne pas écraser Windows par défaut »).
Décision : `default = false` pour `.mkv`, `.webm`, `.mov`, `.3gp`, `.avi`, `.ogv`. Champ `overlap` pour les formats qu'une extension du Store peut aussi gérer (WebP, HEIF, AVIF, JXL, RAW), lu par la future page de conflits de l'installeur et par `doctor`.

## 2026-12-09 — wickitprobe : test e2e avec les codecs de Windows
Contexte : au jalon 0 aucun module WICKit n'existe, mais le mode inproc de la sonde doit être vérifié.
Décision : le test `wickitprobe.e2e` charge le décodeur BMP directement depuis `WindowsCodecs.dll` (CLSID lu via `--list-decoders`, pas codé en dur) et compare les pixels du PNG produit à ceux de la source.
Conséquences : le même chemin (LoadLibraryExW + DllGetClassObject + IClassFactory) servira tel quel pour nos DLL non enregistrées.

## 2026-12-09 — Arbres de build vcpkg hors du dépôt
Contexte : avec un dépôt situé dans un dossier profond, vcpkg échouait à détecter le compilateur (« no such file or directory » sur `ninja -v`) : ses dossiers de build dépassaient la limite de 260 caractères des chemins Windows.
Décision : le preset `base` passe `--x-buildtrees-root=%LOCALAPPDATA%/WICKit/vcpkg-bt` via `VCPKG_INSTALL_OPTIONS`.
Alternatives écartées : exiger les chemins longs dans le registre (modifie la machine) ; imposer un emplacement court au dépôt.
Conséquences : dossier temporaire partagé entre presets dans `%LOCALAPPDATA%\WICKit\vcpkg-bt`, vidable sans risque.
Même cause pour notre propre code : `cl.exe` échoue (C1083) quand le dossier des objets dépasse ~250 caractères. `build.ps1 -BuildRoot <chemin court>` place les arbres de build et le paquet ailleurs que dans `out/` ; le script avertit au-delà de 130 caractères.

## 2026-12-09 — wickitprobe : instance séparée pour QueryCapability
Contexte : le décodeur BMP de Windows renvoie `WINCODEC_ERR_WRONGSTATE` si on appelle `Initialize` après `QueryCapability` sur la même instance.
Décision : comme WIC, la sonde crée une instance pour `QueryCapability` et une autre pour `Initialize`.
Conséquences : nos décodeurs devront accepter les deux usages, mais aucun client ne doit supposer qu'une instance interrogée reste utilisable.

## 2026-12-09 — Configuration du Bac à sable générée
Contexte : un fichier `.wsb` exige des chemins hôtes absolus.
Décision : `tools/sandbox/new-sandbox.ps1` génère `tools/sandbox/wickit.wsb` (ignoré par git), réseau désactivé, paquet et corpus en lecture seule, dossier de résultats en écriture.

## 2026-12-09 — Identité des décodeurs dans `formats.toml`, en-tête généré
Contexte : les CLSID, GUID de conteneur, extensions, MIME et motifs doivent être identiques dans les DLL, l'enregistrement, l'installeur et `doctor`.
Décision : chaque format WIC porte `clsid` et `container` (GUID propres au projet, générés une fois). `tools/gen_formats_header.py` produit `wickit/formats_generated.h` (données `constexpr`) à chaque build ; il refuse une table invalide (même contrôle que `check_formats.py`).
Conséquences : un format = un CLSID. Changer un GUID après une publication casserait les installations existantes : interdit.

## 2026-12-09 — Décodeur WIC générique non templaté
Contexte : `CLAUDE.md` §13 prévoit `WicDecoder<Backend>`.
Décision : un seul `WicDecoder` paramétré à l'exécution par une `DecoderDescription` (CLSID, conteneur, fabrique de `Backend` virtuel). `createDecoder<Description>` fournit la fonction de création par CLSID.
Alternatives écartées : un template par format (code dupliqué dans la DLL pour chaque format, sans gain).
Conséquences : le comportement COM (verrou, cache des frames, erreurs) est écrit et testé une fois pour tous les formats.

## 2026-12-09 — Thread et objets COM
Décision : décodeur et frames agrègent le marshaleur libre (`FtmBase`), un `wil::srwlock` par décodeur protège le backend et le cache. Le compteur global du module (`ModuleReference`) est membre de chaque objet.
Conséquences : `ThreadingModel=Both` à l'enregistrement.

## 2026-12-09 — Binaires dans `bin/`, runtime ASan copié
Contexte : un exécutable ASan lancé hors de l'environnement Visual Studio affiche « clang_rt.asan_dynamic-x86_64.dll was not found » et bloque (le test e2e attendait 60 s).
Décision : `CMAKE_RUNTIME_OUTPUT_DIRECTORY = <build>/bin` ; avec `WICKIT_ASAN`, la DLL du runtime est copiée dans `bin/` et installée avec les outils et les modules.
Conséquences : `ctest` fonctionne depuis n'importe quel shell. Un paquet `dev` (ASan) n'est pas distribuable.

## 2026-12-09 — PNM : validation de l'en-tête seulement dans QueryCapability
Décision : `QueryCapability` et `Initialize` lisent l'en-tête complet (dimensions, maxval, taille minimale du raster disponible), jamais les pixels. Un raster corrompu derrière un en-tête valide est accepté puis échoue au premier `CopyPixels` (`WINCODEC_ERR_BADIMAGE`).
Conséquences : conforme à `CLAUDE.md` §7.1 ; refus avant allocation des tailles incohérentes avec la taille du fichier.

## 2026-12-09 — TGA, PCX, XPM réécrits depuis les spécifications, pas portés de KImageFormats
Contexte : `CLAUDE.md` §16 prévoit de porter directement les parseurs de KImageFormats.
Décision : TGA (spécification Truevision 2.0), PCX (ZSoft Technical Reference) et XPM (XPM Manual 3.4) sont
écrits depuis les spécifications ; KImageFormats sert seulement à relever les cas limites (palette 15/16 bits,
gris + alpha de GIMP, attributs alpha de l'extension TGA 2.0, palette VGA en fin de fichier PCX). XPM n'existe
pas dans KImageFormats (Qt le gère nativement).
Alternatives écartées : port direct. Le code est sous LGPL-2.0-or-later et lié statiquement dans la DLL
(obligations de relink) ; il dépend de Qt (`QDataStream`, `QImage`) : le port reviendrait à une réécriture.
Conséquences : pas de code tiers dans `img_legacy` ; la mention de KImageFormats comme source des cas limites
est dans les en-têtes des fichiers. Pour PSD/XCF/KRA (jalon 4), la question de la licence sera reposée.

## 2026-12-09 — Références clonées hors du dépôt
Contexte : git échoue (« Filename too long ») dans `reference/` quand le dépôt est dans un dossier profond.
Décision : `tools/fetch_references.ps1 -Target <dossier court>` ; clones avec `core.longpaths=true`.
Utilisé ici : `%LOCALAPPDATA%\WICKit\reference`.
Conséquences : `reference/` reste l'emplacement par défaut quand le chemin le permet.

## 2026-12-09 — Un harnais libFuzzer par backend, corpus amorcé par les tests e2e
Décision : fonction CMake `wickit_legacy_fuzzer` ; chaque test e2e écrit ses fichiers (valides et corrompus)
dans le corpus du fuzzer, qui dépend du test (`DEPENDS`). 20 s à chaque passage de `ctest`.
Conséquences : le critère « fuzz 1 h » de §14.4 reste à faire séparément pour chaque format.

## 2026-12-09 — Modèle d'enregistrement : clés possédées et valeurs partagées
Contexte : `CLAUDE.md` §6.3 impose de sauvegarder et restaurer les valeurs existantes et de ne jamais toucher
aux extensions non cochées.
Décision : trois couches dans `core`. `registration` calcule le plan (aucun effet de bord, testé seul) ;
`installer` l'applique ; `registry` écrit. Deux sortes d'entrées :
- **clés possédées** (`CLSID\{décodeur}`, instance de catégorie) : supprimées en bloc à la désinstallation ;
- **valeurs partagées** par extension (`Content Type`, `PerceivedType`, fournisseur de miniatures,
  `PropertyHandlers`, `KindMap`) : l'état précédent (absent, ou type + données) est noté dans `install.json`
  **avant** l'écriture ; à la désinstallation il est restauré **seulement si** la valeur contient encore ce
  que nous avons écrit (sinon un autre programme l'a reprise : on la laisse et on le signale). Les clés créées
  pour ces valeurs sont supprimées si elles sont vides ; une clé encore utilisée devient « orpheline » et est
  réessayée à chaque retrait.
`install.json` est réécrit (fichier temporaire puis remplacement) avant chaque écriture dans le registre :
une installation interrompue reste réversible. `DllRegisterServer` et la CLI utilisent le même code ; la
sélection d'extensions vient de `install.json`, sinon des valeurs par défaut de `formats.toml`.
Alternatives écartées : sauvegarde dans le registre (moins lisible pour `doctor`) ; `reg export` global
(restaurerait aussi les changements faits depuis par d'autres programmes).
Conséquences : enregistrement par machine (HKLM, droits administrateur) ; nlohmann-json ajouté aux
dépendances de base (en-têtes seulement).

## 2026-12-09 — Racine de test du registre et test réel dans le Bac à sable
Contexte : règle 6 (ne jamais enregistrer sur la machine réelle tant que la désinstallation n'est pas validée).
Décision : toute la couche registre prend une racine : `HKLM` (réelle) ou `HKCU\<clé de test>` (`--test-root`),
qui reproduit `SOFTWARE\Classes` et `SOFTWARE`. `ctest` fait l'aller-retour complet dans une racine de test
(valeurs « étrangères » préexistantes, changement de sélection, valeur reprise par un tiers, comparaison de
tout l'arbre). L'enregistrement réel est testé automatiquement dans le Bac à sable via la CLI `wsb`
(`tools/sandbox/test-registration.ps1`) : réseau coupé, paquet en lecture seule, script invité en System.
Un `install.json` écrit pour une racine est refusé pour une autre.
Conséquences : aucune écriture HKLM sur la machine de développement ; `wsb` exige Windows 11 24H2 ou plus.

## 2026-12-09 — Motifs obligatoires pour être choisi par WIC
Contexte : relevé dans le Bac à sable : `CreateDecoderFromStream` (utilisé par l'Explorateur) ne propose un
fichier qu'aux décodeurs dont un motif correspond ; l'extension n'intervient pas. Sans motif, TGA n'était
jamais choisi (`WINCODEC_ERR_COMPONENTNOTFOUND`), ni les PCX non compressés.
Décision : motifs masqués. TGA : 14 motifs de 16 octets à la position 1 (type de palette, type d'image,
profondeur ; le reste masqué). PCX : un motif `0A000000`, masque `FFF8FEF0` (version 0–7, encodage 0–1,
bits 0–15). `QueryCapability` valide ensuite tout l'en-tête ; le TGA refuse désormais des champs de palette
non nuls sans palette (élimine les curseurs Windows `00 00 02 00`).
Vérifié : après installation, 12 fichiers Windows (CUR, ANI, ICO, JPEG, PNG, GIF) gardent leur décodeur Windows.
Conséquences : un TGA à combinaison rare n'est pas reconnu par WIC (noté dans PROGRESS).

## 2026-12-09 — Valeurs d'enregistrement non reprises
Décision : on n'écrit pas `ArbitrationPriority`, `Flags` (non documenté), `PhotoPropertyHandler` (doublon de
`PropertyHandlers`), `ImageOptionFlags`, ni les listes `SystemFileAssociations` (colonnes de détails). `Vendor`
est un GUID propre au projet (`formats.toml`), comme le fait Microsoft. `InprocServer32` en REG_SZ avec chemin
absolu (Microsoft utilise REG_EXPAND_SZ pour `%SystemRoot%`, inutile ici).
Conséquences : à revoir après le test manuel de l'Explorateur (volet de détails).

## 2026-12-10 — WebP et JPEG XL : ne pas remplacer un décodeur de Windows qui fonctionne
Contexte : `CLAUDE.md` §1 (« jamais par défaut » pour ce que Windows gère). Windows 11 enregistre dans WIC des
décodeurs « Microsoft Webp Decoder » et « Microsoft JPEG XL Decoder » (`windowscodecs.dll`), mais ce sont des
coquilles : sans l'extension correspondante du Microsoft Store, leur création échoue avec
`WINCODEC_ERR_COMPONENTINITIALIZEFAILURE` (0x88982F8B). Relevé : dans le Bac à sable, aucun des deux ne
démarre ; sur la machine de développement, WebP démarre, JPEG XL non.
Décision : `formats.toml` garde `default = true` ; à l'installation (CLI et `DllRegisterServer`), une extension
n'est pas cochée par défaut si un décodeur WIC qui n'est pas le nôtre la déclare **et** peut être instancié
(`IWICBitmapDecoderInfo::CreateInstance`). La CLI l'annonce (`default: .webp not selected…`) ; `--ext +.webp`
force. `doctor` signale les décodeurs concurrents qui ne démarrent pas.
Alternatives écartées : `default = false` en dur (Windows 10 et les machines sans extension n'auraient rien) ;
se fier à la seule liste WIC (aurait laissé `.jxl` sans décodeur sur la plupart des machines).
Conséquences : la sélection dépend de la machine au moment de l'installation ; elle est ensuite figée dans
`install.json`. Non vérifié : lequel des deux décodeurs WIC choisit quand le nôtre est forcé à côté d'un
décodeur Windows qui fonctionne (pas d'extension du Store dans le Bac à sable).

## 2026-12-10 — Formats non écrits : `implemented = false`
Contexte : FLIF appartient à `img_web` dans `formats.toml` mais n'a pas de décodeur (pas de port vcpkg).
L'enregistrer pointerait une classe COM absente de la DLL.
Décision : champ `implemented` (défaut `true`) ; à `false`, le format n'est jamais coché ni planifié
(`planModule` renvoie `E_NOTIMPL`, la CLI refuse `--ext +.flif` avec un message).
Conséquences : FLIF est repassé à `true` le même jour (port overlay libflif) ; le mécanisme reste pour
les formats suivants.

## 2026-12-10 — libjxl sans paquet CMake ; ASan et bibliothèques vcpkg
Décision : le port vcpkg libjxl n'installe que des fichiers pkg-config ; `modules/web/CMakeLists.txt` déclare
ses bibliothèques statiques (`jxl`, `jxl_threads`, `jxl_cms`, `lcms2`, Highway, Brotli). Les builds ASan
définissent `_DISABLE_VECTOR_ANNOTATION` et `_DISABLE_STRING_ANNOTATION` : les bibliothèques vcpkg sont
compilées sans ASan et le lien échouait sinon (LNK2038 `annotate_vector`).
Conséquences : pas de détection de débordement de `std::vector`/`std::string` par annotation ; ASan reste actif
pour le reste (tas, pile).

## 2026-12-10 — Tests img_web : fichiers produits par les encodeurs de référence
Décision : `make_web_samples` (test seulement, jamais installé) encode des fichiers WebP/JXL avec libwebp et
libjxl à partir de pixels connus et écrit les pixels attendus (`manifest.json`). Fichiers sans perte : pixels
exacts. Avec perte : proches de la source et, si Windows a un décodeur qui fonctionne, de son résultat.
Tout fichier est aussi comparé au décodeur de Windows quand il existe (contrôle du générateur).

## 2026-12-10 — `build.ps1` : dossier Installer de Visual Studio dans le PATH
Contexte : `VsDevCmd.bat` lance `vswhere.exe` par son nom depuis le dossier Installer ; quand le dossier courant
n'est pas cherché (`NoDefaultCurrentDirectoryInExePath`), cmd affichait « 'vswhere.exe' n'est pas reconnu ».
Décision : `build.ps1` ajoute `%ProgramFiles(x86)%\Microsoft Visual Studio\Installer` au PATH avant
`Enter-VsDevShell` (copie installée seulement, jamais un `vswhere.exe` téléchargé ailleurs).

## 2026-12-10 — FLIF : port overlay libflif, décodeur Apache-2.0 seul dans la DLL
Contexte : FLIF n'a pas de port vcpkg ; le projet est archivé (v0.4, 2021). La licence est double :
implémentation complète LGPL-3.0+, décodeur seul (`libflif_dec`, `-DDECODER_ONLY`) Apache-2.0. Le CMake
d'origine exige libpng et construit les outils.
Décision : `ports/libflif` (commit `0074d6fd`, tag v0.4) avec un `CMakeLists.txt` minimal qui reprend les
listes de fichiers d'origine et construit deux bibliothèques statiques : `flif_dec` (lié dans `img_web.dll`)
et `flif` (encodeur LGPL, lié seulement dans le générateur d'échantillons de test). libpng est remplacé par
`FLIF_USE_STB_IMAGE` (option d'origine ; ces chargeurs de fichiers ne sont pas utilisés).
Fichier tronqué : libflif interpole la partie manquante d'un fichier progressif et renvoie un succès. Le
décodeur passe un callback de progression (première qualité cible 10000) et refuse le fichier si la qualité
atteinte est inférieure à 10000, comme pour WebP/JXL (WIC ne sait pas signaler une image partielle).
Alternatives écartées : bibliothèque complète LGPL dans la DLL (licence plus contraignante pour une DLL liée
statiquement) ; afficher l'image interpolée (corruption silencieuse).
Conséquences : `formats.toml` : FLIF `implemented = true`, `animation = true`, formats `bgra8`/`rgba16`.
Windows n'a pas de décodeur FLIF : `.flif` est coché par défaut. Le test du Bac à sable désenregistre
maintenant chaque DLL de module (`img_legacy`, `img_web`) avant de comparer le registre.

## 2026-12-10 — Application WinUI 3 portable à la place d'Inno Setup ; runtime, SDK, aperçu, icônes
Contexte : décisions produit validées par l'humain (discussion annexe, confirmée dans cette session).
Décision :
1. L'installeur Inno Setup (§10) est remplacé par une **application WinUI 3 portable**, sans installateur
   (Mica, thème clair/sombre ; formats par famille ou par extension ; binaires précompilés par défaut,
   compilation depuis les sources en option avancée avec journal de `build.ps1` en direct).
   Langage C# ou C++/WinRT : **encore à confirmer**.
2. **SDK propriétaires** (BRAW, RED, éventuellement Ghostscript et l'extension HEVC) : l'app ouvre la page
   officielle, surveille Téléchargements (`FOLDERID_Downloads`, taille stable), vérifie SHA-256 ou Authenticode,
   puis active le module ; sélection manuelle et « Passer » possibles. CLI : `wickit fetch <sdk>`.
3. Installation, modification et désinstallation depuis l'app ; état (`doctor`, décodeur réellement choisi
   par WIC) et détection de ce que Windows ou un autre logiciel gère déjà (non coché par défaut).
4. L'app ne s'installe pas, mais le **runtime** va dans `C:\Program Files\WICKit\` avec une entrée
   Paramètres › Applications (`UninstallString` → `wickit.exe uninstall --all`) ; `wickit.exe` gagne
   la copie des fichiers, l'entrée Applications (sauvegardée dans `install.json`) et `uninstall --all`
   (suppression du dossier, au redémarrage si des DLL sont verrouillées).
5. **Aperçu** dans l'app avec la vraie vue de l'Explorateur (`IExplorerBrowser`, `FVM_THUMBNAIL`), avant/après ;
   `wickit clear-cache` à écrire.
6. **Pack d'icônes** : ProgID `WICKit.<ext>` + `DefaultIcon` + `FriendlyTypeName`, `OpenWithProgids` ;
   icône fournie seulement si Windows n'en affiche aucune (`AssocQueryStringW`, `ASSOCSTR_DEFAULTICON`),
   jamais à la place d'une icône existante ; réversible via `install.json`. Champs `icon_family`,
   `icon_label`, `icon_variant` dans `formats.toml`, script `tools/gen_icons.py` (abandonné : voir 2026-12-12, logos fournis et `tools/make-icons.py`).
Alternatives écartées : Inno Setup (interface datée, deuxième implémentation de la logique d'installation en Pascal).
Conséquences : `CLAUDE.md` §1, §6.4, §10, §12 et §15 mis à jour ; travail planifié après le jalon 1
(jalon 3 pour l'app, le runtime, l'aperçu et les icônes ; jalon 4 pour `wickit fetch`). Toutes les
valeurs de registre nouvelles (entrée Applications, ProgID, icônes) sont à vérifier dans la doc Microsoft
avant usage (règle 9).


## 2026-12-10 — libheif en DLL (LGPL-3.0), plugins chargés par chemin complet
Contexte : libheif est sous LGPL-3.0-only ; liée statiquement dans `img_heif.dll`, elle imposerait de fournir de
quoi relinker. Le port vcpkg 1.23.7 active par défaut x265 (GPL) et libde265.
Décision : triplet overlay `triplets/x64-windows-static.cmake` : tout reste statique (/MT) sauf les ports listés
(`libheif`), construits en DLL (toujours /MT). `vcpkg.json` : `libheif` sans fonctions par défaut, avec `dav1d`
(le port en fait alors le plugin `heif-dav1d.dll`). `img_heif.dll` charge `heif.dll` à côté d'elle par chemin
complet avant tout appel (chargement différé, `CLAUDE.md` §4), puis les plugins avec `heif_load_plugin(chemin complet)`.
Alternatives écartées : liaison statique (obligations LGPL) ; fonctions par défaut du port (x265 GPL).
Conséquences : HEVC (HEIC) viendra d'un plugin chargé de la même façon (FFmpeg d'abord, §3.3).

## 2026-12-10 — Développement des modules en parallèle (dérogation à la règle 2)
Contexte : demande de l'humain : plusieurs agents en parallèle sur des formats indépendants.
Décision : dépôt git local (sans dépôt distant). Une branche et une copie de travail par **module** (jamais deux agents
sur un même module : même DLL, même `dllmain.cpp`) : `module/heif` (dossier principal), `module/raw`, `module/pro`,
`module/layers`, `module/vector`, copies dans `%LOCALAPPDATA%\WICKit\wt\<module>`. Chaque copie a son dossier de
build et ses arbres vcpkg (`build.ps1 -BuildRoot … -VcpkgBuildtrees …`). Les agents ne lancent pas le Bac à sable
(une seule instance possible) et écrivent leur avancement dans `docs/notes/<module>.md` ; la fusion des branches,
`PROGRESS.md`, `DECISIONS.md` et les tests du Bac à sable sont faits ensuite, un module à la fois.
Conséquences : les règles 1, 3 à 10 restent valables dans chaque branche.

## 2026-12-10 — Licences des bibliothèques du jalon 2 et suivants
- **LibRaw** (LGPL-2.1 ou CDDL-1.0, au choix) : liaison statique sous **CDDL-1.0** (copyleft au niveau des fichiers,
  pas d'obligation de relink) ; source de LibRaw 0.22.3 non modifiée publiée ou référencée, `LICENSE.CDDL`,
  `COPYRIGHT` et la mention BSD-3 (DCB/FBDD) dans `THIRD_PARTY_NOTICES.md`.
- **JPEG 2000** : **OpenJPEG** 2.5.4 (BSD-2, port vcpkg, HTJ2K, décodage réduit et par région) au lieu de Grok,
  prévu par `CLAUDE.md` §5 : Grok est sous **AGPL-3.0**, qui s'étendrait à `img_pro.dll`, et n'a pas de port vcpkg
  (sous-modules non publiés). À rediscuter si une licence commerciale de Grok devient une option.
- **PSD/PSB, ORA, KRA, HDR, DPX** : écrits depuis les spécifications (comme TGA/PCX/XPM) ; KImageFormats
  (LGPL) sert seulement à relever les cas limites. XCF : plus tard.
- **SVG** : resvg (API C), port overlay ; AI (PDFium) et EPS (Ghostscript hors processus) : plus tard.

## 2026-12-10 — Accélération GPU : vidéo seulement, si mesurée utile
Contexte : question de l'humain sur l'usage du GPU. Tout le décodage actuel est logiciel (dav1d, libheif + FFmpeg ;
le plugin FFmpeg de libheif ne crée aucun contexte matériel malgré son nom). Pour une photo, le GPU n'apporte
qu'un gain faible ou nul (HEIC découpé en ~48 tuiles 512×512, dav1d aussi rapide que le matériel sur image fixe)
et coûte 50–150 ms d'initialisation, plus le risque d'un pilote qui plante dans le processus hôte.
Décision (humain) : pas de GPU pour les images. Décodage matériel (FFmpeg `d3d11va`) envisagé uniquement pour le
module `video`, et seulement si une mesure montre un vrai gain ; repli logiciel systématique.
Le plugin Media Foundation pour HEIC reste au jalon 4 (§3.3 : pour l'extension HEVC du Store, pas pour la vitesse).
Alternatives écartées : plugin Media Foundation avancé au jalon 2 pour le décodage matériel HEVC/AV1 des photos.
Conséquences : la priorité de performance des photos est la miniature embarquée (§7.2), pas le GPU.

## 2026-12-10 — HEIC : plugin FFmpeg de libheif, formats conditionnés à un plugin
Contexte : §3.2 prévoit un `plugins/hevc_ffmpeg.dll` maison. libheif 1.23 fournit déjà un plugin de décodage FFmpeg
(`decoder_ffmpeg.cc`), maintenu par son auteur ; §3.3 : sans décodeur HEVC, `.heic`/`.heif` ne doivent pas être enregistrés.
Décision : utiliser ce plugin (`heif-ffmpegdec.dll`, feature `ffmpeg-decoder` ajoutée au port overlay libheif), avec
FFmpeg limité à `avcodec` (déclaré dans le manifeste racine, sinon vcpkg ajoute les features par défaut : avfilter,
swresample…). Option `WICKIT_HEVC_SOFTWARE` (presets `dev` et `full`). Nouveau champ `requires_any` dans `formats.toml` :
au moins un de ces fichiers doit être à côté de la DLL du module, sinon le format n'est ni coché par défaut ni
enregistrable (`HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND)`, message explicite dans la CLI). Les codecs du port sont tous
construits en plugins séparés : aucun codec (ni l'encodeur x265 GPL des tests) n'entre dans `heif.dll`.
Le plugin Media Foundation (§3.3, priorité 1) et libde265 viendront s'ajouter à `requires_any`.
Alternatives écartées : écrire notre propre plugin FFmpeg ; libde265 d'abord (plus lent).
Conséquences : le preset `release` n'enregistre pas `.heic` tant qu'aucun plugin HEVC n'est livré. Le décodeur FFmpeg
embarque encore tous les décodeurs de libavcodec (FFmpeg minimal à faire, §11.2).

<!-- Reprises de docs/notes/layers.md à la fusion de module/layers. -->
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

<!-- Reprises de docs/notes/pro.md à la fusion de module/pro. -->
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

<!-- Reprises de docs/notes/vector.md à la fusion de module/vector. -->
## 2026-12-10 — SVG : correctif du port resvg pour ignorer les fichiers externes
Contexte : `CLAUDE.md` §9 exige d'ignorer les ressources externes des SVG. usvg ne fait pas de réseau, mais son
résolveur `<image href>` par défaut lit les fichiers (y compris UNC), et l'API C ne permet pas de le remplacer.
Décision : correctif de 6 lignes dans `crates/c-api/lib.rs` (`resolve_string` → `None`) appliqué par le port ;
URL `data:` conservées. Test e2e avec fichiers réels et serveur local.
Alternatives écartées : filtrer le XML en C++ avant resvg (fragile : entités, CSS, espaces de noms) ; écrire un
crate Rust maison (interdit par §4) ; `resources_dir` vers un dossier vide (n'empêche pas les chemins absolus/UNC).
Conséquences : correctif à reporter à chaque mise à jour de resvg (ou proposition en amont d'une option C).

## 2026-12-10 — SVG : motifs WIC sur le début du document et gzip
Contexte : WIC ne propose un flux qu'aux décodeurs dont un motif correspond (relevé du Bac à sable) ; `patterns = []`
rendait le SVG invisible pour WIC.
Décision : motifs `<?xml`, `<svg`, `<!--`, `<!DOCTYPE`, BOM UTF-8 + `<?xml`/`<svg`, et `1F 8B 08` (SVGZ).
`QueryCapability` refuse sans analyse complète ce qui n'est pas un SVG (élément racine vérifié sur 64 Kio).
Alternatives écartées : aucun motif (jamais choisi) ; analyse complète dans `QueryCapability` pour tout XML.
Conséquences : un fichier XML ou gzip quelconque ouvert via WIC passe par notre `QueryCapability` (coût : lecture
et éventuellement décompression de 64 Kio). Un SVG commençant par des espaces ou un saut de ligne n'est pas
reconnu par WIC (rare ; pas de motif à position variable).

## 2026-12-10 — SVG : taille de rendu, polices, pile
Décision : rendu à la taille du document, grand côté limité à 4096 px ; polices de `%WINDIR%\Fonts` chargées une
fois par processus, seulement pour les documents avec du texte ; analyse et rendu sur un thread à pile de 16 Mio ;
imbrication limitée à 256.
Alternatives écartées : `resvg_options_load_system_fonts` (inclut le dossier de polices de l'utilisateur, coût à chaque
ouverture si non partagé) ; aucune police (texte invisible, fréquent dans les schémas) ; rendu sur le thread de
l'hôte (débordement de pile observé sous ASan avec 5000 niveaux de `<g>`).
Conséquences : petits SVG (icônes 16–48 px) rendus à leur taille : miniatures floues dans l'Explorateur tant que
`IWICBitmapSourceTransform` (rendu à la taille cible, §7.2) n'existe pas dans `core`.

## 2026-12-10 — DPX : écart avec CLAUDE.md §18 (« Log → linéaire »)
Contexte : §18 prévoit une conversion log → linéaire pour DPX ; l'agent `pro` a restitué les valeurs de code.
Décision : valeurs de code telles quelles pour l'instant (raisons ci-dessus) ; la conversion Cineon, avec ses paramètres
noir/blanc lus dans l'en-tête, reste à faire et est listée dans `PROGRESS.md`.

## 2026-12-10 — Images embarquées : une seule interface dans `core` (fusion raw + layers)
Contexte : les agents `raw` et `layers` ont chacun ajouté une interface de miniature (`Backend::embeddedImage(kind)`
et `Backend::thumbnail`).
Décision : on garde `Backend::embeddedImage(StreamReader&, EmbeddedImage::Thumbnail|Preview, ImageBuffer&)`
(miniature et aperçu, tout format de pixels) ; les backends PSD/ORA/KRA ne renvoient que `Thumbnail`.
`GetPreview` sans image embarquée garde `WINCODEC_ERR_UNSUPPORTEDOPERATION`.
Alternatives écartées : `Backend::thumbnail` (BGRA seulement, pas d'aperçu).
Conséquences : l'image embarquée n'est plus mise en cache par le décodeur (décodée à chaque appel ; WIC appelle
rarement deux fois). Le harnais de fuzzing appelle les deux.

## 2026-12-10 — RAW : développement 8 bits sRGB, motifs TIFF en attente
Contexte : fusion de `module/raw` (détails et proposition complète : `docs/notes/raw.md` §3 et §6).
Décision : développement complet LibRaw (balance des blancs de l'appareil, courbe sRGB, AHD, luminosité auto), sortie
32bppBGRA seulement ; un décodeur WIC par famille de marques ; miniature (plus petite ≥ 256 px) et aperçu (plus grand)
embarqués. Motifs `II*\0`/`MM\0*` ajoutés aux RAW basés sur TIFF (Nikon, Sony, DNG, Pentax, autres) : sans eux WIC ne
proposait jamais NEF/ARW/PEF/SRW à nos décodeurs (Bac à sable). Notre `QueryCapability` refuse un TIFF ordinaire :
vérifié au Bac à sable avec trois TIFF écrits par WIC (sans compression, LZW, ZIP 48 bits), toujours décodés par le
décodeur TIFF de Windows. Coût : chaque TIFF ouvert via WIC passe aussi par notre `QueryCapability` (lecture de
l'en-tête). Non vérifié : TIFF gros-boutiste (WIC n'en écrit pas), arbitrage avec l'extension Raw de Microsoft.
Questions ouvertes (à trancher par l'humain) : cocher `.dng` par défaut malgré le « DNG Decoder » intégré qui ne rend
que l'aperçu embarqué (852×640 au lieu de 4032×3024) ; sortie 16 bits en option.

## 2026-12-10 — Rythme de développement : cache binaire, preset `dev`, fuzzing long hors session
Contexte : les builds (bibliothèques recompilées, presets `dev` + `release`, Bac à sable) prenaient l'essentiel du temps.
Décision (humain) : cache binaire vcpkg explicite dans `tools/build.ps1` (`VCPKG_BINARY_SOURCES`, dossier local
`%LOCALAPPDATA%\vcpkg\archives` par défaut, déjà utilisé implicitement par vcpkg) ; pendant le développement, preset
`dev` seulement ; `release` et Bac à sable en fin de jalon ; fuzzing court (20 s) en session, fuzzing long en CI/la nuit.
Conséquences : un changement de configuration d'une bibliothèque (triplet, features) reste une recompilation.

## 2026-12-10 — CLAUDE.md raccourci, détail dans docs/
Contexte : CLAUDE.md (31 Ko) était chargé à chaque session et dans chaque sous-agent, ainsi que DECISIONS.md en
entier (règle 1) ; le projet consommait trop de crédits pour des tâches qui n'utilisent que 2 ou 3 sections.
Décision : CLAUDE.md garde §1, §2, §9, §19, un index et un résumé des règles de code (§4, §17) et de la façon de
travailler (preset `dev`, journaux filtrés, 2 sous-agents au plus, modèle selon la tâche). Les autres sections
sont copiées sans modification dans `docs/ARCHITECTURE.md` (§3–5, §12, §13), `docs/WINDOWS_INTEGRATION.md`
(§6–8, §17), `docs/INSTALLER.md` (§10), `docs/BUILD.md` (§11), `docs/TESTING.md` (§14), `docs/ROADMAP.md`
(§15, §18), `docs/REFERENCES.md` (§16), avec leurs numéros. Règle 1 : DECISIONS.md est consulté par sujet.
Alternatives écartées : supprimer des sections (perte d'information) ; renuméroter (casse les références
« CLAUDE.md §x » du code).
Conséquences : les références « CLAUDE.md §x » restent valables via l'index ; un agent lit le document de sa tâche.

## 2026-12-10 — Distribution : un seul WICKit.exe, modes Portable et Installer, installateur fait maison
Contexte : le paquet prévu (dossiers `app\`, `tools\`, `modules\`) aurait été diffusé en zip ; l'humain veut un
seul fichier à télécharger, sans zip intermédiaire, et que l'app puisse aussi rester portable.
Décision (humain) : `WICKit.exe` est l'app WinUI 3 publiée en un seul exécutable autonome qui contient la CLI et
les DLL des modules. Au premier lancement : mode **Portable** (seul le runtime — DLL, CLI, `install.json` — va dans
`C:\Program Files\WICKit\`) ou mode **Installer** (l'app y va aussi, avec un raccourci dans le menu Démarrer).
La CLI reste un exécutable séparé dans `tools\` (appelée par Paramètres › Applications pour désinstaller, utilisable
seule). Les DLL ne sont jamais enregistrées depuis le dossier de l'exe (stabilité ; dossier modifiable sans droits
d'administrateur). Tout exe lancé plus tard retrouve l'installation (entrée Applications → `install.json`) et
propose mise à jour, avertissement de version plus ancienne, retrait d'une ancienne installation ou nettoyage des
orphelins (`docs/INSTALLER.md` §10.4). Mode silencieux prévu pour winget.
Alternatives écartées : MSI/WiX (notre enregistrement — sauvegarde des valeurs d'autres programmes, choix par
extension — passerait de toute façon par la CLI en actions personnalisées : deux systèmes pour la même chose) ;
Inno Setup / NSIS (deuxième installateur et deuxième désinstalleur à côté de l'app, choix des formats en double) ;
MSIX (registre isolé : l'Explorateur ne verrait probablement pas nos décodeurs WIC — non vérifié dans la doc
Microsoft) ; enregistrer les DLL depuis le dossier de l'exe portable (miniatures cassées si l'exe bouge ; risque de
remplacement de DLL).
Conséquences : `INSTALLER.md` §10.1, §10.3, §10.4 réécrits. À faire : publication WinUI en un seul fichier (à tester),
extraction du runtime contenu dans l'exe, copie de l'app et raccourci (mode Installer), mode dans `install.json`,
avertissement de version plus ancienne, mode silencieux, retour arrière des fichiers. Signature de code : à décider.

## 2026-12-11 — EPS et AI : Ghostscript hors processus, jamais fourni ; PDFium pour l'AI compatible PDF
Contexte : `CLAUDE.md` §5 et §9 (Ghostscript seulement dans `vector_worker.exe`, `-dSAFER`, délai, arrêt forcé) ;
Ghostscript est sous AGPL.
Décision : Ghostscript n'est ni lié ni empaqueté : `gswin64c.exe` (version ≥ 10) est cherché sur la machine
(`WICKIT_GHOSTSCRIPT`, puis `<modules>\ghostscript\bin`, puis `Software\GPL Ghostscript\<version>\GS_DLL`
de HKCU puis HKLM) et lancé par `vector_worker.exe`, lui-même lancé par `img_vector.dll` dans un objet job
(arrêt à la fermeture, 2 processus, 1 Gio, restrictions d'interface, **10 s** puis `TerminateJobObject`).
Ghostscript reçoit `-dSAFER -dBATCH -dNOPAUSE -dNOPROMPT -dFIXEDMEDIA -sBandListStorage=memory`, un
environnement minimal (ni `GS_OPTIONS` ni `GS_LIB`), le dessin sur son entrée standard dans un contexte
`stopped` encadré comme un EPS inclus (BeginEPSF/EndEPSF). `formats.toml` : EPS `requires_external =
["ghostscript"]` (non enregistré sans Ghostscript) ; AI ne l'exige pas (la plupart des AI sont compatibles
PDF : PDFium de bblanchon/pdfium-binaries, sans V8 ni XFA, DLL en `/DELAYLOAD` chargée par chemin complet).
Sans Ghostscript, l'aperçu embarqué (TIFF DOS EPS, EPSI, miniature XMP) est l'image.
Alternatives écartées : lier `gsdll64.dll` (AGPL, et Ghostscript dans le processus hôte) ; fournir Ghostscript
(licence) ; lire l'aperçu WMF par GDI dans le processus hôte.
Conséquences : EPS dépend d'une installation de Ghostscript par l'utilisateur (`wickit fetch`, §10.2.3, à
venir) ; une miniature EPS coûte un démarrage du worker et de Ghostscript, et au plus 10 s.

## 2026-12-11 — Ghostscript : chemins de lecteur seulement, sources de confiance dans un processus élevé
Contexte : relecture de `feat/vector2`. Le chemin de `gswin64c.exe` vient de l'environnement ou de HKCU, que
tout processus non élevé du même utilisateur peut modifier ; or nos DLL tournent aussi dans des processus
élevés (boîte de dialogue d'ouverture d'une appli administrateur, `wickit install`). Un chemin UNC ferait un
accès réseau depuis un gestionnaire (§17).
Décision : seuls les chemins `X:\…` sont acceptés (recherche et worker). Dans un processus d'intégrité haute ou
plus (élevé, SYSTEM), la variable `WICKIT_GHOSTSCRIPT` (sauf `none`, qui ne fait que désactiver) et HKCU sont
ignorés : seulement `<modules>\ghostscript\bin` (Program Files) et HKLM.
Alternatives écartées : vérifier la signature Authenticode de `gswin64c.exe` (coût à chaque ouverture ; prévu
pour `wickit fetch`) ; ignorer HKCU partout (installations de Ghostscript « pour moi seul »).
Conséquences : un Ghostscript installé seulement pour l'utilisateur n'est pas utilisé par une appli élevée
(aperçu embarqué à la place) ; tests et fuzzers à lancer depuis un terminal non élevé.

## 2026-12-11 — EPS sans Ghostscript : `Initialize` ne lit que la taille de l'aperçu
Contexte : §7.1. Sans Ghostscript, `open()` (appelé par `QueryCapability` et `Initialize`) décodait l'aperçu
entier (TIFF, EPSI, JPEG XMP après une recherche sur 16 Mio), deux fois par ouverture WIC.
Décision : `open()` choisit la source (TIFF, sinon EPSI, sinon XMP) et ne lit que sa taille (en-tête TIFF/JPEG
par WIC, `%%BeginPreview` pour l'EPSI) ; les pixels sont décodés par `decode()`, qui vérifie la taille annoncée.
Même principe pour l'AI compatible PDF : `FPDF_GetPageSizeByIndexF` au lieu de `FPDF_LoadPage` (qui analyse le
contenu de la page).
Alternatives écartées : garder l'image décodée dans l'objet (deux décodages par ouverture WIC quand même).
Conséquences : un aperçu EPSI annoncé mais abîmé échoue au décodage au lieu de passer à la miniature XMP.

## 2026-12-11 — Niveaux de tests et exécution en parallèle
Contexte : 46 tests (bientôt plus) lancés un par un à chaque build, dont 19 fuzz de 20 s fixes : environ 15 min par
build `dev` complet, pour un retour utile surtout sur les tests e2e.
Décision : étiquettes CTest posées automatiquement d'après le nom (`unit`, `e2e`, `registration`, `fuzz` + module,
`cmake/WickitTesting.cmake`) ; `tools/build.ps1 -Tests quick|full|long|none` (défaut `quick`, sans fuzz) ;
`ctest -j` (un test par processeur, au plus un par 1,5 Go de RAM) ; durée des fuzz réglable (`WICKIT_FUZZ_SECONDS`) ;
les `DEPENDS` des fuzz deviennent des fixtures pour que `ctest -L fuzz` reconstruise le corpus de départ.
Alternatives écartées : réécrire chaque `add_test` des modules avec une fonction commune (beaucoup de conflits avec
les branches en cours pour le même résultat) ; lire la durée des fuzz dans une variable d'environnement via un script
d'enrobage (un processus de plus par fuzz, sortie moins lisible).
Conséquences : un nouveau test doit garder son propre dossier de travail et sa propre clé de registre, sinon
`RUN_SERIAL` ; le niveau `full` est exigé avant une fusion dans `main`, `long` en fin de jalon (§14.4).

## 2026-12-12 — Exe unique : paquet embarqué extrait dans %TEMP% et vérifié
Contexte : `WICKit.exe` doit contenir la CLI et les modules (§10.1), et la CLI doit tourner en administrateur pour
copier le runtime dans Program Files.
Décision : `package.zip` + `package.json` (SHA-256 par fichier) en ressources de l'app ; extraction dans un dossier
`%TEMP%` au nom aléatoire, vérification des empreintes à l'extraction puis juste avant chaque commande élevée ;
suppression à la fermeture et des restes au lancement suivant (fichier verrou pour ne pas toucher une autre instance).
L'état est toujours lu par la CLI installée quand il y en a une (§10.4) : le paquet embarqué sert à installer et
mettre à jour.
Alternatives écartées : extraire dans un dossier protégé par ACL (le propriétaire peut toujours renommer le dossier
depuis `%TEMP%`, gain faible) ; publier l'app avec les modules à côté (plus d'un fichier à télécharger).
Conséquences : il reste une fenêtre très courte entre la vérification et le démarrage élevé ; elle ne concerne qu'un
processus du même utilisateur, ce que Windows ne traite pas comme une frontière de sécurité (UAC). L'exe pèse
≈ 125 Mo (app WinUI autonome ≈ 90 Mo + paquet compressé).

## 2026-12-12 — Modes Portable / Installer, mode silencieux et retour arrière
Contexte : §10.1 prévoit deux modes et un mode silencieux ; une installation interrompue ne devait rien laisser.
Décision : le mode est une option de `runtime install` (`--app`) et vit dans `install.json` (`runtime.mode`,
`runtime.shortcut`, champs optionnels pour les anciens fichiers) ; l'app copiée fait partie de `runtime.files`,
donc `uninstall --all` la retire sans code en plus. Le raccourci va dans le menu Démarrer de tous les utilisateurs
(le runtime est dans Program Files, l'installation est déjà élevée). L'installation passe par la CLI du paquet
embarqué. Retour arrière limité aux fichiers ajoutés : un fichier remplacé n'est pas restauré (il faudrait une
copie de sauvegarde de tout le runtime) ; le message demande de relancer l'installation.
Alternatives écartées : raccourci dans le menu Démarrer de l'utilisateur (l'élévation peut se faire avec un autre
compte) ; sauvegarde complète avant mise à jour (lourd, et la mise à jour est idempotente).
Conséquences : le mode silencieux enchaîne `runtime install` et `install` dans un seul lot élevé ; à vérifier dans
le Bac à sable (raccourci, Applications, installation silencieuse).

## 2026-12-12 — Réduction rapide et métadonnées : ce qui reste à faire
Contexte : après `feat/hdr` (métadonnées, `IWICBitmapSourceTransform`, miniatures intégrées), plusieurs formats
n'ont ni réduction rapide ni métadonnées.
Décision : on ne fait plus que deux choses : la réduction rapide HEIF/AVIF (décodage réduit de libheif pour les
images en tuiles) et les métadonnées CR3/RAF (EXIF lu par LibRaw). Ce sont des formats courants et le travail est
court.
Alternatives écartées : FLIF (format abandonné, option d'échelle limitée aux fichiers entrelacés, libflif instable
au fuzz) ; PSD, EXR, DPX, XCF (pas de version réduite stockée : tout le fichier est lu de toute façon, la miniature
intégrée de PSD/EXR suffit) ; BPG (libbpg ne décode pas partiellement, sa miniature intégrée suffit).
Conséquences : ces formats restent marqués ➖ dans `docs/PROGRESS.md` ; à reprendre seulement si une mesure
montre un vrai problème de lenteur dans l'Explorateur.
## 2026-12-11 — Images intégrées, réduction et métadonnées des formats d'image
Contexte : miniatures lentes (décodage intégral) et volet Détails vide pour plusieurs formats.
Décision : (1) le cœur valide toute image intégrée sur ses pixels décodés (rapport d'aspect, taille, jamais plus grande que l'image principale) et ne se fie jamais aux tailles annoncées ; elle passe avant le décodage réduit quand elle est assez grande ; un indice de taille permet au décodeur JPEG de Windows de décoder à 1/2, 1/4 ou 1/8. (2) Repli : vignette JPEG de l'IFD1 EXIF. (3) Les formats sans EXIF (EXR, DPX, TGA, commentaire XCF) fabriquent un bloc EXIF via `exif::Builder` (texte assaini, plafond 64 Kio). (4) L'IPTC est transporté dans l'étiquette TIFF 33723. (5) JPEG XL : réduction par l'image DC seule quand la taille demandée est au plus 1/8.
Alternatives écartées : se fier aux dimensions de la vignette ; écrire un décodeur DCT maison ; réduction FLIF et métadonnées FLIF (à expérimenter, non faits).
Conséquences : `docs/PROGRESS.md` (tableau par format), `docs/notes/hdr.md`. Mapping IPTC vers les requêtes WIC à vérifier dans l'Explorateur.

## 2026-12-12 — Aperçu : dossier d'exemples en option, pas de dossier par défaut
Contexte : la page Aperçu ouvrait « Images » ; on ne voyait donc pas de quoi comparer avant/après activation.
Décision : l'Aperçu ouvre un dossier d'exemples (une image par extension, `exemples-<version>.zip` fait par `tools/make-samples-pack.ps1` à partir des sorties e2e et des RAW CC0 du corpus). Rien n'est téléchargé par défaut : un état vide propose « Installer les fichiers d'exemple… » (zip local ; téléchargement HTTPS seulement quand l'URL et le SHA-256 de `SamplesStore` seront renseignés) ; aucun sélecteur de dossier : l'Aperçu montre uniquement le dossier d'exemples et ne crée aucune vue Explorateur tant qu'il est absent. Installation dans `%LOCALAPPDATA%\WICKit\Exemples` sans élévation : SHA-256 vérifié, noms d'entrées plats et à extension d'image connue, tailles bornées, extraction à côté puis remplacement.
Alternatives écartées : embarquer les exemples dans l'exe (taille) ; garder le dossier Images par défaut.
Conséquences : pas d'hébergement décidé ; RAW limités à ~60 Mo (zip ~56 Mo ; certaines extensions RAW rares sans exemple), EPS sans exemple (aucun échantillon e2e valide conservé).

## 2026-12-12 — Décisions de l'utilisateur : HEIC, FLIF, X3F, SDK vidéo, signature, exemples
Contexte : choix laissés à l'humain (formats et distribution).
Décision :
- HEIC/BPG dans la version publique : traité avec la vidéo (décodeur HEVC de Windows via Media Foundation, installé
  comme composant externe) ; d'ici là, pas de HEVC dans `release`.
- FLIF : gardé, libflif à corriger ; **décoché par défaut** parce que non recommandé (format abandonné, bibliothèque
  fragile), pas parce que Windows le gère.
- Sigma X3F (`.x3f`) : ajouté si le support X3F de LibRaw s'active sans trop de travail ; **décoché par défaut**,
  activable à la main.
- Blackmagic RAW et RED : SDK téléchargés par l'utilisateur, même parcours que Ghostscript (avec la vidéo).
- Pas de signature de code.
- Paquet d'exemples : hébergé sur GitHub (dépôt à créer) ; l'app le télécharge elle-même, sans demander de fichier
  ni d'emplacement ; en attendant, source locale.
Alternatives écartées : livrer le décodeur HEVC FFmpeg (brevets) ; retirer FLIF ; certificat de signature (coût).
Conséquences : `formats.toml` (défauts FLIF/X3F), page Composants externes générique (Ghostscript puis SDK).

## 2026-12-12 — App : proposition d'installation à l'ouverture, page État refaite, extensions du Store, exemples automatiques
Contexte : le dialogue Portable / Installer n'apparaissait que sur la page État ; la page État mélangeait diagnostic et actions avec du jargon ; les extensions Microsoft du Store (HEIF, WebP…) restent actives sous WICKit sans que l'utilisateur le sache ; l'installation des exemples demandait un fichier zip.
Décision :
- Le dialogue s'affiche à l'ouverture (`MainWindow`), une fois par lancement, sans condition de page, jamais en mode silencieux ; il n'est montré que pour un exe avec paquet embarqué quand rien n'est installé. Le choix est exécuté par la page État. « Plus tard » reste possible, et l'installation reste proposée dans État.
- État : résumé en tête (installé, mode, version, formats actifs, calculés par `StatusSummary`), actions groupées par but, bannières regroupées (une seule pour toutes les anciennes installations), « runtime », « paquet » et « DLL » remplacés par « décodeurs », « fichiers d'installation » ; détails techniques repliés.
- Extensions du Store : liste limitée aux noms exacts relevés avec `Get-AppxPackage` ; désinstallation par `PackageManager.RemovePackageAsync` pour l'utilisateur courant, après confirmation qui dit ce qui cesse de fonctionner et quand WICKit prend le relais (déduit de `wic_choice` / `windows_decoder` de la CLI). Les paquets vidéo ne prétendent jamais qu'WICKit les remplace (miniatures et propriétés seulement). Aucune élévation ; la couche `IPackageSource` est remplacée par un faux dans les tests, aucun paquet réel n'est retiré en test.
- Exemples : plus de sélecteur de fichier. Source : URL GitHub (constante `SamplesStore.DownloadUrl`, vide tant que la release n'existe pas), sinon `exemples-<version>.zip` avec son `.sha256` (obligatoire) à côté de l'exe puis dans `builds\app` au-dessus de l'exe ou du dossier de travail (builds de développement). Sans source, bouton grisé avec une phrase claire. Barre de progression (téléchargement 70 %, extraction 30 %).
Alternatives écartées : garder le choix manuel du zip en secours (l'utilisateur le refuse) ; désinstaller les paquets Appx avec élévation ou pour tous les utilisateurs ; deviner des extensions couvertes par chaque paquet (seules les données de la CLI sont utilisées).
Conséquences : tant que la release GitHub n'existe pas, les exemples ne s'installent que depuis un build de développement ou un zip posé à côté de l'exe ; l'URL et le SHA-256 de `SamplesStore` restent à renseigner. La liste des paquets connus est à compléter à la main si Microsoft en publie d'autres.
## 2026-12-12 — FLIF : deux défauts de libflif corrigés, décoché par défaut ; X3F activé (LibRaw), décoché par défaut
Contexte : décisions de l'utilisateur du même jour (FLIF gardé et corrigé, décoché ; X3F ajouté si peu de travail). Le
fuzz `web.flif.fuzz` plantait par intermittence (`donnees/fuzz-hdr/flif-crash-1.flif`) ; un fuzz de 10 minutes a trouvé d'autres cas.
Décision :
- FLIF : deux correctifs dans `ports/libflif` (détail et fichiers de régression : `docs/notes/web.md`). `0001` : le plan Y/alpha
  était converti en `Plane<alpha_t>` sans vérifier son type réel (lecture hors bornes) ; `dynamic_cast` et refus du fichier.
  `0002` : `read_chunk` dimensionnait un tampon d'après la longueur lue dans le fichier (allocation de téraoctets) ; lecture
  octet par octet, refus à la fin des données. Corpus de régression versionné `tests/regression/flif/` (20 fichiers, 24 Ko), joué
  par `web.flif.regression.unit` et en tête de `web.flif.fuzz`. Le harnais borne maintenant pixels × images. Fuzz de 600 s
  (6 processus, ASan) après correctifs : aucun plantage, aucun dépassement mémoire. `formats.toml` : FLIF `default = false`
  (non recommandé), reste cochable.
- X3F : activé. Le support X3F de LibRaw 0.22.3 est présent dans les sources et s'active par `-DENABLE_X3FTOOLS=ON` : port
  overlay `ports/libraw` (copie du port vcpkg, une ligne ajoutée), nouveau format `raw_sigma` (`.x3f`, motif `FOVb`,
  `default = false`), famille `RawFamily::Sigma` (Sigma et Polaroid). Échantillon CC0 raw.pixls.us ajouté au corpus
  (`sigma_dp1.x3f`, SHA-256 vérifié par `fetch_raw.ps1`), couvert par `raw.e2e` et le fuzz raw.
Alternatives écartées : correctif amont FLIF (projet archivé) ; garder `.x3f` dans `raw_other` (défaut coché) ; ne pas faire X3F.
Conséquences : un nouveau port overlay à rebaser si la baseline vcpkg change ; le code X3F de LibRaw (BSD, Roland Karlsson)
est lié dans `img_raw.dll` ; `THIRD_PARTY_NOTICES.md` à jour. Les `.x3f` ne sont décodés que si l'utilisateur coche X3F.

## 2026-12-12 — Pack d'icônes : logos fournis, fichiers `.ico` dans `icons\`, option explicite
Contexte : le jalon 3 prévoyait des icônes générées par script (§6.4). L'utilisateur a fourni 33 logos PNG (dont jpeg et png, non utilisés).
Décision :
- Logos importés dans `assets/icons/source/`, `tools/make-icons.py` produit les `.ico` multi-tailles (16 à 256) dans `assets/icons/ico/` ; les `.ico` sont versionnés (pas de Python à la compilation). Correspondance par le champ `icon` de `formats.toml` (+ `icon_overrides`), contrôlée par `check_formats.py`.
- Livraison en fichiers `.ico` dans `icons\` (paquet, exe unique, runtime) plutôt qu'en ressources d'une `wickit_icons.dll` : pas de cible de compilation ni de ressources à générer, les `.ico` se remplacent sans recompiler (l'utilisateur peut changer un logo), une DLL de plus n'apporte rien (l'Explorateur charge aussi bien un `.ico` : `DefaultIcon` accepte un chemin de `.ico`). Contrepartie : un chemin de fichier dans le registre, mis à jour par `runtime install` ; l'icône disparaît si le dossier est supprimé à la main.
- Enregistrement seulement sur demande (`install --icons`, réglage de l'app), jamais par défaut ; une icône n'est fournie que si Windows n'en affiche aucune et si l'extension n'a pas de programme associé ; état et sauvegardes dans `install.json` (`icons`, propriétaire `@icons`), restitution identique.
Alternatives écartées : icônes générées par script (remplacées par les logos) ; DLL de ressources ; `SystemFileAssociations` (non documenté) ; remplacer l'association par défaut d'un programme sans icône (ce serait voler l'ouverture des fichiers).
Conséquences : à vérifier dans le Bac à sable (voir `docs/MANUAL_TESTS.md`) : rendu réel dans l'Explorateur (tailles, thème sombre), `SHChangeNotify` sans redémarrage, cas d'une extension déjà associée.

## 2026-12-12 — HEIF/AVIF : réduction par tuiles sans gain de temps ; métadonnées CR3 et RAF lues par nos analyseurs
Contexte : décision de l'utilisateur du même jour : pour la réduction rapide (`IWICBitmapSourceTransform`) et les métadonnées, il ne
reste que HEIF/AVIF (réduction) et CR3/RAF (EXIF/XMP du volet Détails) ; les autres formats sont laissés.
Décision :
- HEIF/AVIF : `decodeReduced` pour les images en tuiles seulement (décodage tuile par tuile, moyenne par blocs entiers dans l'image
  réduite) ; E_NOTIMPL pour une image d'un seul tenant. Mesuré : pas de gain de temps (AV1/HEVC n'ont pas de décodage partiel
  ni à échelle réduite, toutes les tuiles sont décodées) ; gain de mémoire seulement. Gardé pour cette raison, documenté sans
  l'embellir (`docs/notes/heif.md`). Au passage `strict_decoding` activé : une tuile manquante n'est plus remplie en gris.
- CR3 : boîtes `CMT1` / `CMT2` / `CMT4` (IFD0, Exif, GPS) et `uuid` XMP lues par un analyseur maison ; RAF : APP1 du JPEG intégré. Pas
  de passage par LibRaw (il ne donne pas les structures EXIF brutes de façon exploitable par le core). Analyseurs bornés, couverts par `fuzz_raw`.
Alternatives écartées : simuler une réduction en décodant tout puis en moyennant (aucune économie) ; décoder les tuiles en parallèle
(sûreté de libheif non garantie) ; métadonnées via les champs de LibRaw (incomplètes : pas de GPS, d'XMP ni des balises brutes).
Conséquences : la miniature d'un HEIC/AVIF reste rapide grâce à l'élément `thmb` ; sans lui, une grille coûte autant qu'avant.


## 2026-12-12 — Remplacement d'icônes sur demande, menu « Convertir » et `wickitconvert.exe`
Contexte : l'utilisateur veut pouvoir imposer notre icône là où un programme (Adobe pour PSD) en fournit déjà une, et convertir
en PNG/JPEG depuis l'Explorateur. Défaut inchangé : ne jamais remplacer.
Décision :
- Remplacement = réécriture de la valeur `DefaultIcon` du ProgID effectif (sauvegarde exacte, restauration seulement si la valeur
  n'a pas changé), jamais de l'association ni de `UserChoice` (hachage protégé, non documenté). Demande gardée dans `install.json`
  (`icons.replace`) pour que les changements de modules la réappliquent ; sans l'option le choix précédent reste.
  Limites (icône partagée par ProgID, HKCU prioritaire, icônes de paquet) dans `WINDOWS_INTEGRATION.md` §6.4.
- Menu : verbes statiques sous `SystemFileAssociations\<ext>\shell`, clés à nous supprimées en entier ; pas de gestionnaire COM
  (`IExplorerCommand`) pour garder un enregistrement réversible sans DLL dans l'Explorateur.
- Les verbes lancent `wickitconvert.exe` (sous-système Windows, sans console) plutôt que `wickit.exe` (fenêtre console par fichier).
- Conversion : encodeurs Windows ; HDR écrêté après courbe sRGB (pas de compression de tons) ; orientation Exif appliquée aux pixels ;
  pas d'Exif en PNG (encodeur Windows) ; nom de sortie unique créé en exclusivité.
Alternatives écartées : écrire `UserChoice` ou changer l'association (vole l'ouverture, impossible sans le hachage) ; encodeurs
maison ; `IExplorerCommand` (menu Windows 11 moderne : DLL COM de plus dans l'Explorateur, enregistrement par package).
Conséquences : sous Windows 11 les verbes statiques sont probablement dans l'ancien menu (à observer) ; sélection limitée à 15 fichiers.

## 2026-12-12 — Propriétés : pas de gestionnaire maison, mais les listes de détails
Contexte : demande de colonnes et propriétés (dimensions, profondeur, résolution, appareil, objectif, date de prise de vue,
exposition, ISO, focale) dans l'Explorateur, avec recherche. Relevé : le gestionnaire photo de Windows (`{a38b883c-…}`),
déjà écrit sous `PropertySystem\PropertyHandlers\<ext>`, est documenté comme valable pour tout format WIC à conteneur TIFF
ou JPEG, et nos trames exposent leurs métadonnées en structure TIFF (`ContainerAssociations`). Il fournit donc déjà ces
propriétés (décodeur WIC → dimensions, profondeur, résolution ; métadonnées → appareil, exposition…). Ce qui n'était pas fait :
les listes `FullDetails`, `PreviewDetails`, `InfoTip`, `ExtendedTileInfo` par extension (décision du 2026-12-09 : « à revoir
après le test manuel »).
Décision : pas de `IPropertyStore` maison ; écriture des quatre listes sous `SystemFileAssociations\<ext>` pour les formats
d'image, avec le contenu de celles de JPEG XL chez Microsoft. Pas d'option : c'est de l'affichage sur nos propres
extensions, sauvegardé et restauré comme tout autre valeur d'extension, et il serait incohérent d'enregistrer le décodeur
sans les propriétés qu'il rend lisibles ; une case de plus à cocher ne servirait à personne. `wickit props` (lecture par
le système de propriétés du Shell) permet de vérifier ce que l'Explorateur verra.
Alternatives écartées : gestionnaire `IPropertyStore` + `IInitializeWithStream` (double emploi, deuxième code qui analyse des
fichiers non fiables dans l'Explorateur, lecture seule donc sans bénéfice) — à reprendre seulement si le test manuel montre une
propriété que le gestionnaire de Windows ne lit pas pour un de nos formats, par exemple un conteneur non TIFF ; option CLI/app.
Conséquences : une extension qui avait déjà ses listes (par exemple `.arw` avec l'extension Raw de Microsoft) les voit
remplacées pendant l'installation (sauvegarde puis restauration à la désinstallation). Ordre de recherche des listes non
documenté par Microsoft : à observer (`docs/MANUAL_TESTS.md`).

## 2026-12-12 — Page Formats (cartes/liste, composant requis) et page « Icônes et aperçu »
Contexte : retours d'usage : trop de texte, composant Ghostscript visible seulement après avoir coché EPS, options d'icônes cachées dans Paramètres, « Appliquer » sans runtime copié ne passait pas par l'assistant.
Décision : (1) Formats : affichage Cartes/Liste mémorisé (`app-settings.json`), boutons icône « Tout sélectionner / désélectionner », sélection recommandée pré-cochée à la première ouverture seulement si aucun format n'est activé (changements en attente). (2) Pièce de puzzle rouge/verte d'après `requires_external` / `external_missing` de `status` : sur la carte dès qu'un format en dépend, et sur chaque extension concernée seulement quand les autres extensions de la carte n'en dépendent pas ; seul EPS en dépend dans `formats.toml` (l'AI PDF non ; l'AI PostScript ancien en a besoin à l'exécution mais l'extension est la même, donc non signalé). (3) Appliquer sans runtime copié : `runtime install --from <paquet>` (mode portable) puis `install`, dans le même lot élevé : une autorisation. (4) Page « Icônes et aperçu » : options d'icônes déplacées de Paramètres ; `install --icons --icons-exclude=…` mémorisé dans `install.json` (`icons.excluded`), appliqué aux mises à jour ; `status` expose `has_icon` par extension pour lister toutes celles qui ont un logo. L'icône ne s'affiche que sans miniature : dit dans la page.
Alternatives écartées : une commande élevée par case cochée ; deviner l'AI PostScript d'après le contenu du fichier.
Conséquences : les choix d'icônes sont aussi gardés dans `app-settings.json` quand le pack est désactivé.

## 2026-12-12 — Rotation sans perte : valeur d'orientation seulement, structure TIFF classique seulement
Contexte : « Faire pivoter » de l'Explorateur n'est pas documentée par Microsoft ; nos formats n'ont pas d'encodeur WIC.
Décision : `wickit rotate FILE --left|--right|--180|--flip-h|--flip-v` change la valeur d'orientation (étiquette 274 de
l'IFD0, plus le chiffre de `tiff:Orientation` du paquet XMP) des fichiers à structure TIFF classique (en-tête `II*\0` ou
`MM\0*`, IFD0 avec l'entrée d'orientation déjà présente) : NEF, ARW, DNG, PEF, SRW, 3FR, TIFF… Composition des 8 valeurs par
matrices 2×2 (testée : quatre quarts de tour = identité, gauche annule droite). Écriture : copie à côté, modification de 2
octets, relecture et vérification, `ReplaceFileW` ; fichier en lecture seule refusé ; jamais d'écriture en place.
Refusés sans toucher au fichier : JPEG XL (orientation dans l'en-tête binaire du flux de code), HEIF et CR3 (boîtes ISO BMFF :
ajouter `irot`/`imir` déplace des offsets `iloc`), RAF, CRW, ORF, RW2, BigTIFF (structures propres), fichier sans entrée
d'orientation (en ajouter déplace des données), tout fichier dont une valeur ou un décalage sort des bornes.
Alternatives écartées : encodeur WIC maison ou réécriture des pixels (perte, risque de corruption) ; modifier `irot` des HEIF
déjà munis de la boîte (possible mais le gain est faible et la base de fichiers de test absente) ; verbe de menu contextuel
« Faire pivoter » (la commande de l'Explorateur porte déjà ce nom et son comportement n'est pas documenté : à observer d'abord).
Conséquences : nos décodeurs RAW appliquent l'orientation lue dans le fichier (LibRaw) : le résultat est visible dans
l'Explorateur après vidage du cache de miniatures. Les valeurs d'orientation propres au constructeur (MakerNote) ne sont pas
modifiées : un logiciel qui ne lirait que celles-là verrait l'ancienne orientation.

## 2026-12-12 — Assistant de premier lancement, version unique, actions d'État dynamiques, extensions du Store
Contexte : le dialogue Installer/Portable par-dessus Formats ne disait pas ce qui change dans Windows et n'activait aucun format ; les versions (CMake 0.1.0, app 0.3.0) divergeaient et déclenchaient de faux messages « plus ancienne/récente ».
Décision : page plein écran avant l'interface (Accueil, Mode, Formats, Résumé) avec une seule élévation pour tout, aucune pour Portable + Passer ; version lue depuis `project(VERSION)` du CMake par l'app, test pour `vcpkg.json` et `registration.h` ; comparaison SemVer ; page État dynamique (Installer / Mettre à jour avec les deux versions, `--app` seulement pour un exe plus récent en mode Installer) ; liste de toutes les extensions Store connues, « Obtenir dans le Store » (identifiants vérifiés sur apps.microsoft.com) et « Tout désinstaller » limité aux extensions d'image entièrement remplacées.
Alternatives écartées : garder le dialogue (trop pauvre) ; copier la version dans trois fichiers à la main ; proposer WebP et RAW dans le Store (WICKit les gère) ; retirer HEVC avec le reste (nécessaire pour HEIC).
Conséquences : `AppSettings.WelcomeDone` ; un exe plus ancien ne remplace jamais l'app installée ; sans identifiant de fiche vérifié, on ouvre une recherche Store par nom (extension d'encodage H.264).

## 2026-12-12 — Le projet s'appelle WICKit (ancien nom OmniCodec)
Contexte : le nom « OmniCodec » est déjà utilisé, notamment par une app Windows de codec audio (knsm2m/OmniCodec) et par un codec audio de recherche (arXiv 2603.20638, mars 2026) ; aucune app ni marque « WICKit » n'a été trouvée (proches : la marque WIKIT, classe 042, et Apache Wicket).
Décision : tout le dépôt est renommé, noms de fichiers et contenu : app `WICKit.exe`, CLI `tools\wickit.exe`, `wickitprobe`, `wickitconvert`, espaces de noms C# `WICKit.*`, C++ `wickit::`, préfixes CMake `wickit_`/`WICKIT_`, dossiers `C:\Program Files\WICKit` et `%LOCALAPPDATA%\WICKit`, clés de registre. Les GUID (CLSID des décodeurs) ne changent pas.
Alternatives écartées : garder OmniCodec (confusion avec une app Windows existante) ; Codexel, Pixora, Prisma Codecs (choix de l'utilisateur : WICKit).
Conséquences : une installation « OmniCodec » existante n'est pas reconnue par WICKit : la désinstaller avec l'ancienne version avant d'installer WICKit. Les commentaires des ports vcpkg de superposition (`ports/`) gardent l'ancien nom, pour ne pas recompiler FFmpeg, libheif, LibRaw, resvg et les autres. Le dossier de travail local garde son nom. Une vérification des marques sur les bases officielles (INPI, EUIPO, USPTO) reste à faire avant publication.

## 2026-12-12 — Dépôt Git en SHA-256
Contexte : le dépôt GitHub `Bastian-Noel/WICKit` a été créé avec le format d'objets SHA-256 ; le dépôt local était en SHA-1 et GitHub refuse de mélanger les deux.
Décision (choix de l'utilisateur) : le dépôt passe en SHA-256 (historique converti par `git fast-export` puis `git fast-import` dans un dépôt `git init --object-format=sha256` ; contenu identique, identifiants de commit nouveaux). Les workflows n'utilisent plus `actions/checkout`, qui ne sait pas cloner un dépôt SHA-256 (actions/checkout#1843, ouvert) : `git init --object-format=sha256`, `git fetch --depth=1 origin <ref>`, `git checkout --detach FETCH_HEAD`.
Alternatives écartées : recréer le dépôt GitHub en SHA-1 (recommandé, refusé par l'utilisateur).
Conséquences : Git 2.29 ou plus est nécessaire pour cloner ; certains outils (GitHub Desktop, extensions d'éditeur, anciennes intégrations) peuvent ne pas ouvrir le dépôt ; les autres services GitHub sont à vérifier au premier envoi. L'ancien dépôt SHA-1 (avec ses branches de travail et `backup/pre-linear-history`) est gardé hors du dépôt, dans `git-sha1-backup`.

## 2026-12-12 — « Ouvrir avec » redirigé vers la Visionneuse de photos Windows
Contexte : l'app Photos de Windows 11 n'ouvre pas nos formats (liste d'extensions figée par Microsoft) ; l'ancienne Visionneuse de photos Windows les ouvre par WIC (`rundll32.exe …\PhotoViewer.dll, ImageView_Fullscreen <fichier>`). L'utilisateur veut que WICKit apparaisse dans « Ouvrir avec » de tous les formats d'image activés.
Décision : un ProgID à nous, `WICKit.Image` (`shell\open\command` = `"<exe>" "%1"`), et la valeur `WICKit.Image` dans `HKCR\.ext\OpenWithProgids` des extensions d'image (voie documentée et « préférée » par Microsoft ; `Applications\WICKit.exe\SupportedTypes` non écrit). Jamais le programme par défaut ni `UserChoice`. Mode Installer seulement (chemin de l'exe stable), activé par défaut, désactivable (`uninstall --open-with`, mémorisé dans `install.json` : `openWithOff`). Au lancement avec un fichier, `Program.Main` écrit à la main (`DISABLE_XAML_GENERATED_MAIN`) lance la visionneuse et quitte avant WinUI ; le chemin est passé sans guillemets (rundll32 donne le reste de la ligne tel quel : vérifié avec des espaces) ; point d'entrée isolé (`PhotoViewerLauncher`) pour le remplacer par une visionneuse WICKit.
Alternatives écartées : un ProgID par extension (le pack d'icônes en a déjà un ; un seul suffit ici) ; `Applications\WICKit.exe\SupportedTypes` en plus (second jeu de clés à nettoyer, non requis) ; `FriendlyTypeName` (Microsoft veut une chaîne indirecte, WICKit n'a pas de ressource de chaîne) ; devenir le programme par défaut ; entrée en mode Portable.
Conséquences : `ImageView_Fullscreen` n'est pas documentée par Microsoft et la visionneuse peut manquer sur un Windows épuré (message proposant d'ouvrir le dossier) ; l'apparence réelle dans l'Explorateur de Windows 11 reste à observer (`docs/MANUAL_TESTS.md`).

## 2026-12-12 — Logos et exception GPL pour les composants Microsoft
Contexte : deux points de `docs/LICENSING.md` § 7 restaient ouverts au moment de rendre le dépôt public.
Décision (auteur) : les logos de `assets/icons/source` ont été créés par l'auteur de WICKit et sont publiés sous la licence du projet ; une permission supplémentaire GPL-3.0 § 7 (`LICENSE-EXCEPTION.md`) autorise la distribution avec le Windows App SDK, WinUI 3 et le runtime .NET.
Alternatives écartées : retirer ou remplacer les logos ; distribuer l'exe sans exception (non strictement conforme à la GPL).
Conséquences : du code tiers sous GPL sans cette permission ne peut pas entrer dans l'app sans l'accord de son auteur.

## 2026-12-12 — README court, documentation publique dans le wiki GitHub
Contexte : le README rassemblait tout ; l'utilisateur veut une vitrine courte et une documentation par catégories.
Décision : README (anglais) et README.fr.md courts : bandeau, badges, points forts, cartes d'avancement, démarrage rapide, liens. La documentation publique est dans le wiki GitHub (anglais) : accueil, puis pages Get started / How it works / Project / Develop. Les spécifications détaillées restent dans `docs/` (français). Images générées par `tools/readme/make_banner.py` (bandeau) et `tools/readme/make_status.py` (cartes SVG, comptes tirés de `formats.toml`, bloc STATUS à mettre à jour à chaque version).
Police du titre : Varial Two Ultra (Paavola Type Studio, licence commerciale, « Not for desktop use ») ; le fichier de police n'est pas dans le dépôt, seule l'image rendue l'est. L'auteur détient une licence de la police qui couvre cet usage (confirmé le 2026-12-12).
Alternatives écartées : tout dans le README ; GitHub Pages.
Conséquences : mettre à jour le bloc STATUS et régénérer les images à chaque version ; le wiki est un dépôt git séparé (`WICKit.wiki.git`).

## 2026-12-12 — CI découpée et déclenchée par chemins ; release manuelle
Contexte : chaque envoi (même un README) relançait la compilation Windows complète, annulée à l'envoi suivant : elle
n'a jamais fini et n'a donc jamais rempli le cache vcpkg ; elle envoyait aussi le paquet `dev` (Debug + ASan) pour rien.
Décision : `ci-native.yml` (codecs) et `ci-app.yml` (C#) filtrés par chemins ; pas d'annulation sur `main`, seulement
sur les pull requests ; cache enregistré depuis `main` seulement ; plus d'artefact `dev` ; résultats C# joints en
cas d'échec seulement. `release.yml` manuel (étiquettes `vX.Y.Z[-suffixe]`) ; la première bêta est fabriquée sur la
machine de développement et vérifiée dans le Bac à sable.
Alternatives écartées : une action tierce de filtrage par chemins (`dorny/paths-filter`) : dépendance de plus pour le
même résultat.
Conséquences : les changements de documentation ne consomment plus de minutes ; le badge CI devient deux badges.

## 2026-12-12 — Application en six langues (en, fr, es, de, it, pt)
Contexte : tous les textes de l'application étaient écrits en français, en dur dans le XAML et le C#. Demande : anglais, français, espagnol, allemand, italien, portugais ; langue de Windows par défaut, anglais si elle n'est pas dans la liste ; choix possible dans Paramètres.
Décision : **fichiers `.resx` + `ResourceManager`** (`ui/src/WICKit.Core/Resources/Strings.resx` = anglais, langue de référence et neutre de l'assembly ; `Strings.fr.resx`, `.es`, `.de`, `.it`, `.pt`). Une classe `Loc` (Core) lit les textes (`Get`, `Format` avec `{0}`, `Plural` avec les clés `_One` / `_Other`) ; en XAML, l'extension de balisage `{local:Loc Key=…}` (WICKit.App). Les textes qui viennent de la logique (Core : messages, familles de formats, badges, assistant, Store) passent par la même classe, donc ils sont traduits eux aussi et testables sans fenêtre. Les assemblies satellites (`fr/WICKit.Core.resources.dll`…) sont intégrées dans l'exe unique par `PublishSingleFile` (vérifié sur l'exe publié, voir `docs/notes/ui.md`).
Langue : `Languages.Resolve` prend le choix forcé des Paramètres (`AppSettings.Language`, vide = automatique), sinon la première langue de la liste « langue d'affichage de Windows puis langues préférées » qui fait partie des six, en comparant la langue sans la région (fr-CA → fr, pt-BR → pt, de-CH → de), sinon l'anglais. Choisie au démarrage ; changer de langue demande de relancer l'app (bouton « Redémarrer maintenant » : le nouveau processus attend la fin de l'ancien avant de toucher au paquet extrait).
Portugais : **portugais du Brésil** (terminologie Microsoft pt-BR : « Configurações », « Aplicativos », « arquivo », « menu Iniciar »), code `pt` ; c'est la variante de la grande majorité des lecteurs et un lecteur du Portugal comprend sans gêne. Un fichier `pt-PT` pourra s'ajouter plus tard sans changer le mécanisme (la correspondance se fait sur `pt`, il faudrait alors distinguer la région).
CLI : `wickit.exe` et son JSON ne sont pas traduits (`docs/CLI_JSON.md` : messages en français). L'app traduit à partir des **codes** (erreurs `signature_invalid`, `timeout`…, sévérité et codes du diagnostic, états) ; un message libre de la CLI n'est affiché tel quel que lorsque l'app est en français, sinon l'app montre son propre texte (limite connue : le détail technique libre n'apparaît pas dans les autres langues).
Alternatives écartées : `.resw` + `ResourceLoader` (MRT) — demande un `resources.pri` à côté de l'exe, donc plus d'exe unique, et ne sert pas la logique de Core ; `x:Uid` ; tout en JSON maison (rien ne vérifie les fichiers à la compilation).
Conséquences : toute nouvelle phrase = une clé dans les six fichiers (le test `LocalizationResourcesTests` échoue sinon : mêmes clés, mêmes `{n}`, clés utilisées dans le code/XAML présentes) ; les noms de formats, extensions, produits et chemins ne se traduisent pas ; les textes allemands plus longs sont vérifiés sur captures (barre du haut de la page Formats, boutons, cartes).
