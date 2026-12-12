# Documentation technique d'OmniCodec

La documentation est en **français** ; le code, les identifiants et les commentaires sont en anglais. Les numéros de
section (§) viennent de `CLAUDE.md` d'origine et sont cités tels quels dans le code : une référence « §7.2 » se retrouve
grâce à l'index ci-dessous. Pour une présentation du projet : [README.md](../README.md) (anglais) ou
[README.fr.md](../README.fr.md).

## Pour commencer

| Document | Contenu |
|---|---|
| [`CLAUDE.md`](../CLAUDE.md) | Objectif (§1), règles de travail (§2), sécurité (§9), modèles de suivi (§19) ; index complet des documents |
| [`BUILD.md`](BUILD.md) | Presets, accélération de la compilation, `tools/build.ps1` (§11) |
| [`TESTING.md`](TESTING.md) | Niveaux de tests, corpus, définition de « terminé » (§14) |
| [`MANUAL_TESTS.md`](MANUAL_TESTS.md) | Ce que les tests automatiques ne voient pas (Explorateur, Bac à sable) |

## Conception

| Document | Contenu |
|---|---|
| [`ARCHITECTURE.md`](ARCHITECTURE.md) | Architecture, modules, choix techniques, bibliothèques, structure du dépôt, `core` (§3, 4, 5, 12, 13) |
| [`WINDOWS_INTEGRATION.md`](WINDOWS_INTEGRATION.md) | Interfaces WIC et Shell, enregistrement, icônes, performance, couleur/HDR/métadonnées (§6, 7, 8, 17) |
| [`WINDOWS_REFERENCE.md`](WINDOWS_REFERENCE.md) | Valeurs de registre et GUID vérifiés, avec leurs sources |
| [`INSTALLER.md`](INSTALLER.md) | Application WinUI 3, exe unique, modes Portable et Installer, runtime, désinstallation (§10) |
| [`CLI_JSON.md`](CLI_JSON.md) | Contrat JSON entre `omnicodec.exe` et l'application |
| [`ROADMAP.md`](ROADMAP.md) | Jalons et formats cibles (§15, 18) |

## Suivi et décisions

| Document | Contenu |
|---|---|
| [`PROGRESS.md`](PROGRESS.md) | Avancement par jalon, module et format, limites connues |
| [`DECISIONS.md`](DECISIONS.md) | Journal daté des décisions (contexte, décision, alternatives écartées, conséquences) |
| [`REFERENCES.md`](REFERENCES.md) | Dépôts de référence (§16) |
| [`notes/`](notes/) | Notes de travail par module (`web`, `heif`, `raw`, `pro`, `layers`, `xcf`, `vector`, `bpg`, `hdr`, `cli`, `ui`), écrites pendant le développement en parallèle des branches ; l'état de référence est dans `PROGRESS.md` |

## Licences et publication

| Document | Contenu |
|---|---|
| [`LICENSING.md`](LICENSING.md) | Licence du projet (GPL-3.0-or-later), audit des dépendances, contenu des paquets, brevets, points ouverts |
| [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) | Mentions des composants tiers |
| [`RELEASING.md`](RELEASING.md) | Faire une release, hébergement des exemples, vérifications au premier envoi |
| [`../CONTRIBUTING.md`](../CONTRIBUTING.md), [`../SECURITY.md`](../SECURITY.md), [`../CHANGELOG.md`](../CHANGELOG.md) | Contribuer, signaler une faille, historique des versions |

Les ports vcpkg overlay sont décrits dans [`../ports/README.md`](../ports/README.md) ; le corpus de test dans
[`../tests/corpus/README.md`](../tests/corpus/README.md).
