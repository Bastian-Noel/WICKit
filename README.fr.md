<p align="center"><img src="assets/branding/wickit-logo.png" alt="Logo de WICKit" width="160"></p>

# WICKit

[![Licence : GPL-3.0-or-later](https://img.shields.io/badge/licence-GPL--3.0--or--later-blue.svg)](LICENSE)
![Plateforme : Windows 10/11 x64](https://img.shields.io/badge/plateforme-Windows%2010%20%7C%2011%20x64-0078d4.svg)
[![CI](https://github.com/Bastian-Noel/WICKit/actions/workflows/ci.yml/badge.svg)](https://github.com/Bastian-Noel/WICKit/actions/workflows/ci.yml)

*English: [README.md](README.md)*

**Prise en charge native sous Windows des formats d'image que Windows n'ouvre pas.** WICKit ajoute des décodeurs
WIC : HEIC/AVIF, WebP, JPEG XL, RAW d'appareil photo, OpenEXR, PSD, SVG, TGA et bien d'autres s'affichent en
**miniatures et métadonnées dans l'Explorateur** et s'ouvrent dans **Photos, Paint, Office** et toute application basée
sur WIC. Il ne remplace jamais ce que Windows gère déjà bien (JPEG, PNG…) : chaque format ajouté est facultatif et
peut être désactivé, et la désinstallation rétablit le registre à l'identique.

> **État : 0.3.0, préversion.** Les décodeurs de 36 formats d'image sont écrits et testés (unitaires, de bout en bout,
> fuzzing, Bac à sable Windows). Les miniatures de l'Explorateur demandent encore une validation manuelle plus large sur
> de vraies machines, les miniatures vidéo ne sont pas écrites, et l'application d'installation a surtout été testée dans
> le Bac à sable. Voir [État et feuille de route](#état-et-feuille-de-route).

## Fonctions

- **Décodeurs WIC** pour 36 formats d'image en sept modules (voir [Formats pris en charge](#formats-pris-en-charge)) :
  miniatures, volet de détails, métadonnées EXIF/XMP/IPTC, aperçus intégrés, profils de couleur, images HDR/flottantes,
  animations (en images).
- **Un seul fichier à télécharger : `WICKit.exe`.** Une application WinUI 3 qui contient l'outil en ligne de commande
  et les codecs. On choisit les familles ou les extensions voulues, on voit ce que Windows gère déjà, on prévisualise
  le résultat dans une vraie vue de l'Explorateur, on installe ou on désinstalle.
- **Mode Portable ou Installer.** *Portable* : l'application reste où on la met ; seuls les codecs vont dans
  `C:\Program Files\WICKit`. *Installer* : l'application est installée aussi, avec un raccourci du menu Démarrer et
  une entrée dans Paramètres › Applications.
- **Réversible.** Les clés de registre sont sauvegardées avant modification et restaurées à la désinstallation ; les
  formats que Windows décode déjà ne sont pas touchés sauf demande.
- **Durci contre les fichiers non fiables.** L'Explorateur ouvre chaque fichier qu'il affiche : chaque décodeur est
  fuzzé, testé avec AddressSanitizer, borné en mémoire et en taille, et le PostScript (EPS) tourne hors processus.
  Voir [Sécurité](#sécurité).
- **Scriptable.** `wickit.exe` fait tout le travail (sortie `--json`) et c'est lui que l'application appelle ;
  installation silencieuse pour les outils de déploiement.
- **Icônes de types de fichier** pour les formats qui n'en ont pas (sur demande).

## Formats pris en charge

| Module | Formats (extensions) | Bibliothèque |
|---|---|---|
| **legacy** | TGA (`.tga .icb .vda .vst`), PCX, XPM, PBM/PGM/PPM/PAM (`.pbm .pgm .ppm .pnm .pam`) | écrits dans le dépôt |
| **web** | WebP, JPEG XL, FLIF (`.flif`, décoché par défaut : format abandonné) | libwebp, libjxl, libflif |
| **heif** | AVIF ; HEIC/HEIF (`.heic .hif .heif`) et BPG demandent un décodeur HEVC (voir la note) | libheif, dav1d |
| **raw** | Canon (CR2/CR3/CRW), Nikon, Sony, Olympus, Fujifilm, Panasonic/Leica, Pentax, Adobe DNG, Samsung, Hasselblad, Mamiya, Leaf, Kodak, Phase One, Epson, Sigma X3F (décoché par défaut) | LibRaw |
| **pro** | OpenEXR, JPEG 2000 (`.jp2 .jpf .jpx .j2k .j2c`), DPX, Radiance HDR (`.hdr .rgbe .pic`) | OpenEXR, OpenJPEG |
| **layers** | Photoshop PSD/PSB, GIMP XCF, Krita KRA, OpenRaster ORA (image composite) | dépôt, minizip-ng, libspng |
| **vector** | SVG/SVGZ ; AI (compatible PDF, page 1) ; EPS (demande [Ghostscript](https://ghostscript.com/), installé par vos soins) | resvg, PDFium |

Notes :

- **HEIC, HEIF et BPG** reposent sur le codec HEVC, couvert par des brevets. Le paquet public **ne contient aucun
  décodeur HEVC logiciel** ; ces formats ne sont activés que si un décodeur est présent à côté du codec. L'objectif est
  d'utiliser le décodeur HEVC que Windows peut installer depuis le Microsoft Store.
- **EPS** est rendu par Ghostscript (AGPL), programme séparé jamais livré avec WICKit. La version 10.03.1 ou
  ultérieure est exigée.
- Miniatures et propriétés vidéo (FLV, RealMedia, VOB, VVC…) : prévues (module `video`), comme les formats
  propriétaires Blackmagic RAW et RED (SDK à télécharger soi-même).
- La liste complète, avec les valeurs par défaut, est dans [`formats.toml`](formats.toml) ; l'état de chaque format
  dans [`docs/PROGRESS.md`](docs/PROGRESS.md).

## Installation

Prérequis : Windows 10 ou 11, x64. (ARM64 est prévu.)

1. Télécharger `WICKit.exe` et `SHA256SUMS` depuis la [dernière version](https://github.com/Bastian-Noel/WICKit/releases/latest)
   et comparer l'empreinte (`Get-FileHash WICKit.exe`). L'exécutable n'est **pas signé** : SmartScreen peut
   avertir au premier lancement (*Informations complémentaires* › *Exécuter quand même*), d'où l'intérêt de vérifier
   l'empreinte.
2. Le lancer. Au premier lancement, l'application propose **Installer**, **Portable** ou **Plus tard**. Une invite
   administrateur est nécessaire pour copier les codecs dans `C:\Program Files\WICKit` et les enregistrer.
3. Dans **Formats**, cocher les familles ou extensions voulues, puis **Appliquer**. Les formats que Windows gère déjà
   ne sont pas cochés par défaut.

Installation silencieuse (déploiement) :

```powershell
.\WICKit.exe --install --silent --modules heif,web --ext +.jxl,-.flif   # --portable pour le mode Portable
```

Codes de sortie : `0` réussi, `1` échec, `2` arguments invalides ; journal dans `%TEMP%\WICKit-install.log`.

Désinstallation : **Paramètres › Applications** (ou `wickit.exe uninstall --all`) : décodeurs, valeurs de registre,
raccourci et dossier sont retirés, et l'état précédent du registre est restauré.

## Ligne de commande

`wickit.exe` (dans `C:\Program Files\WICKit\tools`) est le moteur de l'application. Chaque commande accepte
`--json` (un document JSON sur stdout ; contrat dans [`docs/CLI_JSON.md`](docs/CLI_JSON.md)).

```text
wickit list      [--json]
wickit status    [--json]
wickit doctor    [--json]
wickit install   [--modules a,b] [--ext +.x,-.y] [--icons] [--dry-run] [--json]
wickit uninstall [--modules a,b | --all | --icons] [--restart-explorer] [--json]
wickit clear-cache [--restart-explorer] [--json]
wickit fetch --list | <sdk> [--file F]
```

Les écritures dans `HKLM` et Program Files demandent une invite élevée. `wickitprobe.exe` (outil de développement)
décode un fichier via WIC, ou via une DLL sans l'installer, et écrit un PNG : `wickitprobe image.webp --out image.png`.

## Compiler

Prérequis : Visual Studio 2022 Build Tools (charge de travail C++ avec CMake, Ninja et vcpkg), Git, Python 3.11+, Rust
(pour resvg), SDK .NET 10 (pour l'application). Les dépendances sont compilées par vcpkg (ports overlay dans
[`ports/`](ports/)).

```powershell
git clone https://github.com/Bastian-Noel/WICKit.git
cd WICKit
$env:VCPKG_ROOT = "C:\chemin\vers\vcpkg"     # ou le vcpkg fourni avec Visual Studio
.\tools\build.ps1 -Preset dev                # Debug + ASan + fuzzers, puis tests
.\tools\build.ps1 -Preset release -Tests none
```

| Preset | Contenu |
|---|---|
| `dev` | Debug, AddressSanitizer, fuzzers, tous les modules image, HEVC logiciel |
| `release` | Tous les modules publics, sans HEVC logiciel ni SDK propriétaire : le paquet publié |
| `full` | `release` + HEVC logiciel et encodeurs (brevets : à compiler à vos risques) |
| `minimal` | `core` + `legacy` + `web` (validation rapide) |

Si le dépôt est dans un dossier profond, MSVC peut échouer au-delà d'environ 250 caractères de chemin : utiliser
`-BuildRoot C:\b\wickit`. Détails : [`docs/BUILD.md`](docs/BUILD.md). Pour fabriquer l'exe unique à partir d'un
paquet `release` : `.\ui\tools\publish-app.ps1 -Package out\release\package`.

## Tests

```powershell
.\tools\build.ps1 -Preset dev -Tests quick   # unitaires + bout en bout + enregistrement (défaut, ~2 min)
.\tools\build.ps1 -Preset dev -Tests full    # + 20 s de fuzzing par décodeur
.\tools\build.ps1 -Preset dev -Tests long    # 1 h de fuzzing par décodeur
dotnet test ui\tests\WICKit.Core.Tests    # logique de l'application (xunit)
```

Les tests d'intégration qui enregistrent de vrais codecs tournent dans le **Bac à sable Windows**
([`tools/sandbox`](tools/sandbox)), jamais sur votre machine. Voir [`docs/TESTING.md`](docs/TESTING.md) et
[`docs/MANUAL_TESTS.md`](docs/MANUAL_TESTS.md).

## Sécurité

L'Explorateur décodant chaque fichier qu'il affiche, les décodeurs sont traités comme une surface d'attaque :
libFuzzer sur chaque backend, AddressSanitizer en test, lecteurs à bornes vérifiées, aucune confiance dans les tailles
des en-têtes, limite de 100 mégapixels, Ghostscript uniquement hors processus (`-dSAFER`, délai maximal, objet job),
ressources externes des SVG ignorées. Signaler une vulnérabilité en privé : voir [SECURITY.md](SECURITY.md).

## État et feuille de route

Fait : le cœur WIC, sept modules image (36 formats), enregistrement et désinstallation avec sauvegarde, la CLI,
l'application WinUI 3 (Formats, État, Composants externes, Aperçu, Paramètres), l'exe unique, les modes
Portable/Installer, l'installation silencieuse, le pack d'icônes facultatif, les fichiers d'exemple.

À venir : miniatures et propriétés vidéo, HEVC via le décodeur de Windows (HEIC/HEIF/BPG dans le paquet public),
Blackmagic RAW et RED, encodeurs WIC, ARM64, fuzzing de longue durée, validation sur de vraies sessions Explorateur.
Détails : [`docs/ROADMAP.md`](docs/ROADMAP.md), [`docs/PROGRESS.md`](docs/PROGRESS.md), [`CHANGELOG.md`](CHANGELOG.md).

## Documentation

[`docs/README.md`](docs/README.md) est l'index de la documentation technique (en français) : architecture, intégration
Windows, installateur, compilation, tests, décisions, notes par module.

## Contribuer

Signalements et pull requests bienvenus : [CONTRIBUTING.md](CONTRIBUTING.md) ([Code de conduite](CODE_OF_CONDUCT.md)).

## Licence

WICKit est un logiciel libre sous **GNU General Public License, version 3 ou (à votre choix) toute version
ultérieure** ([`LICENSE`](LICENSE)). Les bibliothèques tierces gardent leur propre licence, toutes compatibles avec la
GPL ; [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) les énumère et [`docs/LICENSING.md`](docs/LICENSING.md)
explique le contenu de chaque paquet et les obligations qui en découlent. Ghostscript et les SDK RAW propriétaires ne
sont pas distribués avec WICKit. Une permission supplémentaire au titre de la GPL § 7
([`LICENSE-EXCEPTION.md`](LICENSE-EXCEPTION.md)) autorise la distribution de WICKit avec les composants Microsoft
Windows App SDK, WinUI 3 et runtime .NET que contient l'app.
