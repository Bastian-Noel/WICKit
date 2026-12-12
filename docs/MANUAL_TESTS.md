# Tests manuels sous Windows

À faire dans le Bac à sable (`tools/sandbox/new-sandbox.ps1 -Launch`) ou une VM,
jamais sur la machine réelle tant que la désinstallation n'est pas validée (CLAUDE.md §2, règle 6).

## Jalon 0

Rien à tester à la main : aucune DLL n'est enregistrée. La sonde est couverte par `ctest`.

## Jalon 1 — img_legacy dans l'Explorateur

Ce que les tests automatiques ne voient pas : le rendu dans l'Explorateur et les applis.

1. Compiler le paquet Release : `.\tools\build.ps1 -Preset minimal`
   (dans le dossier de travail, la compilation va dans `builds\<nom>` ; ailleurs, ajouter `-BuildRoot C:\b\wickit`
   si le dépôt est dans un dossier profond).
2. Lancer : `.\tools\sandbox\test-registration.ps1 -Preset minimal -KeepInstalled` (même `-BuildRoot`).
   Le Bac à sable reste ouvert, codecs installés ; les vérifications automatiques s'affichent dans la console.
3. Dans le Bac à sable, ouvrir `C:\WICKit\input\samples` (34 petits fichiers TGA, PCX, XPM, PNM) et
   suivre la checklist ci-dessous. Les images de référence sont dans `C:\WICKit\results\png`.
4. Fermer le Bac à sable (tout est effacé).

Points précis à noter :
- les images font 3×2 pixels : vérifier surtout qu'une miniature apparaît (pas d'icône générique) ;
- `rgba32_topdown.tga`, `rgba.pam`, `basic.xpm` : la transparence est-elle visible ?
- `ext_retain.tga` doit être opaque, `ext_premultiplied.tga` semi-transparent ;
- volet de détails : les dimensions (3 x 2) s'affichent-elles ?

## Jalon 1 — img_web dans l'Explorateur

Même procédure que pour img_legacy (`test-registration.ps1 -Preset minimal -KeepInstalled`) : le Bac à sable n'a
pas les extensions WebP/JPEG XL du Store, donc nos décodeurs y sont installés par défaut. Fichiers dans
`C:\WICKit\input\web` (20 fichiers WebP, JXL et FLIF de quelques pixels, et trois dégradés 32×24).

Points précis à noter :
- `animated.webp`, `animated.jxl`, `animated.flif` : une miniature apparaît (première image) ;
- `orientation6.jxl` : la miniature est en portrait (2 de large, 3 de haut) ;
- `p3.jxl`, `icc.webp` : couleurs proches de `lossless_opaque.webp` ;
- `float_linear.jxl`, `rgb16.jxl` : une miniature apparaît (formats 16 bits et flottant) ;
- `gray.flif`, `rgba16.flif`, `rgb_noninterlaced.flif` : une miniature apparaît ;
- Photos et Paint ouvrent `lossy.jxl`, `lossy.webp` et `lossy.flif`.

## Checklist type par module (à partir du jalon 1)

Pour chaque extension du module :

- [ ] Miniatures dans l'Explorateur en affichage Très grandes / Grandes / Moyennes / Petites icônes et Détails.
- [ ] Volet de détails : dimensions, résolution, profondeur de couleur.
- [ ] Colonnes Dimensions, Largeur, Hauteur dans la vue Détails.
- [ ] Ouverture dans Photos, la Visionneuse de photos Windows et Paint.
- [ ] Couleurs comparées à la référence (`tests/golden/`) côte à côte.
- [ ] Fichier corrompu ou tronqué : pas de plantage de l'Explorateur, miniature générique.
- [ ] Fichier sur un partage réseau.
- [ ] Fichier dans un dossier OneDrive (fichier en ligne uniquement : pas de téléchargement forcé à l'affichage du dossier).
- [ ] `wickit doctor` indique le décodeur choisi.
- [ ] Désinstallation : plus de miniature, clés restaurées (associations d'origine de retour).

## Pack d'icônes (Bac à sable, à faire une fois)

- [ ] `wickit install --modules legacy --icons` : les `.tga` / `.pbm` / `.ppm` ont leur logo dans l'Explorateur (tailles Petites icônes à Très grandes icônes, thème clair et sombre), sans redémarrer l'Explorateur.
- [ ] Une extension qui a déjà une icône (par exemple `.svg` avec un navigateur, `.psd` avec Photoshop) la garde ; elle figure dans `icons.skipped` (`has_icon`).
- [ ] Une extension associée à un programme sans icône garde son association (`associated`).
- [ ] Clic droit › Ouvrir avec : aucune entrée « WICKit.<ext> » inutilisable gênante ; double-clic sur un `.tga` : Windows propose le choix d'un programme comme avant.
- [ ] `wickit uninstall --icons` : les icônes génériques reviennent ; `.tga` retrouve son état d'origine (`reg query HKCR\.tga`).
- [ ] `runtime install` après `install --icons` : les icônes restent (chemin dans `C:\Program Files\WICKit\icons`) ; `uninstall --all` : aucune clé `WICKit.*` ne reste.
- [ ] App : réglage Paramètres › Icônes pour les fichiers (une seule demande UAC), page Formats avec les logos.

## Remplacement d'icônes, menu « Convertir » (2026-12-12)

- [ ] Avec Adobe (ou un autre programme) pour `.psd` : `wickit install --icons` laisse son icône ; `install --icons --replace-icons=.psd` affiche le logo WICKit, le double-clic ouvre toujours le même programme (`UserChoice` inchangé), `status` liste `.psd` dans `icons.replaced`. `--replace-icons=none` ou `uninstall --icons` : l'icône du programme revient (`reg query HKCR\<ProgID>\DefaultIcon`).
- [ ] Une icône choisie pour l'utilisateur seul (`HKCU\Software\Classes`) : l'extension est écartée (`per_user`) et le message l'explique.
- [ ] Clic droit sur un fichier d'un format WICKit après `install --context-menu` : « Convertir en PNG » et « Convertir en JPEG » apparaissent (Windows 11 : sous « Afficher plus d'options » ? à noter), la conversion ne montre aucune fenêtre console, le fichier `nom.png` apparaît à côté ; une seconde fois : `nom (2).png`. Sélection de 16 fichiers : le verbe disparaît (limite Microsoft de 15).
- [ ] Une image 16 bits / HDR (EXR, HDR) convertie en PNG a un aspect correct (pas trop sombre ; les valeurs au-dessus du blanc sont écrêtées) ; un JPEG avec Exif garde marque et date ; un fichier à profil ICC garde son profil.
- [ ] « Ouvrir avec » (mode Installer, après `install`) : clic droit sur un fichier d'un format WICKit (.tga, .jxl…) › « Ouvrir avec » : « WICKit » apparaît avec son icône (Windows 11 : peut-être sous « Afficher d'autres options » ; à noter), son nom est celui de l'exe ; le choisir ouvre l'image dans la Visionneuse de photos Windows sans fenêtre WICKit qui clignote ; avec un chemin contenant des espaces ; le programme par défaut du fichier n'a pas changé (double-clic) et l'icône d'un .png / .jpg non plus (`AssocQueryString` répond avec l'icône de WICKit.exe dans le Bac à sable : à voir si l'Explorateur la montre). Sans la visionneuse (renommer `PhotoViewer.dll` n'est pas à faire sur la vraie machine : Bac à sable) : une fenêtre propose d'ouvrir le dossier. Mode Portable : la case est grisée dans Paramètres. `uninstall --open-with` : l'entrée disparaît.
- [ ] `uninstall --context-menu` : plus de verbe ; `reg query HKCR\SystemFileAssociations\.tga` ne trouve plus la clé si elle n'existait pas avant.

## Propriétés dans l'Explorateur, rotation (2026-12-12)

- [ ] Après `install --modules legacy` : un `.tga` d'exemple affiche dans le volet Détails (Alt+Maj+P) et l'onglet Détails des
  Propriétés : Dimensions (largeur x hauteur), Largeur, Hauteur, Profondeur de couleur, Résolution horizontale/verticale.
  `wickit props exemple.tga` les donne aussi (contrôlé par le script du Bac à sable).
- [ ] Une photo RAW d'un format WICKit (`.nef`, `.arw`, `.cr2`, `.dng`) : l'onglet Détails montre Appareil (fabricant,
  modèle), Objectif, Date de prise de vue, Vitesse d'obturation, Ouverture, ISO, Focale ; la vue Détails propose ces colonnes
  (clic droit sur l'en-tête › Plus…) et elles sont remplies. Si une valeur manque : noter laquelle (`wickit props`).
- [ ] Info-bulle au survol d'un `.dng` : date de prise de vue, dimensions, taille. Volet d'aperçu : mêmes champs que pour un JPEG.
- [ ] Recherche Windows : `appareil:Canon` ou `ISO:>800` trouve un RAW après indexation (délai normal de l'indexeur).
- [ ] `uninstall` : les listes `SystemFileAssociations\<ext>` ont disparu (ou la liste d'un autre programme est revenue).
- [ ] « Faire pivoter à droite » de l'Explorateur sur un RAW WICKit : noter ce que Windows fait (grisé, erreur, rien) ; sur
  une copie seulement.
- [ ] `wickit rotate copie.nef --right` : l'Explorateur (miniature, aperçu) et Photos montrent l'image tournée après
  rafraîchissement du cache de miniatures (`wickit clear-cache`) ; `--left` rend l'image d'origine, octet pour octet.
  Toujours sur une copie. Un RAW Canon CR3, un RAF, un JPEG XL : refusés (`unsupported_format`), fichier intact.
