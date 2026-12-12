# Licences et conformité

> Audit du 2026-12-12 (état des ports et de `vcpkg.json` à cette date). Ce document n'est pas un avis juridique :
> il consigne les licences relevées dans les fichiers `share/<port>/copyright` des builds, les `vcpkg.json` des ports
> et les en-têtes des sources, et les conséquences pratiques pour la distribution. Les mentions à joindre aux paquets
> sont dans [`THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md).

## 1. Licence du projet

Le code propre à OmniCodec (`core/`, `modules/`, `app/`, `ui/`, `tools/`, `tests/`, documentation) est publié sous
**GNU General Public License version 3 ou ultérieure (GPL-3.0-or-later)**, texte dans [`LICENSE`](../LICENSE).
Décision de l'utilisateur du projet, 2026-12-12 ; elle s'applique à tout fichier sans autre mention.

Conséquences :

- Toute personne qui redistribue un binaire OmniCodec doit pouvoir fournir le **code source correspondant**
  (ce dépôt, à la version du binaire, y compris `ports/` et les correctifs) et conserver les mentions de licence.
- Les bibliothèques tierces doivent avoir une licence **compatible avec la GPL-3.0** (tableau du § 3). Les licences
  permissives (MIT, BSD, Zlib, Apache-2.0) et la LGPL-2.1+/3.0 le sont.
- Les fichiers portés d'un projet LGPL (voir § 4) gardent leur en-tête d'origine (SPDX) ; les ajouter à une œuvre
  GPL-3.0 est permis.
- Les fichiers de `ports/` dérivés de vcpkg (`portfile.cmake`, `vcpkg.json`, `usage`…) restent sous la licence MIT de
  vcpkg (Copyright Microsoft Corporation) ; les correctifs (`*.patch`) suivent la licence du logiciel patché.

## 2. Ce que contient chaque paquet

| Paquet (preset) | Contenu | Distribuable ? |
|---|---|---|
| **`release`** (public) | `tools\omnicodec.exe`, `modules\img_legacy/web/heif/raw/pro/layers/vector.dll`, `heif.dll` + `heif-dav1d.dll`, `pdfium.dll`, `vector_worker.exe`, `icons\*.ico`, mentions de licence ; embarqué dans l'exe unique `OmniCodec.exe` (`ui\tools\publish-app.ps1`) | **Oui**, c'est le paquet publié |
| **`dev`** (Debug + ASan + fuzzers) | Comme `release`, plus `heif-ffmpegdec.dll`, le runtime ASan, les outils de test | **Non** : dépend des DLL Debug de Visual C++ et du runtime ASan, usage de développement |
| **`full`** | `release` + `heif-ffmpegdec.dll` (décodeur HEVC logiciel : libavcodec en LGPL-2.1+), encodeurs WIC (jalon 5, non écrits), `video_pro` | **Non publié** : HEVC logiciel = brevets (§ 5) ; à compiler soi-même |

Ne sont **jamais** livrés (dépendances des seuls outils de test, `make_*_samples`) : `libflif` complet (LGPL-3.0+,
encodeur), `x265` et `heif-x265.dll` (GPL-2.0+), `libavif`, `libaom`, `libbpg` (encodeur), `libyuv`, `libpng`,
`libjpeg-turbo`.

Ne sont **pas** des dépendances : Ghostscript (AGPL-3.0, installé par l'utilisateur, lancé comme programme séparé,
§ 6) et les SDK Blackmagic RAW et RED (propriétaires, téléchargés par l'utilisateur sur le site de l'éditeur).

## 3. Dépendances

« Lié » = code compilé dans une DLL OmniCodec ; « DLL séparée » = fichier distinct chargé par chemin complet.
Toutes les licences ci-dessous sont compatibles avec la GPL-3.0-or-later, sauf mention contraire dans la dernière colonne.

| Composant | Version | Licence | Où | Compat. GPL-3.0 | Obligations principales |
|---|---|---|---|---|---|
| WIL | vcpkg | MIT | en-têtes, `core` | Oui | Mention |
| nlohmann-json | vcpkg | MIT | en-têtes, outils | Oui | Mention |
| libwebp | 1.6.0 | BSD-3-Clause | `img_web.dll` | Oui | Mention + texte |
| libjxl | 0.13.0 | BSD-3-Clause (+ clause de brevets du projet) | `img_web.dll` | Oui | Mention + texte |
| ↳ highway, brotli, lcms2 | vcpkg | Apache-2.0 ou BSD-3 ; MIT ; MIT | `img_web.dll`, `img_raw.dll` | Oui | Mention (+ NOTICE Apache si fournie) |
| libflif_dec (FLIF 0.4) | 0.4 | Apache-2.0 | `img_web.dll` | Oui (GPL-3 seulement, pas GPL-2) | Mention, NOTICE, texte Apache |
| libheif | 1.23.7 | LGPL-3.0-only (+ MIT pour une partie) | **DLL séparée** `heif.dll` | Oui | Offre de source ; remplaçable par l'utilisateur (déjà le cas) ; port modifié : correctifs publiés dans `ports/libheif` |
| dav1d | vcpkg | BSD-2-Clause | plugin `heif-dav1d.dll` | Oui | Mention + texte |
| FFmpeg (libavcodec, libavutil) | 9.1 | LGPL-2.1-or-later (configuré **sans** `--enable-gpl`, `--enable-nonfree`, `--enable-version3`) | plugin `heif-ffmpegdec.dll` (`full`/`dev` seulement) | Oui | Offre de source, DLL séparée ; port modifié (`ports/ffmpeg`, patch HEVC) ; brevets (§ 5) |
| OpenEXR, Imath | 3.5.5 / 3.2.3 | BSD-3-Clause | `img_pro.dll` | Oui | Mention + texte |
| OpenJPH | 0.32 | BSD-2-Clause | `img_pro.dll` | Oui | Mention + texte |
| libdeflate | 1.27 | MIT | `img_pro.dll` | Oui | Mention + texte |
| zstd | vcpkg | BSD-3-Clause (option GPL-2.0 non retenue) | `img_pro.dll` | Oui | Mention + texte |
| OpenJPEG | 2.5.4 | BSD-2-Clause | `img_pro.dll` | Oui | Mention + texte |
| minizip-ng | 4.1.0 | Zlib | `img_layers.dll` | Oui | Mention |
| libspng | 0.7.4 | BSD-2-Clause (+ libpng-2.0 pour du code dérivé) | `img_layers.dll` | Oui | Mention + texte |
| zlib | vcpkg | Zlib | `img_layers`, `img_vector`, `img_raw` | Oui | Mention |
| resvg + crates Rust | 0.51.0 | Apache-2.0 OR MIT (MIT retenu) ; crates : MIT, Apache-2.0, BSD, Zlib, Unicode-3.0, 0BSD, Unlicense | `img_vector.dll` | Oui | Mention ; liste des crates et licences dans `share/resvg/crates.txt` |
| PDFium (pdfium-binaries de bblanchon) | chromium/8206 | BSD-3-Clause + Apache-2.0 + MIT (+ licences des composants intégrés : FreeType, ICU, lcms, OpenJPEG, libjpeg-turbo, zlib, abseil…, dossier `licenses/` du port) | **DLL séparée** `pdfium.dll` | Oui (à revérifier à chaque mise à jour du port : voir remarque FreeType) | Joindre `licenses/*.txt` du port (le script de collecte le fait) |
| **LibRaw** | 0.22.3 | **LGPL-2.1 ou CDDL-1.0** (au choix) + BSD-3 (DCB/FBDD) + MIT (DNG SDK) | `img_raw.dll`, lié **statiquement** | **Oui avec l'option LGPL-2.1 ; NON avec CDDL-1.0** (§ 7, point 1) | Voir § 7 |
| ↳ JasPer | vcpkg | JasPer License 2.0 (MIT-like) | `img_raw.dll` (lecture R3D de LibRaw) | Oui | Mention |
| ↳ lecteur X3F (Roland Karlsson) | dans LibRaw | BSD-3-Clause | `img_raw.dll` | Oui | Mention |
| Windows App SDK + WinUI 3 (`Microsoft.WindowsAppSDK` 2.7.2) | NuGet | **Termes de licence Microsoft (propriétaire)**, redistribuable avec l'application | `OmniCodec.exe` (exe unique, autonome) | **À trancher** (§ 7, point 2) | Joindre `license.txt` et `NOTICE.txt` du paquet |
| .NET runtime (Microsoft.NETCore.App) | 10 | MIT | `OmniCodec.exe` | Oui | Mention (`THIRD-PARTY-NOTICES.TXT` du runtime) |
| xunit, Microsoft.NET.Test.Sdk | NuGet | Apache-2.0 ; MIT | tests seulement | Sans objet (non livrés) | — |
| Logos des formats | — | **Provenance et droits non confirmés** | `assets/icons`, `Assets\Logos`, `icons\*.ico` | **À confirmer avant publication** (§ 7, point 3) | — |

Outils de test seulement, jamais livrés : libflif (encodeur, LGPL-3.0+), x265 (GPL-2.0+), libavif + libaom (BSD-2-Clause),
libbpg (MIT + BSD-3-Clause, encodeur), libyuv (BSD-3-Clause), libpng, libjpeg-turbo (IJG/BSD-3/Zlib). Les licences GPL
et LGPL de ces outils ne s'appliquent donc pas aux paquets, et seraient de toute façon compatibles.

## 4. Code repris d'autres projets

| Fichier | Origine | Licence d'origine | Statut |
|---|---|---|---|
| `modules/layers/src/xcf.cpp` | Parseur XCF **porté** de KImageFormats (`xcf.cpp`, © 2001 lignum Computing, © 2004 Melchior Franz, KDE) | LGPL-2.1-or-later | **Compatible** : la LGPL-2.1+ permet de passer sous GPL-3+ (LGPL-2.1 § 3 / GPL-3.0). En-tête SPDX d'origine conservé ; mention dans `THIRD_PARTY_NOTICES.md` |
| `psd.cpp`, `zip_image.cpp`, `pcx.cpp`, `tga.cpp`, `hdr.cpp` | KImageFormats lu pour des cas limites, **aucun code copié** (écrits depuis les spécifications, voir `docs/DECISIONS.md` 2026-12-09 et 2026-12-10) | — | Rien à joindre |
| `ports/*` | Ports vcpkg copiés (`ffmpeg`, `libheif`, `libraw`) ou écrits (`libbpg`, `libflif`, `resvg`, `pdfium-binaries`) | MIT (vcpkg) | Mention dans `ports/README.md` |

Les autres projets de `docs/REFERENCES.md` (OpenHEIC, jxl-winthumb, Icaros, etc.) ont servi de **lecture** (logique,
cas limites) ; aucun de leurs fichiers n'est recopié. Si une revue de code découvre le contraire, l'ajouter ici.

## 5. Brevets

- **HEVC/H.265 (HEIC, HEIF, BPG)** : formats couverts par des pools de brevets (Access Advance, Via LA, Velos Media…)
  dont les licences ne sont pas gérées par une licence logicielle libre. Le paquet public **ne livre aucun décodeur
  HEVC logiciel** ; HEIC/HEIF/BPG s'activent seulement si un décodeur est présent à côté de `img_heif.dll`
  (`requires_any` dans `formats.toml`). Décision du 2026-12-12 : traiter ces formats avec la vidéo, via le décodeur HEVC
  de Windows (Extension vidéo HEVC du Store). Quiconque compile `full` ou `-WithHevc` livre à ses propres risques.
- **AV1/AVIF** (dav1d), **WebP**, **JPEG XL**, **JPEG 2000**, **OpenEXR**, **FLIF** : formats et bibliothèques publiés
  avec une licence ou une promesse de brevets libre de redevances ; rien de particulier à faire.
- Pas de contenu propriétaire (codecs RED/Blackmagic) dans le dépôt ni dans les paquets.

## 6. Ghostscript (EPS, AI PostScript)

Ghostscript est sous **AGPL-3.0** (Artifex ; licence commerciale à part). OmniCodec ne l'embarque pas, ne le lie pas :
l'utilisateur l'installe (l'application ouvre la page de téléchargement officielle), puis `vector_worker.exe` le lance
comme **programme séparé** (ligne de commande, `-dSAFER`, délai maximal, processus dans un job). Il s'agit d'une
communication entre programmes indépendants, pas d'un travail combiné : l'AGPL ne s'étend pas à OmniCodec, et les deux
licences (GPL-3.0 et AGPL-3.0) seraient de toute façon compatibles (GPL-3.0 § 13). Ne jamais ajouter Ghostscript
aux paquets sans en offrir la source correspondante, ni le lier à `img_vector.dll`.
Version minimale exigée : 10.03.1 (CVE-2023-36664, CVE-2024-29510).

## 7. Points à traiter avant la première publication

1. **LibRaw : choisir l'option LGPL-2.1, pas CDDL.** `THIRD_PARTY_NOTICES.md` retenait jusqu'ici la CDDL-1.0. La
   CDDL est une licence à copyleft de fichier que la FSF juge **incompatible avec la GPL** pour une œuvre combinée ;
   comme LibRaw est lié statiquement dans `img_raw.dll` (qui est sous GPL-3.0+), c'est l'option **LGPL-2.1** qu'il faut
   invoquer (la LGPL-2.1 § 3 autorise le passage à la GPL v2 ou ultérieure ; le code est donc redistribué dans une œuvre
   GPL-3.0+ avec ses mentions). `THIRD_PARTY_NOTICES.md` est corrigé en ce sens. Rien à changer dans le code ; les deux
   textes (LGPL, CDDL) restent copiés par le port.
2. **Windows App SDK (licence propriétaire Microsoft).** Les termes de licence du paquet NuGet autorisent la
   redistribution avec l'application, mais ne sont pas une licence libre. La GPL-3.0 interdit d'imposer des conditions
   supplémentaires aux destinataires, sauf pour les « bibliothèques système » (définition de la GPL-3.0 § 1), ce que
   le Windows App SDK **autonome** (embarqué dans l'exe) n'est pas de manière évidente. Pratique courante et
   recommandée : le détenteur des droits (l'auteur d'OmniCodec) ajoute, sous GPL-3.0 § 7, une **permission
   supplémentaire** autorisant expressément de lier et de distribuer OmniCodec avec ces composants Microsoft. Texte
   proposé, à placer dans un fichier `LICENSE-EXCEPTION.md` (non ajouté ici : c'est un choix de l'auteur) :

   > Additional permission under GNU GPL version 3 section 7. As a special exception, the copyright holders of
   > OmniCodec give you permission to combine and to convey OmniCodec together with the Microsoft Windows App SDK,
   > WinUI 3 and .NET runtime components it redistributes, whose licence terms are those supplied with those
   > components, and to convey the resulting combination, provided that you comply with the GNU GPL version 3 in
   > all respects for OmniCodec itself and with those licence terms for the Microsoft components.

   Sans cette permission, le risque réel est faible (agrégation de fichiers distincts, composants non modifiés), mais
   il existe tant que l'exe unique les contient.
3. **Logos (33 PNG fournis par l'utilisateur, 31 utilisés).** Les logos représentent des formats ou des produits de
   tiers (WebP, AVIF, JPEG XL, PSD, AI, EPS, SVG, etc.) : leurs droits et marques ne sont pas ceux d'OmniCodec, et
   `THIRD_PARTY_NOTICES.md` signalait déjà que leur licence de redistribution reste à confirmer. À décider avant de rendre
   le dépôt public : confirmer l'origine et les droits (et la compatibilité avec la GPL : un logo sous « tous droits
   réservés » ne peut pas être publié dans un dépôt GPL sans accord), ou les remplacer par des icônes créées pour le
   projet, ou exclure `assets/icons/source` du dépôt public. Cela touche `.ico` (`assets/icons/ico`),
   `ui/.../Assets/Logos` et le paquet.
4. **Paquet d'exemples** : les fichiers viennent des sorties e2e (générées par nos outils, aucun droit tiers) et
   de RAW CC0 de raw.pixls.us (la licence est lue dans `sources.json`, un fichier qui ne la permet pas est écarté).
   Joindre `NOTICE.txt`/`manifest.json` à l'archive (`tools/make-samples-pack.ps1`).
5. **Texte de licence à la racine du paquet** : un fichier `LICENSE` (GPL-3.0) et `THIRD_PARTY_NOTICES.md` doivent
   figurer dans l'archive et dans l'exe publié (l'app contient déjà `THIRD_PARTY_NOTICES.md` ; ajouter `LICENSE` et le
   dossier `licenses\`, voir § 8).
6. **FreeType dans PDFium** : FreeType est offert sous la FTL ou la GPL-2.0 ; c'est la FTL qui est utilisée (pas
   de problème avec la GPL-3.0 selon la FSF, mais pas avec la GPL-2.0). À relire dans `licenses/` du port si
   `pdfium-binaries` est mis à jour.

Incompatibilité franche : **aucune** une fois le point 1 appliqué (corrigé dans les notices). Les points 2 et 3 sont des
décisions de l'auteur, pas des incompatibilités démontrées.

## 8. Rassembler les licences dans le paquet

`tools/collect-licenses.ps1` copie dans `<paquet>\licenses\<port>\` les fichiers `share\<port>\copyright` des
dépendances réellement installées par vcpkg (liste lue dans l'arbre `vcpkg_installed`, ports de test exclus), les licences de
`pdfium-binaries` et les crates de resvg, plus `LICENSE` et `THIRD_PARTY_NOTICES.md` ; il écrit un
`licenses\INDEX.txt` (composant, licence déclarée, fichier). Il échoue si un port livré n'a pas de `copyright`.

```powershell
.\tools\collect-licenses.ps1 -VcpkgInstalled out\build\release\vcpkg_installed\x64-windows-static -Destination out\release\package
```

Point d'intégration (à brancher dans le build par le mainteneur, `CMakeLists.txt` ou `build.ps1`) : appeler le script après
`cmake --install` et avant `ui\tools\publish-app.ps1`, puis faire inclure `licenses\` et `LICENSE` dans le paquet
embarqué (ou joindre le dossier à la release à côté de l'exe).

## 9. Maintenir ce document

À chaque ajout ou mise à jour de dépendance : lire son `share/<port>/copyright`, mettre à jour le tableau du § 3 et
`THIRD_PARTY_NOTICES.md`, vérifier qu'aucune licence GPL-incompatible n'entre dans une DLL livrée (CDDL, EPL-1.0,
OpenSSL/SSLeay, licences « non commerciales », Apache-2.0 avec une GPL-2.0-only), relancer `collect-licenses.ps1`.
