# OmniCodec

Support natif sous Windows 10/11 des formats d'image et de vidéo que Windows ne gère pas :
codecs WIC (ouverture dans Photos, Paint…, miniatures et métadonnées dans l'Explorateur)
et gestionnaires de miniatures/propriétés vidéo.

Document de référence : [CLAUDE.md](CLAUDE.md). Avancement : [docs/PROGRESS.md](docs/PROGRESS.md).

## Compiler

Prérequis : Visual Studio 2022 Build Tools (charge de travail C++, avec CMake et vcpkg), Git, Python 3.11+.

```powershell
.\tools\build.ps1 -Preset dev
```

Le script ouvre l'environnement de développement Visual Studio, configure, compile,
lance les tests et installe le résultat dans `out/<preset>/package/`.

Si le dépôt est dans un dossier profond, MSVC peut échouer (chemins de plus de 250 caractères) :
placez les builds ailleurs avec `-BuildRoot`, par exemple
`.\tools\build.ps1 -Preset dev -BuildRoot C:\b\omnicodec`. Dans le dossier de travail
(`LISEZMOI.md` à sa racine), `build.ps1` compile déjà dans `builds\<nom>` à côté du dépôt.

## Sonde

```powershell
# Décodeur choisi par Windows
out\build\dev\app\omniprobe\omniprobe.exe image.bmp --out image.png
# DLL chargée sans installation
out\build\dev\app\omniprobe\omniprobe.exe image.xyz --dll chemin\module.dll --clsid {…} --out image.png
```
