# CLAUDE.md — Projet WICKit

> Version courte, chargée à chaque session. Le détail est dans `docs/`, à lire **seulement pour la tâche en cours**
> (index ci-dessous). Les numéros de section (§) restent ceux d'origine : une référence « CLAUDE.md §7.2 »
> dans le code se trouve dans le fichier indiqué par l'index. Toute déviation est notée dans `docs/DECISIONS.md`.

## Index des documents

| § | Sujet | Fichier |
|---|---|---|
| 1, 2, 9, 19 | Objectif, règles de travail, sécurité, modèles de suivi | ce fichier |
| 3, 4, 5, 12, 13 | Architecture, modules, choix techniques, bibliothèques, structure du dépôt, `core` | `docs/ARCHITECTURE.md` |
| 6, 7, 8, 17 | Interfaces WIC/Shell, enregistrement, icônes, performance et raccourcis, couleur/HDR/métadonnées, bonnes pratiques Microsoft | `docs/WINDOWS_INTEGRATION.md` |
| 10 | Application WinUI 3, runtime, désinstallation, CLI | `docs/INSTALLER.md` |
| 11 | Presets, accélération de la compilation, `build.ps1` | `docs/BUILD.md` |
| 14 | Tests, corpus, tests manuels, définition de « terminé » (§14.4) | `docs/TESTING.md` |
| 15, 18 | Feuille de route (jalons), formats cibles | `docs/ROADMAP.md` |
| 16 | Dépôts de référence | `docs/REFERENCES.md` |
| — | Licences, audit des dépendances, contenu des paquets | `docs/LICENSING.md` |
| — | Publier une version (CI, release, exemples) | `docs/RELEASING.md` |
| — | Index de la documentation | `docs/README.md` |
| — | Valeurs de registre vérifiées | `docs/WINDOWS_REFERENCE.md` |
| — | Notes par module | `docs/notes/<module>.md` |

## Règles qui s'appliquent à tout le code (résumé de §4, §17)

- C++20, WRL + **WIL**, CRT statique (`/MT`), `ThreadingModel=Both`, objets protégés par verrou interne.
- DLL externes en `/DELAYLOAD` + `LoadLibraryExW` avec **chemin complet**. Interdit : `SetDllDirectory`,
  `SetCurrentDirectory`, tout état global modifiable du processus hôte.
- Handlers en `IInitializeWithStream`, jamais d'UI ni de réseau, jamais d'exception à travers COM
  (`try/catch` à chaque point d'entrée), réponses rapides (l'Explorateur attend).
- `Initialize` ne lit que l'en-tête ; décodage au premier `CopyPixels` ; limite 100 Mpx (§7.1).

## Façon de travailler (économie de temps et de crédits)

- Pendant le développement : preset **`dev` seulement**, en ne compilant que les modules touchés
  (`-Modules`). Tests (`docs/TESTING.md` §14.5, en parallèle) : `-Tests quick` (défaut, sans fuzz) après chaque
  build, `-Tests full` (fuzz 20 s) avant une fusion dans `main`, `-Tests long` (fuzz 1 h), `release` et Bac à sable
  en fin de jalon.
- Journaux : jamais en entier ; `ctest --output-on-failure` et filtre `FAILED|tests passed|error C|error LNK`.
- Sous-agents : 2 au plus en parallèle, périmètre étroit ; modèle selon la tâche (conception et débogage
  difficile : le plus capable ; écrire selon une spec, tests, notes, rebase : intermédiaire ; lire des journaux,
  inventaires, recherche : le plus léger).
- Un chantier par session ; l'état vit dans `docs/PROGRESS.md`, pas dans l'historique de conversation.

---

## 1. Objectif

Fournir sous Windows 10/11 (x64, ARM64) le support natif des formats d'image et
de vidéo modernes, professionnels et anciens que Windows ne gère pas :

- **Photos** : ouverture dans toute appli basée sur WIC (Photos, Visionneuse de photos,
  Paint, Office…), miniatures et métadonnées dans l'Explorateur, écriture quand c'est possible.
- **Vidéos** : miniatures et propriétés (durée, résolution, codec, audio) dans l'Explorateur.
- **Une application portable** (WinUI 3, §10) où l'on coche/décoche les modules et les extensions,
  en mode « binaires précompilés » ou « compilation depuis les sources ».
- **Une compilation rapide** pour quiconque récupère le projet (dépendances précompilées
  et caches, voir §11).

### Non-objectifs

- Lecture vidéo (pas de source Media Foundation pour Films et TV) : seulement miniatures et propriétés.
- Édition de calques (PSD, XCF) : on lit l'image composite.
- Remplacer ce que Windows gère déjà bien (JPEG, PNG, MP4/H.264…) : jamais par défaut.

---

## 2. Règles de travail pour l'IA

1. **Lire ce fichier et `docs/PROGRESS.md`** au début de chaque session ; dans `docs/DECISIONS.md`,
   chercher les décisions du sujet traité (titres datés) plutôt que tout relire ; puis le document de l'index
   qui concerne la tâche.
2. **Avancer par petites étapes validées** : un module à la fois, un format à la fois.
   Une étape est terminée seulement quand ses tests passent (voir §14).
3. **S'appuyer sur les références** (§16, `docs/REFERENCES.md`) : avant d'implémenter une interface ou un format,
   lire le code correspondant dans `reference/` et s'en inspirer. Ne jamais compiler `reference/`.
4. **Pas de code factice** : pas de `TODO` silencieux, pas de fonction vide qui renvoie `S_OK`.
   Une fonction non implémentée renvoie `E_NOTIMPL` et est listée dans `PROGRESS.md`.
5. **Vérifier soi-même** avec l'outil de sonde (`wickitprobe`) avant de demander un test manuel.
6. **Ne jamais enregistrer une DLL sur la machine réelle** sans que la désinstallation
   fonctionne. Tests d'intégration dans le Bac à sable Windows (`tools/sandbox/wickit.wsb`) ou une VM.
7. **Demander à l'humain** uniquement ce qui exige d'observer Windows (rendu des miniatures,
   couleurs, comportement de l'Explorateur) ou des fichiers réels. Fournir alors une checklist précise.
8. **Tenir à jour** `PROGRESS.md` (fait / en cours / bloqué) et `DECISIONS.md` (choix et raisons).
9. **GUID et valeurs de registre** : toute valeur non définie dans ce document doit être
   vérifiée dans la documentation Microsoft (learn.microsoft.com) ou dans le SDK Windows,
   jamais inventée.
10. **Langue** : code, identifiants et commentaires en anglais ; documentation en français.

---

## 9. Sécurité

Nos DLL analysent automatiquement tout fichier affiché dans l'Explorateur.

- **Fuzzing libFuzzer** pour chaque backend (point d'entrée : octets → pixels), en CI.
- **AddressSanitizer** (`/fsanitize=address`) sur les builds de test.
- Lecteurs de buffer à bornes vérifiées (`std::span`) pour tout parsing maison.
- Aucune confiance dans les tailles annoncées par les en-têtes.
- Ghostscript **uniquement hors processus**, avec `-dSAFER`, délai maximum et arrêt forcé.
- Mise à jour régulière des bibliothèques (script de vérification des versions ; pas de Dependabot, choix de l'utilisateur).
- Les ressources externes des SVG (fichiers, URL) sont ignorées.

---

## 19. Modèles de fichiers de suivi

### `docs/DECISIONS.md`
```
## AAAA-MM-JJ — Titre de la décision
Contexte : …
Décision : …
Alternatives écartées : …
Conséquences : …
```

### `docs/PROGRESS.md`
```
| Module | Format | État | Tests | Remarques |
|---|---|---|---|---|
| legacy | TGA | ✅ terminé | corpus OK, fuzz 1h | — |
```
