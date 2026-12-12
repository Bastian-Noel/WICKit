<p align="center"><img src="assets/readme/banner.png" alt="WICKit : tous les formats d'image, en natif dans Windows" width="100%"></p>

<p align="center">
  <a href="https://github.com/Bastian-Noel/WICKit/actions/workflows/ci-native.yml"><img alt="CI codecs" src="https://img.shields.io/github/actions/workflow/status/Bastian-Noel/WICKit/ci-native.yml?branch=main&style=for-the-badge&label=codecs&logo=githubactions&logoColor=white"></a>
  <a href="https://github.com/Bastian-Noel/WICKit/actions/workflows/ci-app.yml"><img alt="CI app" src="https://img.shields.io/github/actions/workflow/status/Bastian-Noel/WICKit/ci-app.yml?branch=main&style=for-the-badge&label=app&logo=githubactions&logoColor=white"></a>
  <img alt="Version 0.3.0" src="https://img.shields.io/badge/version-0.3.0-0a56ff?style=for-the-badge">
  <img alt="36 formats d'image" src="https://img.shields.io/badge/formats%20d'image-36-3ddc97?style=for-the-badge">
  <img alt="Windows 10 and 11, x64" src="https://img.shields.io/badge/Windows%2010%20%7C%2011-x64-0078D4?style=for-the-badge&logo=windows11&logoColor=white">
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/licence-GPL--3.0+-7a00ff?style=for-the-badge"></a>
</p>
<p align="center">
  <img alt="C++20" src="https://img.shields.io/badge/C%2B%2B20-WIC%20decoders-00599C?style=flat-square&logo=cplusplus&logoColor=white">
  <img alt=".NET 10" src="https://img.shields.io/badge/.NET%2010-WinUI%203-512BD4?style=flat-square&logo=dotnet&logoColor=white">
  <img alt="Fuzzed" src="https://img.shields.io/badge/fuzzing-libFuzzer%20%2B%20ASan-ff6b6b?style=flat-square">
  <img alt="Sandbox" src="https://img.shields.io/badge/Bac%20%C3%A0%20sable-69%20checks-08d6ff?style=flat-square">
</p>

<p align="center">
  <b>WICKit apprend à Windows les formats d'image qu'il n'ouvre pas :</b><br>
  miniatures et détails dans l'Explorateur, ouverture dans Photos, Paint, Office et toute application WIC.
</p>

<p align="center">
  <a href="#-démarrage-rapide"><b>Installer</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/Supported-Formats"><b>Formats</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/How-It-Works"><b>Fonctionnement</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki/Project-Status"><b>Avancement</b></a> ·
  <a href="https://github.com/Bastian-Noel/WICKit/wiki"><b>Wiki</b></a> ·
  <a href="README.md">English</a>
</p>

---

## ✨ Points forts

| | |
|---|---|
| 🖼️ **36 formats d'image**<br>HEIC/AVIF, WebP, JPEG XL, RAW d'appareil photo, OpenEXR, JPEG 2000, PSD, XCF, Krita, SVG, EPS, TGA… | ⚡ **Rapide dans l'Explorateur**<br>Aperçus intégrés, décodage directement à la taille de la miniature, métadonnées dans le volet Détails et les colonnes. |
| 🧩 **Une app, un fichier**<br>`WICKit.exe` : un court assistant, puis le choix des formats par famille ou un par un. Mode Installer ou Portable. En anglais, français, espagnol, allemand, italien ou portugais (langue de Windows par défaut). | ↩️ **Entièrement réversible**<br>Ne remplace jamais JPEG, PNG ni les autres formats gérés par Windows ; la désinstallation restaure le registre à l'identique. |
| 🛡️ **Pensé pour les fichiers non fiables**<br>Chaque décodeur passe au fuzzing, AddressSanitizer en test, limites de taille, PostScript hors processus. | 🧰 **Bonus Explorateur**<br>Icônes de fichiers, clic droit *Convertir en PNG/JPEG*, rotation sans perte, ligne de commande. |

## 📊 Avancement

<p align="center"><img src="assets/readme/status.svg" alt="Avancement du projet" width="100%"></p>

> [!NOTE]
> **0.3.0, préversion.** Le décodage des images est complet et testé (unitaires, bout en bout, fuzzing, Bac à sable
> Windows). Les miniatures vidéo sont la prochaine étape. Détails : [Project Status](https://github.com/Bastian-Noel/WICKit/wiki/Project-Status) ·
> [Roadmap](https://github.com/Bastian-Noel/WICKit/wiki/Roadmap).

<details>
<summary><b>Tous les formats</b></summary>
<br>
<p align="center"><img src="assets/readme/formats.svg" alt="Formats par famille" width="100%"></p>

HEIC et BPG ont besoin d'un décodeur HEVC (brevets) : la version publique utilisera celui que Windows propose dans le
Microsoft Store. EPS a besoin de [Ghostscript](https://ghostscript.com/), à installer soi-même. Liste complète :
[`formats.toml`](formats.toml).
</details>

<p align="center"><img src="assets/readme/roadmap.svg" alt="Feuille de route" width="100%"></p>

## 🚀 Démarrage rapide

1. Téléchargez **`WICKit.exe`** depuis la [page des versions](https://github.com/Bastian-Noel/WICKit/releases) (la plus récente en haut).
2. Lancez-le. Au premier lancement, Windows peut afficher un avertissement SmartScreen bleu (l'exe n'est pas signé) :
   cliquez *Informations complémentaires* › *Exécuter quand même*. L'assistant demande ensuite **Installer** ou **Portable**, puis **formats recommandés** ou **passer**, et affiche
   un résumé avant l'unique demande d'autorisation administrateur.
3. Changez les formats à tout moment dans la page **Formats**. Désinstallation par *Paramètres › Applications*.

<details>
<summary><b>Pour les développeurs et l'informatique : vérifier le téléchargement, installation silencieuse</b></summary>
<br>

Vérifiez le fichier avant de le lancer : téléchargez `SHA256SUMS` dans la même version et comparez.

```powershell
Get-FileHash .\WICKit.exe -Algorithm SHA256   # doit correspondre à la ligne WICKit.exe de SHA256SUMS
```

Installation silencieuse : `WICKit.exe --install --silent` ([options](https://github.com/Bastian-Noel/WICKit/wiki/Installation)).
</details>

## 📚 Documentation

Le wiki est en anglais ; les spécifications techniques détaillées, en français, restent dans [`docs/`](docs/README.md).

| Démarrer | Fonctionnement | Projet | Développer |
|---|---|---|---|
| [Installation](https://github.com/Bastian-Noel/WICKit/wiki/Installation) | [How It Works](https://github.com/Bastian-Noel/WICKit/wiki/How-It-Works) | [Project Status](https://github.com/Bastian-Noel/WICKit/wiki/Project-Status) | [Building from Source](https://github.com/Bastian-Noel/WICKit/wiki/Building-from-Source) |
| [Using the App](https://github.com/Bastian-Noel/WICKit/wiki/Using-the-App) | [Architecture](https://github.com/Bastian-Noel/WICKit/wiki/Architecture) | [Roadmap](https://github.com/Bastian-Noel/WICKit/wiki/Roadmap) | [Testing](https://github.com/Bastian-Noel/WICKit/wiki/Testing) |
| [Supported Formats](https://github.com/Bastian-Noel/WICKit/wiki/Supported-Formats) | [Windows Integration](https://github.com/Bastian-Noel/WICKit/wiki/Windows-Integration) | [Quality & Security](https://github.com/Bastian-Noel/WICKit/wiki/Quality-and-Security) | [Contributing](https://github.com/Bastian-Noel/WICKit/wiki/Contributing) |
| [Troubleshooting & FAQ](https://github.com/Bastian-Noel/WICKit/wiki/Troubleshooting-and-FAQ) | | [Changelog](CHANGELOG.md) | [Licensing](https://github.com/Bastian-Noel/WICKit/wiki/Licensing) |

## 🤝 Contribuer, sécurité, licence

- Issues et pull requests bienvenues : [CONTRIBUTING.md](CONTRIBUTING.md) · [Code de conduite](CODE_OF_CONDUCT.md).
- Une faille ? Ne la décrivez jamais dans une issue publique : voir [SECURITY.md](SECURITY.md).
- WICKit est un logiciel libre sous **GPL-3.0-or-later** ([`LICENSE`](LICENSE)), avec une permission supplémentaire
  pour les composants Microsoft que contient l'app ([`LICENSE-EXCEPTION.md`](LICENSE-EXCEPTION.md)). Les bibliothèques
  tierces gardent leur propre licence : [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
