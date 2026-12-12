# Application d'installation et runtime

> Extrait de `CLAUDE.md` le 2026-12-10. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.
> §10.1, §10.3 et §10.4 réécrits le 2026-12-10 (exe unique, modes Portable et Installer : voir `docs/DECISIONS.md`).

## 10. Application d'installation (WICKit)

> Décision du 2026-12-10 (voir `docs/DECISIONS.md`) : remplace l'installeur Inno Setup prévu au départ.

### 10.1 Principe

**Un seul fichier à télécharger : `WICKit.exe`**, sans zip ni installateur séparé. C'est l'application
WinUI 3 (C#, .NET autonome, Windows App SDK autonome), publiée en un seul exécutable qui **contient** la CLI
`wickit.exe` et les DLL des modules.

Au premier lancement, l'app propose deux modes :

| Mode | L'app (GUI) | Runtime : DLL, CLI, `install.json` |
|---|---|---|
| **Portable** | Reste où elle est (Téléchargements, clé USB…) ; elle ne s'installe pas | Copié dans `C:\Program Files\WICKit\` |
| **Installer** | Copiée aussi dans `C:\Program Files\WICKit\`, raccourci dans le menu Démarrer | Pareil |

- Dans les deux modes, les DLL sont **toujours** copiées dans Program Files, jamais enregistrées depuis le
  dossier de l'exe : elles ne doivent pas dépendre de l'emplacement de l'app (déplacée ou supprimée, les
  miniatures casseraient), et un dossier modifiable sans droits d'administrateur ne doit jamais contenir une
  DLL chargée par l'Explorateur et par les applications lancées en administrateur.
- Une seule invite UAC, au moment de copier dans Program Files.
- Interface moderne : Mica, thème clair/sombre suivant Windows.
- Choix des formats **par famille** (modules) ou **par extension**, généré depuis `formats.toml`.
- **Binaires précompilés** par défaut ; **compilation depuis les sources** en option avancée
  (vérifie VS Build Tools, affiche en direct le journal de `tools/build.ps1`).
- Toute action passe par `wickit.exe` (même logique que la CLI, pas de deuxième implémentation).
- **Mode silencieux** pour winget et les services informatiques : `WICKit.exe --install [--portable]
  --silent --modules heif,web [--ext +.jxl,-.flif]` (sans fenêtre, code de sortie de la CLI).
- Installateur **fait maison** (l'app + la CLI) : MSI/WiX, Inno Setup et MSIX écartés (voir `DECISIONS.md`).
- Pas de signature de code (décision de l'utilisateur, 2026-12-12) : SmartScreen peut avertir au premier lancement ;
  les releases publient un `SHA256SUMS` (`docs/RELEASING.md`).

### 10.2 Fonctions

1. **Installer, modifier, désinstaller** les modules et extensions cochés.
2. **État** : `doctor`, décodeur réellement choisi par WIC pour chaque format, ce que Windows ou un autre
   logiciel gère déjà (non coché par défaut), conflits (extensions du Store, Icaros…).
3. **Formats propriétaires** (SDK Blackmagic RAW, RED ; éventuellement Ghostscript, extension HEVC) :
   l'app ouvre la page officielle, surveille le dossier Téléchargements (`FOLDERID_Downloads`,
   téléchargement terminé, taille stable), vérifie le SHA-256 ou la signature Authenticode, puis active
   le module. Sélection manuelle du fichier et bouton « Passer » toujours possibles.
   CLI équivalente : `wickit fetch <sdk>`.
4. **Aperçu** avec la vraie vue de l'Explorateur (`IExplorerBrowser`, `FVM_THUMBNAIL`), mode avant/après ;
   s'appuie sur `wickit clear-cache` (cache des miniatures).
5. Options : décodeur HEVC (Media Foundation détecté / FFmpeg / libde265), encodeurs, conversion sRGB,
   prise en charge des extensions déjà gérées par Windows (décoché par défaut), pack d'icônes (§6.4).

### 10.3 Runtime et désinstallation

Contenu de `C:\Program Files\WICKit\` :

```
WICKit.exe          l'app (mode Installer seulement)
tools\wickit.exe    la CLI
modules\img_*.dll      les décodeurs (+ plugins à côté)
install.json           modules, extensions, icônes, clés sauvegardées, version, mode (portable / installer)
```

- La CLI fait tout le travail : `runtime install --from <paquet>` copie le runtime (fichiers en cours
  d'utilisation : renommés puis supprimés au redémarrage) ; en mode Installer elle copie aussi l'app et crée
  le raccourci du menu Démarrer.
- Entrée dans **Paramètres › Applications** dans les deux modes : `UninstallString` vers
  `tools\wickit.exe uninstall --all --elevate`, sauvegardée dans `install.json`. `uninstall --all` retire
  tout : décodeurs, registre restauré, raccourci, dossier (DLL verrouillées : suppression au redémarrage ou
  redémarrage de l'Explorateur). L'app peut aussi tout désinstaller.
- **Retour arrière** : si la copie ou l'enregistrement échoue en cours de route, tout est remis comme avant
  (le registre est déjà sauvegardé par la CLI ; les fichiers restent à traiter).
- L'exe portable n'écrit rien à côté de lui ; ses réglages vont dans `%LOCALAPPDATA%\WICKit\app-settings.json`.
- CLI équivalente : `wickit install --modules heif,web --ext +.jxl,-.flif`,
  `wickit uninstall [--all | --orphans]`, `wickit doctor`, `wickit status`, `wickit clear-cache`,
  `wickit fetch <sdk>`.

### 10.4 Installation existante : détection au lancement

Tout exe WICKit lancé plus tard (deuxième copie portable, version plus récente ou plus ancienne) retrouve
l'installation : l'entrée Paramètres › Applications donne le dossier (`InstallLocation`), son `install.json`
donne la version, le mode, les modules et les extensions.

| Cas détecté | Ce que fait l'app |
|---|---|
| Même version installée | Affiche l'état, gère les formats ; rien n'est recopié |
| L'exe est **plus récent** (`status.runtime.update_available`) | Bannière « Mettre à jour » : remplace le runtime en gardant les choix de formats |
| L'exe est **plus ancien** | Message « une version plus récente est installée » ; pas de retour arrière sans confirmation |
| Runtime installé en mode Portable, exe lancé en mode Installer | Copie seulement l'app et crée le raccourci |
| DLL enregistrées **depuis un autre dossier** avec un `install.json` (`status.other_installs`, `previous`) | Bannière « Retirer l'ancienne installation » (`uninstall --all --install-dir <dossier>`), puis réinstallation ici |
| Décodeurs enregistrés **sans `install.json`** (`orphan`) | Bannière « Nettoyer » (`uninstall --orphans`) |

Quelle CLI est utilisée : pour lire et modifier l'état, toujours la CLI **installée** ; la copie contenue dans
l'exe sert **seulement** à installer ou mettre à jour.

### 10.5 État (2026-12-10, mis à jour le 2026-12-12)

| Élément | État |
|---|---|
| CLI : `runtime install`, entrée Applications, `uninstall --all`, `clear-cache` | Fait (branche `feat/cli`) |
| CLI : `status.other_installs`, `update_available`, `uninstall --orphans`, `fetch` | Fait (branche `feat/ui`, testé en racine de test) |
| App : pages Formats, État (bannières), Paramètres, Composants externes, Icônes et aperçu | Écrit (branche `feat/ui`), pas encore vérifié à l'écran |
| Exe unique (publication en un seul fichier, CLI et modules contenus dedans) | Fait (2026-12-12) : `ui/tools/publish-app.ps1`, paquet extrait dans `%TEMP%` et vérifié (voir ci-dessous) |
| Choix Portable / Installer, copie de l'app, raccourci menu Démarrer, mode dans `install.json` | Fait (2026-12-12) : CLI `runtime install --app`, dialogue au premier lancement, bannière « Installer l'application » (§10.4) ; vérifié dans le Bac à sable (`tools/sandbox/test-app-install.ps1`, 26/26, paquet `release` legacy) |
| Exe plus ancien que l'installation : avertissement | Fait (2026-12-12) : bannière, sans bouton |
| Mode silencieux (`--install --silent`) | Fait (2026-12-12) : codes 0/1/2, journal `%TEMP%\WICKit-install.log` ; vérifié dans le Bac à sable (Installer et Portable, désinstallation, `%TEMP%` propre) |
| Retour arrière des fichiers en cas d'échec | Fait (2026-12-12) : première installation qui échoue = rien ne reste ; mise à jour = fichiers ajoutés retirés, `rolled_back` dans le JSON |
| Aperçu : fichiers d'exemple (option, bouton « Installer »), dossier `%LOCALAPPDATA%\WICKit\Exemples`, zip fabriqué par `tools/make-samples-pack.ps1` | Fait (2026-12-12) ; remplacé par le téléchargement automatique (ligne « Exemples téléchargés par l'app ») |
| Formats : recherche qui déplie/replie les cartes et met l'extension en évidence (état d'avant rétabli à l'effacement), « Appliquer (N) », fenêtre Appliquer / Revenir à l'état installé / Fermer (plus de bouton « Annuler les changements »), interrupteur de carte qui coche tout sauf ce que Windows gère déjà et ce que `formats.toml` ne recommande pas (cases cochables à la main : remplace le décodeur de Windows) | Fait (2026-12-12, branche `feat/app-formats2`) ; vérifié à l'écran |
| Composants manquants (générique par composant) : badge « ⚠ Nécessite Ghostscript » dès qu'on coche, choix à Appliquer (« Activer le reste sans EPS » / « Installer Ghostscript »), extensions en attente mémorisées (`app-settings.json`, `PendingComponentExtensions`), bannière « Ghostscript est installé : activer EPS maintenant ? » (une élévation) au prochain affichage de Formats | Fait (2026-12-12) ; servira pour HEVC et les SDK RAW/RED |
| Composants externes : « Ouvrir dans le navigateur », « Copier le lien », détection continue du téléchargement (`fetch --progress`), glisser-déposer ou « Choisir le fichier… » (`fetch --file`), signature vérifiée avant l'installateur, détection de l'installation terminée, « Retour aux formats » | Fait (2026-12-12) |
| Ghostscript : version minimale 10.03.1 (CVE-2023-36664, CVE-2024-29510) dans la détection, `doctor` et `fetch` | Fait (2026-12-12), testé (`test_cli`, `test_vector_registration`) |
| Dialogue Portable / Installer à l'ouverture | Fait (2026-12-12) : `MainWindow` l'affiche dès l'ouverture, quelle que soit la page, une fois par lancement, jamais en mode silencieux ; le choix est exécuté par la page État (progression et résultat) ; reste disponible depuis État (« Installer… ») |
| Page État refaite | Fait (2026-12-12) : résumé (installé, mode, version, formats actifs), actions groupées (installer ou mettre à jour, désinstaller, miniatures), au plus quelques bannières (anciennes installations regroupées en une seule), vocabulaire sans jargon, thèmes clair et sombre vérifiés |
| Extensions Microsoft du Store dans État | Fait (2026-12-12) : paquets connus par leur nom exact (`Microsoft.HEIFImageExtension`, `WebpImageExtension`, `RawImageExtension`, `HEVCVideoExtension`, `AV1VideoExtension`, `VP9VideoExtensions`, `WebMediaExtensions`, `MPEG2VideoExtension`, `AVCEncoderVideoExtension`, relevés avec `Get-AppxPackage`), bouton « Désinstaller… » avec confirmation (ce qui cesse de fonctionner, relais d'WICKit) ; `PackageManager.RemovePackageAsync`, utilisateur courant, sans élévation ; couche `IPackageSource` testée avec un faux, aucun vrai paquet retiré en test |
| Exemples téléchargés par l'app | Fait (2026-12-12) : plus de sélecteur de fichier ; source = URL GitHub (constante vide tant que la release n'existe pas), sinon `exemples-<version>.zip` + `.sha256` à côté de l'exe puis dans un dossier `builds\app` au-dessus de l'exe ou du dossier de travail ; aucune source : bouton grisé et phrase explicative ; barre de progression ; vérifications de `Samples.cs` inchangées |
| Signature de code | Non (décision de l'utilisateur, 2026-12-12) |

**Icônes (2026-12-12).** Le paquet, l'exe unique (`icons/` dans l'archive embarquée) et le runtime contiennent un
dossier `icons\` (un `.ico` par logo, voir `WINDOWS_INTEGRATION.md` §6.4), copié et listé dans `runtime.files` comme
le reste, donc retiré par `uninstall --all`. Page « Icônes et aperçu » (2026-12-12, ex-Paramètres) : un interrupteur, le choix « Seulement si le fichier n'a aucune icône » /
« Remplacer aussi l'icône des applications », la liste complète des extensions à cocher (celles décochées vont dans
`--icons-exclude`) et un bouton Appliquer qui envoie **une seule** commande `install --icons --replace-icons[=none]
--icons-exclude=…` (une autorisation administrateur) ; les choix sont aussi gardés dans `app-settings.json` tant que le
pack est désactivé. Paramètres garde le réglage « Menu Convertir en PNG / JPEG » : `install --context-menu` /
`uninstall --context-menu` ; `tools\wickitconvert.exe` est dans l'archive embarquée) appelle `install --icons` /
`uninstall --icons` (élévation comme toute écriture) ; la page Formats affiche le logo de chaque carte et de chaque
format (`FormatLogos`, PNG dans `Assets\Logos`).

### 10.8 « Ouvrir avec » et ouverture d'une image (2026-12-12)

En mode Installer, WICKit s'ajoute à « Ouvrir avec » de l'Explorateur pour chaque extension d'image activée (`install --open-with`,
activé par défaut, `uninstall --open-with` pour le retirer ; clés et limites : `WINDOWS_INTEGRATION.md` §6.7). `WICKit.exe "<fichier>"`
ouvre l'image dans la Visionneuse de photos Windows **avant** d'initialiser WinUI (aucune fenêtre WICKit, démarrage rapide) puis quitte ;
si la visionneuse est absente, une fenêtre simple propose d'ouvrir le dossier. Paramètres : case « Ajouter WICKit à "Ouvrir avec" (ouvre
l'image dans la Visionneuse de photos Windows) », grisée en mode Portable avec une phrase d'explication (le chemin de l'exe n'y est pas
stable). L'assistant de premier lancement l'annonce dans le Résumé (mode Installer avec formats). Le Bac à sable contrôle les clés, la
commande, l'absence de changement du programme par défaut, le lancement de la visionneuse et la désinstallation
(`tools\sandbox\guest-app-install.ps1`). Les mises à jour de l'app (`runtime install --app`) remettent le chemin à jour.

### 10.7 Assistant de premier lancement, mise à jour, extensions du Store (2026-12-12)

**Assistant.** Quand aucun runtime n'est installé et que l'assistant n'a pas été terminé (`app-settings.json`,
`WelcomeDone`), l'app affiche à la place de l'interface une page plein écran en quatre écrans : *Accueil*, *Mode*
(Installer ou Portable), *Formats* (« Activer les formats recommandés » ou « Passer »), *Résumé*. Rien ne change dans
Windows avant le Résumé, qui liste ce qui va changer (en Portable avec formats : décodeurs quand même dans Program Files
et entrée Paramètres › Applications pour tout désinstaller), puis **une seule** élévation pour tout (même lot que le mode
silencieux : `runtime install [--app]` puis `install` avec la sélection par défaut), barre de progression et résultat.
Portable + Passer ne change rien : aucune élévation. « Passer l'assistant » le ferme sans rien faire ; « Relancer
l'assistant » (page État) le rouvre. Le mode silencieux est inchangé. L'ancien dialogue `InstallOffer` est supprimé.
Pour les captures : `WICKIT_WELCOME=1` l'affiche sans lire l'état (et sans rien installer),
`WICKIT_WELCOME_STEP=0..3`, `WICKIT_WELCOME_MODE=portable`, `WICKIT_WELCOME_FORMATS=skip`.

**Version unique.** `project(WICKit VERSION x.y.z)` du `CMakeLists.txt` est la source : `ui/Directory.Build.props` la lit,
`WICKIT_VERSION` (CLI, `install.json`, `status`) en vient ; `vcpkg.json` et `kProductVersion` sont vérifiés par un test.
Comparaison SemVer (`-pre` plus ancien que la release, `+build` ignoré) : « installation plus ancienne/récente » ne
s'affiche que si les versions diffèrent.

**Page État.** Plus de bloc fixe : rien d'installé → « Installer » (copie seule, sans activer de format, choix
Installer/Portable) ; installé → « Mettre à jour » avec version installée et version de l'exe côte à côte, grisé si
identiques. En mode Installer la mise à jour passe `--app` (l'app installée est remplacée) seulement si l'exe est plus
récent ; jamais avec un exe plus ancien ; retour arrière de la CLI inchangé.

**Extensions Microsoft du Store.** Toutes les extensions connues sont listées. Installée : « Désinstaller… » ; absente :
« Obtenir dans le Store » (`ms-windows-store://pdp/?productid=…`, identifiants relus sur apps.microsoft.com ; recherche
par nom sans identifiant vérifié) sauf WebP et RAW (WICKit les gère). HEVC est « conseillé » (nécessaire pour HEIC),
HEIF n'est utile qu'avec HEVC, les extensions vidéo sont proposées pour lire les vidéos dans Films et TV. « Tout
désinstaller » retire d'un coup les extensions d'image que WICKit remplace entièrement, après une confirmation qui
liste ce qui cesse de fonctionner ; jamais les extensions vidéo ni HEVC.

### 10.6 Exe unique : construction et fonctionnement (2026-12-12)

**Modes (ajout du 2026-12-12).** Au premier lancement, quand aucun runtime n'est installé, l'app propose
« Installer » ou « Portable » (assistant de premier lancement, §10.7). Installer = `runtime install --from <paquet> --app
<cet exe>` : l'app est copiée en `<runtime>\WICKit.exe` (listée dans `runtime.files`), raccourci
`WICKit.lnk` dans le menu Démarrer de tous les utilisateurs (`FOLDERID_CommonPrograms`), `DisplayIcon` de
l'entrée Applications sur l'app. Une mise à jour lancée depuis un exe portable garde le mode Installer, l'app et
l'emplacement du raccourci. `uninstall --all` retire le raccourci. L'installation et la mise à jour passent toujours
par la CLI **du paquet embarqué** (jamais une CLI installée plus ancienne).

Mode silencieux : `WICKit.exe --install [--portable] --silent [--modules a,b] [--ext +.x,-.y]` ; sans fenêtre,
une seule demande d'élévation (runtime puis formats) ; sans `--modules`/`--ext`, sélection par défaut de la CLI.
Codes de sortie : 0 réussi, 1 échec, 2 arguments invalides ; résumé ajouté à `%TEMP%\WICKit-install.log`.

Test : `tools\sandbox\test-app-install.ps1 -Exe <exe publié>` (paquet `release` obligatoire : un paquet `dev`
dépend des DLL Debug de Visual C++, absentes d'un Windows neuf). Le script passe par un fichier `.wsb` avec
`LogonCommand`, car l'app WinUI a besoin d'une session ouverte. Le Bac à sable n'accepte qu'une session à distance à la fois : un
client arrêté de force la garde occupée plusieurs minutes, et le Bac à sable suivant affiche alors « too many sessions
established to that server » sans exécuter son `LogonCommand`. Le script ferme donc ses Bacs à sable par `wsb stop`,
attend qu'aucun autre ne soit ouvert, détecte le démarrage du script invité (fichier `started`) et relance une fois au
bout de 3 minutes. Deux tests d'affilée passent ainsi sans attente (≈ 1 min 30 chacun, 2026-12-12).

- **Construction** : `ui\tools\publish-app.ps1 -Package <BuildRoot>\release\package` met `tools\wickit.exe` et
  `modules\*` dans `package.zip`, écrit `package.json` (version de l'app, SHA-256 de chaque fichier), puis
  `dotnet publish` en un seul fichier autonome avec ces deux ressources. Le script refuse un paquet compilé avec ASan
  (preset `dev`) sauf `-AllowAsan` (test local), puis lance l'exe et attend sa fenêtre.
- **Au lancement** (`WICKit.Core.EmbeddedPackage`) : si aucune CLI n'est trouvée (ni à côté de l'app, ni dans
  le runtime installé), le paquet est extrait dans `%TEMP%\WICKit-package-<aléatoire>\`. L'extraction refuse
  un nom hors de `tools/` et `modules/` ou contenant `..`, un fichier absent du manifeste, et une empreinte différente.
- **Avant chaque commande administrateur** lancée depuis ce dossier, toutes les empreintes sont revérifiées
  (`%TEMP%` est modifiable sans droits d'administrateur).
- **Nettoyage** : le dossier est supprimé à la fermeture. Un dossier laissé par un lancement précédent (CLI encore
  en cours, plantage) est supprimé au lancement suivant, sauf s'il appartient à une app encore ouverte (fichier
  verrou `.wickit-in-use`).
- **Versions** : l'app compare la version de son paquet à celle du runtime installé : bannière « Mettre à jour » si
  elle est plus récente, avertissement « une version plus récente est installée » si elle est plus ancienne
  (rien n'est remplacé).
