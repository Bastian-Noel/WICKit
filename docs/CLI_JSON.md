# Contrat JSON entre `wickit.exe` et l'application WinUI 3

L'application ne réimplémente jamais la logique d'enregistrement : elle lance seulement `wickit.exe` et lit
sa sortie (`CLAUDE.md` §10.1). Les deux côtés implémentent exactement ce contrat. Tout champ supplémentaire est
permis ; en retirer ou en renommer un ne l'est pas.

## Règles générales

- Toute la sortie est en UTF-8 ; **un seul document JSON sur stdout** ; les messages pour un humain vont sur stderr.
- Code de sortie : `0` = succès ; `1` = échec (le JSON est quand même écrit, avec `"ok": false` et `"error"`) ;
  `2` = arguments invalides (avec `--json`, un document `"ok": false` est aussi écrit, `"error"` vaut
  `"bad_arguments"`, `"unknown_extension"`, `"unknown_module"` ou `"unknown_sdk"`).
- Élévation : les commandes qui écrivent dans HKLM ou Program Files échouent avec le code 1 et
  `"error": "elevation_required"` quand le processus n'est pas élevé ; l'app relance alors `wickit.exe`
  élevé (`runas`) pour cette seule commande. La CLI n'affiche jamais elle-même d'invite UAC, sauf
  `uninstall --all --elevate`, la ligne de commande de l'entrée Paramètres › Applications (voir plus bas).
- Les messages (`"message"`) sont en français, destinés à être affichés tels quels.

## `wickit status --json` (lecture seule, sans élévation)

```json
{
  "schema": 1,
  "version": "0.x.y",
  "runtime": { "installed": true, "path": "C:\\Program Files\\WICKit", "version": "0.x.y", "mode": "installer" },
  "modules": [
    {
      "id": "web", "name": "WebP, JPEG XL, FLIF", "dll": "img_web.dll",
      "present": true,            // DLL available in the package / runtime
      "installed": true,          // registered (install.json)
      "formats": [
        {
          "id": "webp", "name": "WebP", "implemented": true, "available": true,   // available: plugins present (requires_any), sans les composants externes
          "extensions": [
            { "ext": ".webp", "default": false, "selected": true,
              "windows_decoder": "WebP Decoder",   // other working decoder already on this machine, or null
              "wic_choice": "WICKit WebP Decoder" // decoder WIC really picks now (wickitprobe system mode), or null
            }
          ]
        }
      ]
    }
  ],
  "icons": { "enabled": false, "extensions": [], "dir": null }
}
```

Champs ajoutés le 2026-12-12 (composants externes) :

- format : `requires_external` (composants à installer à part, `formats.toml` `requires_external` : `["ghostscript"]`
  pour EPS) et `external_missing` (ceux qui manquent ou sont trop anciens sur cette machine, `[]` si le module est
  absent). `available` ne tient **pas** compte des composants externes : l'app laisse cocher le format et affiche
  « ⚠ Nécessite Ghostscript » ; `install --ext +.eps` reste refusé tant que le composant manque.
- extension : `catalog_default` = `default` de `formats.toml`, indépendant de la machine. `default` (propre à la machine)
  exclut ce que Windows décode déjà et ce qui manque d'un composant ; l'interrupteur d'une carte de l'app coche
  `catalog_default` sauf les extensions avec `windows_decoder`. Cocher à la main une extension déjà décodée par
  Windows envoie `+.ext` : la CLI l'accepte et remplace le décodeur de Windows par le nôtre.

Précisions sur l'implémentation :

- Runtime non installé : `"runtime": { "installed": false, "path": null, "version": null, "mode": null,
  "update_available": false, "running_from_runtime": false }`. `runtime.mode` : `"portable"` ou `"installer"`
  (`install.json` écrit avant le 2026-12-12 : `"portable"`).
- `runtime.update_available` : le runtime installé a une version plus ancienne que celle de cette CLI, et cette CLI
  n'est pas la copie du runtime (elle vient d'un paquet plus récent) : l'app propose « Mettre à jour »
  (`runtime install --from <paquet>`). `runtime.running_from_runtime` : cette CLI est celle du runtime.
- `other_installs` : décodeurs WICKit enregistrés **hors de l'installation actuelle**, groupés par dossier
  d'installation (dossier de la DLL, ou son parent si elle est dans `modules\`) :
  `[ { "kind": "previous|orphan", "install_dir", "install_json", "runtime_version", "modules": ["heif"],
  "extensions": [".heic"], "dlls": [...], "dlls_present" } ]`. `previous` : le dossier a un `install.json`
  (ancienne installation : l'app propose de la retirer avec `uninstall --all --install-dir <dossier>` puis de
  réinstaller ici). `orphan` : aucun `install.json` ne décrit ces enregistrements (y compris des modules
  enregistrés depuis le dossier actuel sans figurer dans son `install.json`) : `uninstall --orphans` les retire.
- `modules` : tous les modules de `formats.toml`, y compris ceux dont la DLL est absente (`"present": false`).
  `name` est la liste des noms de formats du module.
- `default` : sélection par défaut **sur cette machine** (valeurs par défaut de `formats.toml`, moins les
  extensions qu'un autre décodeur WIC qui fonctionne gère déjà, sauf formats `replace_windows`) ; si la DLL est
  absente, la valeur de `formats.toml`.
- `windows_decoder` : nom du premier décodeur WIC qui n'est pas à nous, déclare l'extension **et** démarre
  (`core/wic_inventory`), sinon `null`.
- `wic_choice` : décodeur que WIC choisit réellement, par le même mécanisme que le mode système d'`wickitprobe`
  (`CreateDecoderFromStream` puis `GetDecoderInfo`). Il faut un **fichier échantillon** de l'extension : pris
  dans `--samples DIR`, sinon dans `<dossier d'installation>\samples`. Sans échantillon (ou si aucun décodeur
  ne l'accepte), `null`. Le paquet ne contient pas encore d'échantillons : `wic_choice` est donc `null` tant
  que l'app ne fournit pas `--samples`.
- Champs supplémentaires : `install_dir`, `root`, `wic_inventory` (énumération WIC réussie), par module `wic`,
  par extension `wic_choice_sample` (fichier utilisé, ou `null`).
- `icons` (2026-12-12) : `enabled` vrai quand le pack d'icônes (WINDOWS_INTEGRATION §6.4) est enregistré ;
  `extensions` : extensions qui ont une icône WICKit ; `dir` : dossier des `.ico` (`null` si non enregistré) ;
  `excluded` : extensions que l'utilisateur écarte du pack (`--icons-exclude`) ; `replaced` : extensions dont l'icône d'un programme a été remplacée par la nôtre, sur demande
  (`--replace-icons`) ; `replace` : `{ "all": bool, "extensions": [...] }`, la demande enregistrée.
- `context_menu` (2026-12-12) : `{ "enabled", "extensions": [...], "exe" }`, menu « Convertir en PNG / JPEG » (§6.5).
- `open_with` (2026-12-12) : `{ "enabled", "available", "turned_off", "extensions": [...], "exe" }`, entrée « Ouvrir avec » (§6.7) ;
  `available` : mode Installer (l'app est copiée), `turned_off` : retirée par l'utilisateur (pas réactivée par `install`).

## `wickit doctor --json`

```json
{ "schema": 1, "ok": true, "issues": [ { "severity": "error|warning|info", "code": "string", "message": "French text", "ext": ".heic or null" } ] }
```

- `ok` vaut `false` (et le code de sortie 1) dès qu'un problème `error` ou `warning` existe ; les `info` n'y
  comptent pas.
- Codes actuels : `dll_missing`, `key_missing`, `inproc_server_mismatch`, `runtime_file_missing`,
  `apps_entry_missing`, `wic_not_listed`, `wic_enum_failed`, `check_failed` (erreurs) ; `value_changed`
  (avertissement : une valeur partagée a été reprise par un autre programme), `other_install`,
  `orphan_registration` (avertissements : voir `other_installs` de `status`) ; `other_decoder`,
  `other_decoder_broken`, `nothing_installed` (informations). Si `install.json` est illisible ou écrit pour une
  autre racine : `"ok": false`, champ `error` en plus, et un seul problème de même code.

## Commandes d'écriture (élévation requise)

Chacune écrit :

```json
{ "schema": 1, "ok": true, "error": null, "message": "...", "changed": [ ".webp" ] }
```

- `wickit install --modules web,heif --ext +.jxl,-.flif --json` (sélection ; sans `--ext` = sélection par
  défaut). `changed` : extensions ajoutées ou retirées. Champs en plus : `not_selected` (extensions laissées à un
  décodeur déjà présent), `warnings`, `dry_run` (avec `--dry-run`, qui n'exige pas l'élévation).
- `wickit install --icons --json` : enregistre le pack d'icônes pour les extensions installées qui n'en ont
  aucune (jamais de remplacement d'une icône existante), puis `SHChangeNotify`. Champ en plus : `icons` =
  `{ "registered": [".psd", …], "skipped": [ { "ext": ".svg", "reason": "has_icon|associated|no_logo|missing_file",
  "message": "texte français" } ], "replaced": [ { "ext", "progId", "previous" } ], "notInstalled": [...] }`
  (raisons en plus avec `--replace-icons` : `per_user`, `no_icon_key`). `--replace-icons[=all|none|.psd,.ai]` (avec
  `--icons`, ou pack déjà enregistré ; extension inconnue : exit 2) remplace aussi l'icône qu'un programme fournit
  déjà, en ne réécrivant que sa valeur `DefaultIcon` (jamais l'association ni `UserChoice`) ; défaut : rien ; sans
  l'option le choix précédent est gardé ; `none` rend les icônes d'origine. Sans `--icons`, un pack déjà enregistré est seulement remis à jour
  (modules ajoutés ou retirés). Erreur `icons_not_found` : pas de dossier `icons\` à côté de `modules\`.
- `--icons-exclude[=none|.pcx,.tga]` (avec `--icons`, ou pack déjà enregistré ; extension inconnue : exit 2) : extensions
  écartées du pack, sans icône WICKit (celles qui en avaient une la perdent, valeurs d'origine rétablies). Mémorisé dans
  `install.json` (`icons.excluded`) et appliqué à chaque mise à jour du pack (`install`, `uninstall --modules`,
  `runtime install`) ; sans l'option le choix précédent reste ; `none` (ou sans valeur) vide la liste.
- `status` : chaque extension porte `has_icon` (le pack a un logo pour elle) ; `requires_external` / `external_missing`
  du format donnent les composants nécessaires et ceux qui manquent (pièce de puzzle de la page Formats).
- `wickit install --context-menu --json` : enregistre les verbes « Convertir en PNG / JPEG » pour les extensions
  installées (champ `context_menu` : `extensions`, `exe`). Erreur `converter_not_found` : pas de `tools\wickitconvert.exe`.
  `wickit uninstall --context-menu --json` : les retire seulement.
- `wickit install --open-with --json` : ajoute WICKit à « Ouvrir avec » pour les extensions d'image installées (champ `open_with` :
  `extensions`, `exe`). Mode Installer seulement, et activé par défaut par tout `install` dans ce mode tant qu'il n'a pas été
  retiré. Erreurs : `open_with_portable` (mode Portable), `app_not_found` (pas de `WICKit.exe` dans le runtime).
  `wickit uninstall --open-with --json` : le retire seulement et le mémorise (`turned_off`).
- `wickit uninstall --icons --json` : retire seulement le pack d'icônes (modules et runtime restent) et rétablit
  les valeurs d'origine, icônes remplacées comprises ; sans effet (`ok`) s'il n'est pas enregistré.
- `wickit uninstall --modules web --json` / `wickit uninstall --all --json`. Sans `--modules` ni `--all` :
  tous les modules, le runtime reste. `--all` retire aussi l'entrée Applications et les fichiers du runtime.
  Champs en plus avec `--all` : `runtime_removed`, `files` (voir ci-dessous), `deleted_after_exit` (fichiers en
  cours d'utilisation par la CLI elle-même, supprimés par une copie temporaire dès qu'elle s'est terminée),
  `reboot_required`. Option `--restart-explorer` : redémarre l'Explorateur (Restart Manager) s'il garde des DLL
  ouvertes.
- `wickit runtime install --from <dossier du paquet> --json` (copie du runtime dans Program Files + entrée
  Applications). Option `--runtime-dir DIR` (tests ; défaut `C:\Program Files\WICKit`). Option `--app EXE` :
  mode Installer (l'app copiée en `<runtime>\WICKit.exe` + raccourci `WICKit.lnk`, `--shortcut-dir DIR`
  pour les tests) ; sans `--app`, une installation déjà en mode Installer le reste. Champs en plus :
  `runtime` (`installed`, `path`, `version`, `mode`, `shortcut` ou `null`), `files` = `{ "copied": [...], "unchanged": n, "removed": [...],
  "replaced_in_use": [...], "pending_reboot": [...], "left": [...] }`, `reboot_required`. Les modules déjà
  enregistrés sont réenregistrés depuis les nouveaux fichiers ; ceux enregistrés depuis le dossier du paquet
  sont déplacés vers le runtime (leurs extensions apparaissent alors dans `changed`). Si une copie échoue :
  `"ok": false`, `"rolled_back": true` ; les fichiers ajoutés par cette exécution sont retirés, et une première
  installation ne laisse ni dossier ni entrée Applications.
- `wickit clear-cache --json` (cache des miniatures ; peut signaler qu'un redémarrage de l'Explorateur est
  nécessaire). **N'exige pas l'élévation** : le cache appartient à l'utilisateur (une élévation avec un autre
  compte viderait le cache de ce compte). Champs en plus : `cache_dir`, `handler` (`run`, `clsid`, `result`,
  `space_bytes`), `deleted`, `locked`, `restart_explorer_needed`, `explorer_restarted`. Option
  `--restart-explorer`.

Autres codes d'erreur possibles : `access_denied`, `install_json_invalid`, `install_json_other_root`,
`plugin_missing`, `module_not_found`, `nothing_to_install`, `package_invalid`, `failed`.

## Progression des commandes longues

Avec `--json --progress`, la CLI peut écrire sur stderr des lignes `{"progress": 0.42, "step": "texte en
français"}` (actuellement : `runtime install`, `uninstall` et `fetch`). Les autres lignes de stderr sont du texte libre.

## `wickit convert` (2026-12-12, sans élévation)

`wickit convert <fichier...> --to png|jpeg [--out dossier] [--quality 1-100] [--json]` (qualité JPEG, 90 par défaut ;
dossier de sortie : celui du fichier). Réponse : `{ "schema": 1, "ok", "error", "message", "changed": [],
"converted": [ { "input", "ok", "output", "width", "height", "icc": bool, "metadata": "kept|partial|none",
"notes": [...] } ] }`. Notes : `16bit_to_8bit`, `hdr_clipped`, `alpha_flattened`, `orientation_applied`,
`first_frame_only`, `icc_not_kept_hdr`, `metadata_not_supported_by_png`. Un fichier en échec : `ok: false`, `stage`
(`decode`, `convert`, `encode`, `output`), `error` (HRESULT), `message` ; aucun fichier de sortie n'est laissé. Exit 0 si
tout est converti ; 1 sinon (`error: "convert_failed"`, les autres fichiers sont quand même convertis) ; 2 arguments.
Options d'essai : `--decoder-dll` + `--decoder-clsid` (décodeur d'un module non enregistré).

## `wickit rotate` et `wickit props` (2026-12-12, sans élévation)

`wickit rotate <fichier...> --left|--right|--180|--flip-h|--flip-v [--dry-run] [--json]` : rotation **sans perte**,
seule la valeur d'orientation (étiquette TIFF/Exif 274 de l'IFD0, 2 octets, plus le chiffre de `tiff:Orientation` d'un paquet
XMP quand il y en a un) change ; les pixels ne sont jamais touchés. Le fichier est copié à côté, modifié, relu et vérifié,
puis substitué par `ReplaceFileW` (jamais d'écriture en place). L'opération s'applique à l'image telle qu'elle est affichée
(après l'orientation actuelle). Réponse : `{ "schema": 1, "ok", "error", "message", "changed": [], "rotated": [ { "input",
"ok", "orientation_before", "orientation_after", "xmp_updated", "dry_run" } ] }` ; un fichier refusé : `ok: false`,
`error` parmi `unsupported_format` (pas une structure TIFF classique : JPEG XL, HEIF, CR3, RAF, CRW, ORF, RW2, BigTIFF…),
`no_orientation_tag` (pas d'entrée d'orientation dans l'IFD0 : en ajouter une déplacerait des données),
`invalid_file` (structure hors limites, valeur hors 1..8), `file_not_found`, `access_denied` (dont fichier en lecture
seule), `failed` ; `detail` = HRESULT. Un fichier refusé n'est jamais modifié et ne laisse aucun fichier temporaire.
Exit 0 si tout est pivoté ; 1 sinon (`error: "rotate_failed"`, les autres fichiers sont quand même pivotés) ; 2 arguments
(une seule opération par appel).

`wickit props <fichier...> [--json]` : propriétés telles que le système de propriétés du Shell les voit (celles que
l'Explorateur affiche : colonnes, volet Détails, info-bulle), lues par `SHGetPropertyStoreFromParsingName`. Réponse :
`"files": [ { "input", "ok", "properties": { "System.Image.Dimensions": { "present", "value", "display" }, … } } ]` pour
`System.Image.Dimensions`, `HorizontalSize`, `VerticalSize`, `BitDepth`, `HorizontalResolution`, `VerticalResolution`,
`System.Photo.CameraManufacturer`, `CameraModel`, `LensModel`, `DateTaken`, `ExposureTime`, `FNumber`, `ISOSpeed`,
`FocalLength`, `Orientation`, `System.ItemType`, `PerceivedType`, `Kind` (`value` = texte invariant, `display` = texte
localisé tel que l'Explorateur l'affiche, `null` si la propriété est absente). Lecture seule, rien n'est écrit.
Fichier illisible : `ok: false`, `error` (HRESULT) ; exit 1 (`props_failed`).

## Autres commandes

- `wickit list --json` : `{ "schema": 1, "version", "modules": [ { "id", "dll", "wic", "formats": [ { "id",
  "name", "implemented", "default", "extensions": [".tga", …] } ] } ] }` (contenu de `formats.toml`, sans rien lire
  sur la machine).
- `wickit uninstall --orphans --json` : retire les enregistrements `orphan` de `other_installs` (clé
  `CLSID\{clsid}` et instance de la catégorie des décodeurs WIC). Les clés d'extension qu'ils avaient écrites
  n'ont pas de sauvegarde : elles restent. Champ en plus : `removed` (CLSID retirés). Élévation requise.

## `wickit fetch` (composants externes, jalon 4)

La CLI **n'exécute jamais** le fichier téléchargé : elle le trouve, le vérifie et rend la main ; l'app demande
l'accord de l'utilisateur puis lance l'installateur. Pas d'élévation.

- `fetch --list --json` : `{ "schema": 1, "ok": true, "sdks": [ { "id": "ghostscript", "name", "page",
  "patterns": ["gs*w64.exe"], "publisher", "action": "run_installer", "modules": ["vector"], "installed",
  "too_old", "version", "minimum_version", "detail" } ] }`. Ghostscript : version minimale **10.03.1** (failles de
  contournement de `-dSAFER`, CVE-2023-36664 et CVE-2024-29510). Une copie plus ancienne n'est jamais utilisée :
  `installed: false`, `too_old: true`, `version` = la version trouvée, `detail` en français (« trop ancienne… »),
  `doctor` et le refus de `install --ext +.eps` le disent aussi. `fetch ghostscript` continue alors normalement
  (téléchargement de la version à jour). La version vient de la clé de registre `GPL Ghostscript\<version>` ou, hors
  registre (`WICKIT_GHOSTSCRIPT`, dossier du module), de la version du fichier ; illisible = acceptée.
- `fetch <sdk> [--downloads DIR] [--timeout S] [--no-open] --json [--progress]` : si le composant est déjà
  installé, `"ok": true, "already_installed": true, "next": null`. Sinon, un fichier complet qui correspond
  au motif et se trouve déjà dans Téléchargements (ou `DIR`) est pris tout de suite (`"found_existing": true`) ;
  sinon la CLI ouvre `page` dans le navigateur (sauf `--no-open`) et surveille le dossier chaque seconde
  pendant `S` secondes (1800 par défaut, 1 à 86400). Un fichier est complet quand son nom n'est pas temporaire
  (`.crdownload`, `.part`, `.partial`, `.download`, `.tmp`, `.opdownload`), que sa taille non nulle n'a pas
  changé sur deux relevés et qu'aucun programme ne l'a ouvert en écriture.
- `fetch <sdk> --file F --json` : vérifie `F` directement (bouton « Choisir le fichier… » de l'app).
- Résultat d'une vérification : `sdk`, `file`, `found_existing`, `size`, `sha256`, `signature` (`valid`,
  `status` HRESULT de `WinVerifyTrust`, `signer`, `expected_publisher`, `publisher_ok`), `next` (`{ "action":
  "run_installer", "path" }` si `ok`, sinon `null`).
- Erreurs : `unknown_sdk` (code 2), `file_not_found`, `downloads_not_found`, `timeout`, `signature_invalid`
  (pas de signature Authenticode valide), `publisher_mismatch` (signé par un autre éditeur que `publisher`)
  (code 1).

## Entrée Paramètres › Applications

`UninstallString` = `"C:\Program Files\WICKit\tools\wickit.exe" uninstall --all --elevate`. Paramètres
lance cette commande sans élévation ; `--elevate` (seulement avec `uninstall --all`) relance alors la CLI
élevée (`runas`, une invite UAC) et attend son code de sortie. L'app n'utilise jamais `--elevate`.
