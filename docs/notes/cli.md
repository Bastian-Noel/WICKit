# Notes de l'agent `cli` (branche `feat/cli`)

Rédigé par l'agent CLI, à fusionner par le coordinateur (`PROGRESS.md`, `DECISIONS.md`). Langue : français ;
code et identifiants en anglais. Périmètre : `omnicodec.exe` pour une première bêta « images seules »
(`CLAUDE.md` §10.3, §6.3, §6.4, §11.3) et le contrat JSON avec l'app WinUI 3 (`docs/CLI_JSON.md`).

## 1. État

| Élément | État | Tests | Remarques |
|---|---|---|---|
| `--json` sur `list`, `status`, `doctor`, `install`, `uninstall`, `runtime install`, `clear-cache` | ✅ | `cli.e2e` (chaque sortie lue par `json.loads`), Bac à sable (ConvertFrom-Json) à lancer | Contrat recopié dans `docs/CLI_JSON.md`, champs en plus documentés |
| Codes de sortie du contrat : 0 / 1 / 2 | ✅ | `cli.e2e`, tests `*.registration.e2e` mis à jour | **Changement** : avant, 1 = usage, 2 = échec, 4 = `doctor` en défaut |
| `status` (`windows_decoder` via `wic_inventory`, `wic_choice` via `CreateDecoderFromStream` sur un échantillon) | ✅ | `cli.e2e` (forme), Bac à sable (`wic_choice` = OmniCodec pour les extensions legacy) | `wic_choice` = `null` sans échantillon (§3) |
| `runtime install --from <paquet>` → `C:\Program Files\OmniCodec` (`tools\`, `modules\`, `install.json`) | ✅ | `cli.e2e` (dossier de travail), `cli.runtime` | Mise à jour idempotente, fichiers en cours d'utilisation (§4) |
| Entrée Paramètres › Applications (clé `Uninstall\OmniCodec`) | ✅ | `cli.e2e` (racine de test), `cli.runtime`, Bac à sable | Valeurs vérifiées : `docs/WINDOWS_REFERENCE.md` |
| `uninstall --all` : modules, clés restaurées, entrée Applications, fichiers et dossier | ✅ | `cli.e2e` : arbre de registre identique, dossier supprimé après la fin du processus | DLL verrouillées : au redémarrage (§4) |
| `clear-cache` (gestionnaire de nettoyage + `thumbcache_*.db`, `--restart-explorer`) | ✅ écrit | `cli.e2e` sur un faux dossier (fichier verrouillé signalé) | Gestionnaire et Restart Manager **jamais exécutés ici** (vrai cache de l'utilisateur) : Bac à sable |
| Élévation : `elevation_required`, aucune invite UAC | ✅ | `cli.e2e` (non élevé) | Exception : `uninstall --all --elevate` (§5) |
| `fetch <sdk>` | ❌ `E_NOTIMPL` | `cli.e2e` | `"error": "not_implemented"`, code 1 (jalon 4) |
| Pack d'icônes (§6.4) | ❌ pas commencé | — | `status` renvoie `"icons": {"enabled": false}` ; noms de valeurs ProgID/DefaultIcon non vérifiés |

### Résultats des tests (2026-12-10, preset `dev` uniquement, consigne de l'humain)

- `-Modules legacy,web` : 18/18 (dont `cli.e2e` et `cli.runtime` nouveaux ; fuzz 20 s).
- Preset `dev` complet : voir §8 (rempli à la fin).
- Aucun avertissement à /W4.
- Bac à sable : **non lancé** (consigne : le coordinateur le lance). Ce qu'il doit regarder : §7.

## 2. Contrat JSON

Implémenté tel quel (`docs/CLI_JSON.md`, prose française, JSON identique au contrat). Champs ajoutés (permis) :
`status` → `install_dir`, `root`, `wic_inventory`, `modules[].wic`, `extensions[].wic_choice_sample` ;
`install` → `not_selected`, `warnings`, `dry_run` ; `uninstall --all` → `runtime_removed`, `files`,
`deleted_after_exit`, `reboot_required` ; `runtime install` → `runtime`, `files`, `reboot_required` ;
`clear-cache` → `cache_dir`, `handler`, `deleted`, `locked`, `restart_explorer_needed`, `explorer_restarted`.
Avec `--json`, tout le texte humain part sur stderr (stdout = un seul document), y compris les erreurs
d'arguments (code 2, document `"ok": false`).

## 3. `status` et `wic_choice`

- `windows_decoder` : premier décodeur WIC qui n'est pas à nous, déclare l'extension et démarre
  (`core/wic_inventory`, une seule énumération pour tous les modules : surcharge de
  `defaultExtensionsForMachine` qui prend l'inventaire).
- `wic_choice` : `CreateDecoderFromStream` + `GetDecoderInfo` comme `omniprobe` en mode système. Un flux
  construit à partir des seuls motifs ne marche pas (WIC appelle ensuite `QueryCapability`, qui valide tout
  l'en-tête). Il faut donc un vrai fichier : `--samples DIR`, sinon `<dossier d'installation>\samples`.
  **Le paquet ne contient pas d'échantillons** : tant que l'app n'en fournit pas, `wic_choice` est `null`.
  Question ouverte pour le coordinateur : livrer un dossier `samples\` (petits fichiers produits par les tests
  e2e) dans le paquet ?

## 4. Runtime, mise à jour, fichiers en cours d'utilisation

- `runtime install --from <paquet>` copie `tools\*` et `modules\*` du paquet (sans `.pdb`/`.ilk`) dans
  `--runtime-dir`, sinon `FOLDERID_ProgramFiles\OmniCodec` ; écrit `install.json` (section `runtime` : dossier,
  version, liste des fichiers, clé de l'entrée Applications) puis l'entrée Applications.
- Idempotent : un fichier identique (taille + octets) n'est pas réécrit ; un fichier retiré du paquet est
  supprimé du runtime ; les modules déjà enregistrés sont réenregistrés depuis les nouveaux fichiers (nouvelles
  clés, motifs…) ; des modules enregistrés depuis le dossier du paquet (ou de l'exe) sont déplacés vers le runtime.
- Une fois le runtime installé, toute copie d'`omnicodec.exe` travaille sur lui : le dossier d'installation par
  défaut est lu dans `InstallLocation` de l'entrée Applications de la racine (HKLM ou racine de test).
- Fichier en cours d'utilisation (DLL chargée par l'Explorateur, exe lancé) : on ne peut ni l'écraser ni le
  supprimer, mais on peut le **renommer** (la section d'image garde le fichier ouvert avec
  `FILE_SHARE_DELETE`). Remplacement = copie `<nom>.new`, renommage de l'ancien en `<nom>.old-<n>`, renommage
  du nouveau, puis suppression de l'ancien tout de suite ou au redémarrage (`MoveFileExW`
  `MOVEFILE_DELAY_UNTIL_REBOOT`, administrateurs seulement) ; le `runtime install` suivant supprime aussi les
  `*.old-*` restants. Vérifié dans `cli.e2e` avec une DLL projetée en image (`LOAD_LIBRARY_AS_IMAGE_RESOURCE`).
- `uninstall --all` : retire les modules (restauration des valeurs sauvegardées), l'entrée Applications et les
  clés parentes créées, puis les fichiers listés dans `install.json`, puis `install.json`, puis les dossiers
  (vides) du plus profond au dossier racine. Fichiers verrouillés par un autre processus : suppression au
  redémarrage (dossiers aussi, après leurs fichiers : `PendingFileRenameOperations` est traité dans l'ordre),
  `"reboot_required": true`. Option `--restart-explorer` : Restart Manager sur ces fichiers.
- L'exe lancé depuis le runtime (cas de l'entrée Applications) ne peut pas se supprimer lui-même : une copie
  temporaire (`%TEMP%\OmniCodec-cleanup-<pid>`, commande interne `cleanup-after <pid> <chemins>`) attend la fin
  du processus puis supprime exactement les chemins restants (dossiers seulement s'ils sont vides). Elle
  programme sa propre suppression au redémarrage (administrateur) ou reste dans `%TEMP%`. Vérifié dans
  `cli.e2e` : le dossier du runtime disparaît.

## 5. Élévation

- Écritures HKLM / Program Files (`install` hors `--dry-run`, `uninstall`, `runtime install`) : code 1,
  `"error": "elevation_required"` si le jeton n'est pas élevé (`TokenElevation`), **avant toute écriture**.
  Avec `--test-root`, pas de vérification (racine HKCU).
- `clear-cache` n'exige pas l'élévation (cache de l'utilisateur ; une élévation avec un autre compte viderait le
  cache de ce compte) : écart assumé avec le titre « Write commands (elevation required) » du contrat, cohérent
  avec sa règle (« commands that write HKLM/Program Files »).
- **Décision à valider par l'humain** : Paramètres › Applications lance `UninstallString` sans élévation ;
  sans rien faire, la désinstallation depuis Paramètres échouerait avec `elevation_required`. `UninstallString`
  contient donc `--elevate`, qui (avec `uninstall --all` seulement) relance la CLI avec `runas` (une invite UAC)
  et attend son code. L'app ne l'utilise jamais. Non vérifié : le comportement exact de Paramètres (Bac à sable,
  test manuel §7).

## 6. Décisions proposées (format DECISIONS)

## 2026-12-10 — CLI : codes de sortie du contrat JSON
Contexte : contrat CLI/app (`docs/CLI_JSON.md`) : 0 succès, 1 échec, 2 arguments invalides.
Décision : appliqué à toutes les commandes, avec ou sans `--json` ; `doctor` renvoie 1 s'il trouve une erreur ou
un avertissement (les `info` ne comptent pas).
Alternatives écartées : garder 1/2/4 hors `--json` (deux conventions pour le même exe).
Conséquences : tests `*.registration.e2e` mis à jour (`code=2` pour une extension inconnue ou non écrite,
`doctor` → 1).

## 2026-12-10 — Runtime dans Program Files : fichiers en cours d'utilisation
Contexte : `CLAUDE.md` §10.3 ; les DLL du runtime peuvent être chargées par l'Explorateur pendant une mise à jour
ou une désinstallation, et l'exe de l'entrée Applications est lui-même dans le dossier à supprimer.
Décision : remplacement par renommage (`<nom>.old-<n>`) puis suppression immédiate ou au redémarrage
(`MOVEFILE_DELAY_UNTIL_REBOOT`) ; à la désinstallation, suppression au redémarrage des fichiers verrouillés,
`--restart-explorer` (Restart Manager) en option ; l'exe en cours se fait supprimer par une copie temporaire
qui attend sa fin.
Alternatives écartées : arrêter l'Explorateur systématiquement (perturbant) ; laisser le dossier.
Conséquences : `"reboot_required"` dans le JSON ; l'app peut proposer `--restart-explorer`.

## 2026-12-10 — Entrée Paramètres › Applications : valeurs écrites
Contexte : règle 9 ; pages Microsoft de Windows Installer (seule documentation de la clé `Uninstall`).
Décision : `DisplayName`, `DisplayVersion`, `Publisher` (« OmniCodec »), `InstallLocation`, `UninstallString`,
`EstimatedSize` (DWORD, Ko), `NoModify` (DWORD 1). Pas de `NoRepair`, `DisplayIcon`, `InstallDate`,
`VersionMajor/Minor` : nom, type ou format absents des pages consultées. La clé est une clé possédée
(`install.json`, section `runtime`), supprimée en bloc par `uninstall --all`.
Conséquences : icône générique dans Paramètres ; à revoir si l'humain veut `DisplayIcon` (vérifier une source).

## 2026-12-10 — `uninstall --all --elevate` pour l'entrée Applications
Voir §5. **À confirmer par l'humain** (seule invite UAC que la CLI peut afficher).

## 2026-12-10 — `clear-cache` : gestionnaire de nettoyage puis suppression, sans élévation
Contexte : §10.2.4 ; cache dans `%LOCALAPPDATA%\Microsoft\Windows\Explorer\thumbcache_*.db`, verrouillé par
l'Explorateur.
Décision : 1) gestionnaire « Thumbnail Cache » de `VolumeCaches` (`IEmptyVolumeCache`, méthode documentée) ;
2) suppression des `thumbcache_*.db` restants ; 3) avec `--restart-explorer`, Restart Manager. Pas d'élévation.
Conséquences : sans `--restart-explorer`, le JSON peut dire `restart_explorer_needed: true`.

## 7. Ce que le coordinateur doit vérifier dans le Bac à sable

`tools/sandbox/test-registration.ps1` (le script invité est lancé en System ; les commandes « utilisateur »
sont lancées par le script hôte avec `wsb exec -r ExistingLogin`). Les deux scripts passent
`Parser::ParseFile` sans erreur (PowerShell 7 et Windows PowerShell 5.1). Points nouveaux :

1. `runtime install --from C:\OmniCodec\package --json` depuis le paquet (dossier en lecture seule) :
   `ok`, chemin `C:\Program Files\OmniCodec`, fichiers copiés ; second appel : aucun fichier copié.
2. Entrée Applications : `DisplayName`, `InstallLocation`, `UninstallString`, `EstimatedSize` > 0, `NoModify`
   = 1, `DisplayVersion`, `Publisher`. Le journal note si `Get-Package -ProviderName Programs` la voit.
3. `install --json` depuis le runtime, `doctor` texte et `--json`, DLL enregistrées sous Program Files.
4. `status --json --samples …` : `runtime.installed`, et `wic_choice` contient « OmniCodec » pour les extensions
   legacy cochées (mécanisme du mode système d'omniprobe). Les autres valeurs sont dans le journal.
5. `uninstall --all --json` lancé depuis `C:\Program Files\OmniCodec\tools\omnicodec.exe` : registre identique
   à l'instantané (clés des codecs), entrée Applications absente, `install.json` absent, **dossier supprimé
   en moins de 30 s** (sinon le détail donne `reboot_required` et les fichiers restants).
6. Session utilisateur : `clear-cache --json` analysable, `ok`, gestionnaire exécuté (`handler.run` = true,
   résultat noté) ; `clear-cache --restart-explorer --json` : plus aucun fichier verrouillé (l'Explorateur
   redémarre : regarder qu'il revient bien).
7. Information seulement : `install --json` non élevé dans la session utilisateur (on attend
   `elevation_required` si le compte du Bac à sable a l'UAC ; noté « INFO », pas un échec).
8. Toutes les vérifications précédentes du script (décodage par WIC, formats Windows intacts, regsvr32,
   sélection par défaut) restent valables : `doctor` et `install` lisent maintenant le runtime.

Tests manuels à ajouter à `docs/MANUAL_TESTS.md` (non modifié) : Paramètres › Applications affiche
« OmniCodec », sans bouton « Modifier » ; « Désinstaller » lance une invite UAC puis retire tout (dossier compris).

## 8. Fichiers touchés

Dans le périmètre : `app/omnicodec/` (`main.cpp` réécrit, `files.*`, `thumbcache.*`, `CMakeLists.txt` :
bibliothèque `omnicodec_cli`, liens `rstrtmgr`, `shlwapi`), `docs/CLI_JSON.md`, `docs/notes/cli.md`,
`tests/e2e/test_cli.py`, `tests/unit/test_runtime.cpp`, `tools/sandbox/test-registration.ps1`,
`tools/sandbox/guest-registration-test.ps1`.

Changements hors du module (additifs) :
- `core/include/omni/core/installer.h`, `core/src/installer.cpp` : `RuntimeState`, `InstallState::runtime`
  (lu seulement s'il est présent : anciens `install.json` acceptés), `Installer::applyRuntime`, `removeRuntime`,
  `empty()` ; `Issue` gagne `code`, `severity`, `extension`, `messageFr` (initialisation agrégée existante
  inchangée) ; `check()` vérifie aussi les fichiers du runtime et l'entrée Applications.
- `core/include/omni/core/wic_inventory.h`, `core/src/wic_inventory.cpp` : surcharge de
  `defaultExtensionsForMachine` prenant l'inventaire (l'ancienne l'appelle).
- `tests/CMakeLists.txt` : `cli.e2e` (si `img_legacy` existe), `cli.runtime`.
- `tests/e2e/test_registration.py`, `test_web_registration.py`, `test_raw_registration.py`,
  `test_pro_registration.py`, `test_layers_registration.py`, `test_vector_registration.py` : codes de sortie.
- `docs/WINDOWS_REFERENCE.md` : sections « Entrée Paramètres › Applications » et « Nettoyage de disque ».

## 9. Non fait / non vérifié

- Pack d'icônes (§6.4) : pas commencé (ProgID `OmniCodec.<ext>`, `DefaultIcon`, `FriendlyTypeName`,
  `OpenWithProgids`, test `AssocQueryStringW(ASSOCSTR_DEFAULTICON)`) ; noms de valeurs à vérifier avant.
- `fetch` (écrit sur la branche `feat/ui`, `app/omnicodec/fetch.cpp`) : catalogue réduit à Ghostscript. **À
  confirmer sur un vrai téléchargement** : l'adresse de la page (`https://ghostscript.com/releases/gsdnld.html`),
  le motif du nom (`gs*w64.exe`) et le nom du signataire (on attend qu'il contienne « Artifex »). Testé seulement
  avec des fichiers non signés (`signature_invalid`) : le cas d'un fichier correctement signé n'est pas couvert
  par les tests automatiques.
- Installations précédentes (`status.other_installs`, `doctor` `other_install` / `orphan_registration`,
  `uninstall --orphans`) : testées dans la racine de test seulement ; les clés d'extension d'un orphelin ne sont
  pas restaurées (pas de sauvegarde).
- Jamais exécutés sur cette machine (règle 6) : écriture HKLM, `MoveFileEx` au redémarrage, gestionnaire de
  nettoyage du cache, Restart Manager, `--elevate` (runas).
- `wic_choice` sans échantillons livrés (§3).
- Licences : aucune bibliothèque ajoutée (Restart Manager, `emptyvc.h` : SDK Windows).
