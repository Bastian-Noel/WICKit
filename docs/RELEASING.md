# Publier une version

Procédure de publication sur GitHub. Les workflows (`.github/workflows/ci-native.yml`, `ci-app.yml`, `release.yml`) n'ont pas pu être exécutés
avant le premier envoi : voir « À vérifier au premier envoi » en bas.

## Ce que produit une release

Une release **en brouillon, marquée préversion** (0.x) contient :

| Fichier | Contenu |
|---|---|
| `WICKit.exe` | L'exe unique : application WinUI 3 + CLI + codecs du preset `release` (`ui/tools/publish-app.ps1`) |
| `WICKit-runtime-<version>-x64.zip` | Le paquet runtime : `tools\`, `modules\`, `icons\`, `licenses\`, `LICENSE`, `THIRD_PARTY_NOTICES.md` |
| `exemples-<version>.zip` | Le pack de fichiers d'exemple de la page Aperçu (`tools/make-samples-pack.ps1`) ; son `.sha256` n'est pas joint, la somme est dans `SHA256SUMS` |
| `SHA256SUMS` | Empreintes SHA-256 des fichiers ci-dessus (`<hash> *<nom>`) |

Les notes sont la section `## [<version>]` de `CHANGELOG.md`, suivie d'un texte fixe (empreintes, exe non signé, licences).
Pas de signature de code (décision du 2026-12-12) : le texte le dit, et l'empreinte est le moyen de vérification.
Le paquet public ne contient pas de décodeur HEVC logiciel (`docs/LICENSING.md` § 5) : ne jamais publier `full`.

## Faire une release

1. Sur `main`, tout est fusionné et `CI` est vert.
2. Choisir le numéro (SemVer). Le changer à **un seul endroit** : `<Version>` dans `ui/Directory.Build.props`
   (c'est aussi la version de la CLI et du paquet). Mettre à jour `vcpkg.json` (`version`) si on veut la garder alignée.
3. `CHANGELOG.md` : renommer `## [Unreleased]` en `## [x.y.z] - AAAA-MM-JJ`, rouvrir un `## [Unreleased]` vide, mettre à jour
   les liens de comparaison en bas du fichier.
4. Vérifier `docs/LICENSING.md` § 7 (points ouverts) et que `THIRD_PARTY_NOTICES.md` reflète les versions des ports.
5. Valider le commit sur `main`, puis créer l'étiquette **égale à la version précédée de `v`**, avec un suffixe
   éventuel pour une préversion (`v0.3.0-beta.1`), et la pousser :

   ```powershell
   git tag -a v0.3.0-beta.1 -m "WICKit 0.3.0 beta 1"
   git push origin v0.3.0-beta.1
   ```

   Pousser l'étiquette **ne lance plus rien** : une compilation `release` à froid sur GitHub dure des heures.
6. Deux façons de fabriquer la release :
   - **Sur GitHub** : *Actions* › *Release* › *Run workflow*, en choisissant l'étiquette. Le workflow compile le preset
     `release`, lance les tests rapides, rassemble les licences, publie l'exe, fabrique le pack d'exemples, calcule
     `SHA256SUMS` et crée la release **en brouillon, préversion**. Lancé sur une branche, il ne fait que l'artefact
     `release-assets` (7 jours), sans release.
   - **Depuis la machine de développement** (première bêta) : `tools\build.ps1 -Preset release`,
     `tools\collect-licenses.ps1`, `ui\tools\publish-app.ps1`, Bac à sable, puis `gh release create <étiquette> --draft
     --prerelease` avec les mêmes fichiers et les mêmes notes que le workflow.
7. Ouvrir le brouillon, relire les notes, **télécharger `WICKit.exe` et le tester** dans le Bac à sable
   (`tools\sandbox\test-app-install.ps1 -Exe <exe>`) : installation Portable et Installer, désinstallation.
   Puis cliquer *Publish release*.

## Quand la CI tourne

- `ci-native.yml` (codecs, CLI, tests C++) : seulement si `core/`, `modules/`, `app/`, `tests/`, `cmake/`, `ports/`,
  `triplets/`, `assets/icons/`, les fichiers vcpkg/CMake ou `formats.toml` changent. Sur `main`, une exécution n'est
  jamais annulée par l'envoi suivant (sinon le cache vcpkg n'est jamais rempli) ; sur une pull request, seule la
  dernière compte. Le cache n'est enregistré que depuis `main`. Plus d'envoi du paquet `dev` (Debug + ASan, inutile).
- `ci-app.yml` (tests C#) : seulement si `ui/` change. Résultats joints seulement en cas d'échec.
- Les changements de documentation, README, wiki ou images ne lancent rien.
- `release.yml` : manuel uniquement.

## Renseigner l'URL et le SHA-256 des exemples dans `Samples.cs`

L'application télécharge elle-même le pack d'exemples : `SamplesStore.DownloadUrl` et `SamplesStore.DownloadSha256`
(`ui/src/WICKit.Core/Samples.cs`) sont vides tant qu'aucun hébergement n'existe, et le bouton est alors grisé.
Le zip n'étant pas dans l'exe, **son hash ne dépend pas de l'exe** :

1. Après la première release publiée, relever l'adresse du fichier, de la forme
   `https://github.com/<propriétaire>/WICKit/releases/download/v<version>/exemples-<version>.zip`, et son SHA-256
   (ligne `exemples-<version>.zip` de `SHA256SUMS`, ou `Get-FileHash`). L'application n'accepte que `https://` et un
   SHA-256 de 64 caractères hexadécimaux (`DownloadAvailable`).
2. Mettre ces deux constantes dans `Samples.cs`, ajouter une entrée au CHANGELOG, publier la version suivante : le
   téléchargement devient actif dans cette version et les suivantes tant que le fichier reste en ligne.
3. Un lien lié à une version précise reste valable pour toutes les versions ultérieures de l'app, même si le pack change
   plus tard (une nouvelle version du pack = nouvelle URL + nouveau SHA-256 + nouvelle release de l'app). Si l'on préfère
   une URL stable, créer une release dédiée `samples-1` (jamais supprimée) portant le zip, et ne mettre à jour la
   constante que quand le pack change.
4. Régénérer le pack seulement si les formats ou les échantillons e2e changent ; `make-samples-pack.ps1` signale les
   extensions sans exemple et les RAW écartés pour leur licence.

## Après la publication

- Le dépôt est `Bastian-Noel/WICKit` (liens déjà renseignés dans `README.md`, `README.fr.md`, `CHANGELOG.md`,
  `.github/ISSUE_TEMPLATE/config.yml`).
- Dans *Settings* : protection de `main` (CI obligatoire). *Dependabot* et *Private vulnerability reporting* restent désactivés
  (choix de l'utilisateur, 2026-12-12) ; les signalements de sécurité passent par `SECURITY.md`.
- Si un décodeur change de licence ou qu'une dépendance est mise à jour : `docs/LICENSING.md`, puis
  `tools/collect-licenses.ps1`.

## À vérifier au premier envoi

Les workflows n'ont jamais tourné. Points à surveiller dans l'ordre :

1. **`ci-native.yml` › `native`** : la durée du premier passage (dépendances compilées : FFmpeg, libjxl, OpenEXR, resvg via
   cargo) ; si elle dépasse 3 h, retirer le HEVC logiciel du preset `dev` en CI ou passer à `-Modules`. Les passages
   suivants doivent restaurer le cache (`vcpkg-cache`, clé `vcpkg-dev-<hash>`).
2. **Cache** : `tools/build.ps1` garde `VCPKG_BINARY_SOURCES` s'il est défini ; vérifier dans le journal la ligne
   `vcpkg binary cache: clear;files,…\vcpkg-cache,readwrite`.
3. **vcpkg** : `VCPKG_INSTALLATION_ROOT` (`C:\vcpkg`) est utilisé ; la baseline de `vcpkg-configuration.json` doit pouvoir
   être récupérée depuis ce clone (sinon : `git -C C:\vcpkg fetch --unshallow`).
4. **ASan** : le runtime `clang_rt.asan_dynamic` doit être présent avec Visual Studio du runner ; les tests de fuzz ne
   tournent pas en `quick`.
5. **Tests dépendant de Windows** : certains tests comparent avec les décodeurs de Windows (WebP, HEIF…) ou lisent
   le registre ; le runner est un Windows Server : vérifier qu'aucun test ne suppose une extension du Store.
6. **`app`** : le SDK .NET 10 (`10.0.x`) doit être installable par `setup-dotnet`, et `dotnet test` doit pouvoir restaurer le
   Windows App SDK depuis `ui/nuget.config`.
7. **`release.yml`** : le SDK Windows App SDK/WinUI en publication autonome sur le runner ; la taille de l'exe ; l'étape
   « Sample files pack » (`continue-on-error`) : elle a besoin des sorties e2e (`modules\<m>\e2e_work`) de l'arbre
   `out/build/release` et du téléchargement `fetch_raw.ps1` (réseau, raw.pixls.us) ; si elle échoue, la release est
   créée sans exemples et les notes le disent.
8. **Licences** : `collect-licenses.ps1` doit trouver `share\<port>\copyright` dans `out/build/release/vcpkg_installed/x64-windows-static`
   (ports absents du preset `release` : `ffmpeg`, `jasper` sont ignorés ; tout autre manque fait échouer l'étape).
9. **`gh release create`** : le jeton `GITHUB_TOKEN` du workflow suffit ; les workflows doivent avoir les droits
   d'écriture (Settings › Actions › General › Workflow permissions) si le dépôt est restreint.
10. Les licences ne sont pas encore embarquées dans l'exe lui-même (le paquet embarqué ne contient que `tools\`, `modules\`,
    `icons\`) : elles figurent dans le zip runtime et `THIRD_PARTY_NOTICES.md` est dans l'exe ; brancher `licenses\` et `LICENSE`
    dans `publish-app.ps1` est un travail restant (`docs/LICENSING.md` § 8).
