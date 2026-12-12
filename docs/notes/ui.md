# Notes de l'application WinUI 3 (branche `feat/ui`)

Notes de travail ; l'état de référence est dans `docs/INSTALLER.md` §10.5.
## Jalon 4 : composants externes, bannières d'état, vue Explorateur

### Fait
- Contrat (`Contract.cs`, `CliRunner.cs`) : `runtime.update_available` / `running_from_runtime`, `other_installs[]`,
  `FetchList` / `SdkInfo` / `FetchResult`, `GetFetchListAsync`, `FetchAsync` (annulation = processus tué, résultat
  `Cancelled`), `UninstallOrphansAsync`, constructeurs de commandes `CliCommands` (mise à jour du runtime, retrait d'une
  ancienne installation, orphelins). `FakeWICKit` répond à `fetch` et aux nouveaux champs ; tests dans `FetchTests.cs`.
- Page « Composants externes » (`ComponentsPage`, `SdkRow`) : liste, Télécharger (progression, Annuler), Choisir le
  fichier…, résumé fichier / signataire / SHA-256, ContentDialog de consentement. `InstallerLauncher` ne lance le fichier
  qu'après le clic, rehache le fichier (taille + SHA-256 de la CLI) et utilise ShellExecute, verbe `open`. Un fichier refusé
  (`signature_invalid`, `publisher_mismatch`, `timeout`) n'a aucun bouton de lancement. Quitter la page annule le téléchargement.
- État : bannières InfoBar « Mettre à jour », « Retirer l'ancienne installation » (avec confirmation), « Nettoyer ».
- Aperçu : `PreviewPage` + `ExplorerHost` (IExplorerBrowser en interop COM classique, vue en miniatures, dossier Images par
  défaut, Choisir un dossier…, Actualiser, Vider le cache). La vue est détruite en quittant la page et recréée au retour ;
  rectangle recalé sur SizeChanged, LayoutUpdated et XamlRoot.Changed (DPI).

### Non vérifié
- La vue Explorateur n'a pas été observée à l'écran (la capture d'écran tentée montrait une autre fenêtre) : l'alignement,
  le DPI et le recouvrement par les popups XAML (ContentDialog, InfoBar globale en bas, volet de navigation en mode compact)
  sont à contrôler visuellement. Aucun ContentDialog n'est ouvert pendant que la vue existe.
- Le lancement réel d'un installateur signé (ShellExecute + UAC) et un vrai `fetch` contre la CLI réelle : testés seulement
  avec `FakeWICKit` et un lanceur simulé.
- Les bannières d'état n'ont pas été vues à l'écran (logique non extraite, pas de test unitaire dédié).
- « Actualiser » repose sur `EBO_ALWAYSNAVIGATE` (nouvelle navigation vers le même dossier), pas sur `IShellView::Refresh`.

### GUID COM vérifiés
Source : Windows SDK 10.0.26100.0, `Include\10.0.26100.0\um\ShObjIdl.h` et `ShObjIdl_core.h`.
- CLSID_ExplorerBrowser `{71F96385-DDD6-48D3-A0C1-AE06E8B055FB}` : `ShObjIdl.h` ligne 7695 (`DECLSPEC_UUID`).
- IID_IExplorerBrowser `{DFD3B6B5-C10C-4BE9-85F6-A66969F402F6}` : `ShObjIdl_core.h` ligne 16382 (`MIDL_INTERFACE`). L'ordre des
  méthodes de l'interface COM suit le même en-tête. `FVM_THUMBNAIL` = 5, `FWF_NONE` = 0, `FOLDERSETTINGS {UINT ViewMode; UINT fFlags}`.

### Bug : l'app se relançait en boucle
L'app s'appelle `WICKit.exe` ; `CliLocator` prenait `<dossier de l'app>\wickit.exe` (même fichier, Windows ignore la casse)
pour la CLI, donc chaque lecture d'état relançait l'app. Corrigé dans `CliLocator.Locate` (paramètre `selfPath`, par défaut
`Environment.ProcessPath`, jamais renvoyé) avec un test dans `RunnerTests.cs`.

## Internationalisation (branche `feat/i18n`)

Choix et raisons : `docs/DECISIONS.md` (« Application en six langues »).

- Textes dans `ui/src/WICKit.Core/Resources/Strings*.resx` (en = référence neutre, fr, es, de, it, pt) ; accès par `Loc`
  (Core) et `{local:Loc Key=…}` en XAML. Langue choisie une fois au démarrage (`AppLanguage.Startup`), changement
  dans Paramètres → redémarrage de l'application.
- Vérifié : l'exe publié en fichier unique contient les assemblages satellites (aucune DLL à côté de l'exe) et
  affiche l'allemand / l'anglais selon le réglage (`WICKIT_APP_SETTINGS` avec `{"Language":"de"}`).
- Ajouter une clé : l'ajouter dans les six fichiers (le test `LocalizationResourcesTests` échoue sinon).
  Ajouter une langue : `Languages.Supported`, un `Strings.<code>.resx`, `SatelliteResourceLanguages` dans
  `ui/Directory.Build.props`.
- Captures : `docs/notes/i18n/{en,de}-{formats,settings,status}.png`.
- Limites : les messages libres de la CLI (en français) ne s'affichent tels quels que si l'application est en
  français ; `ui/tools/screenshots.ps1` suppose l'interface française ; l'assistant de bienvenue n'a pas de sélecteur
  de langue (il suit Windows ou le réglage).