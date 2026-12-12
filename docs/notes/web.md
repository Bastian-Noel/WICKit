# Notes du module `img_web` (WebP, JPEG XL, FLIF)

Langue : français ; code et identifiants en anglais. Les décisions datées sont dans `docs/DECISIONS.md`, l'état par
format dans `docs/PROGRESS.md`. Ce fichier ne garde que ce qui n'est pas ailleurs : les défauts de bibliothèque
corrigés par nos ports et le corpus de régression.

## FLIF (libflif 0.4, port overlay `ports/libflif`)

- Format abandonné (dernière version 0.4, projet archivé) : **décoché par défaut** dans `formats.toml`
  (`default = false`), activable à la main (`omnicodec install --ext +.flif`, case de l'application). Ce n'est pas
  parce que Windows le décode (il ne le fait pas) mais parce que la bibliothèque est fragile et le format mort.
- Seule `flif_dec` (décodeur, Apache-2.0) est liée dans la DLL. L'encodeur (`flif`, LGPL) ne sert qu'à
  `make_web_samples`.
- Le port applique deux correctifs, chacun commenté « OmniCodec » dans le code corrigé. Le projet amont est
  archivé : il n'y a aucun correctif à attendre, et aucun défaut amont n'a été retrouvé (le dépôt `FLIF-hub/FLIF`
  est en lecture seule). Le lien vers le défaut est donc ce fichier, le message du commit et le fichier de
  régression correspondant.

| Correctif | Défaut | Fichier(s) de régression |
|---|---|---|
| `0001-check-plane-types.patch` | `flif_decode_FLIF2_inner_horizontal/vertical` convertit le plan 0 (Y) et le plan alpha en `const alpha_t&` par `static_cast`, où `alpha_t` est choisi d'après la profondeur annoncée (`Plane<uint8_t>` ou `Plane<uint16_t>`), sans vérifier le type réel du plan. Un fichier dont le plan est d'un autre type (plan constant, plan 8 bits dans une image 16 bits…) fait lire `Plane<uint16_t>::get_fast` dans la mémoire d'un autre objet : lecture hors bornes à une adresse arbitraire (plantage ASan `access-violation`). Corrigé par `dynamic_cast` et refus du fichier (« Corrupt file: unexpected plane type »). | `tests/regression/flif/crash-plane-type-1.flif` (plantage intermittent du fuzz `web.flif.fuzz`, d'où l'intermittence : seul un fichier de forme précise le déclenche) |
| `0002-bound-metadata-chunk.patch` | `read_chunk` fait `contents.resize(longueur)` avec la longueur (varint de 64 bits) lue dans le fichier, avant de lire les octets : un fichier de 20 octets demande des téraoctets (`std::bad_alloc` ou « requested allocation size exceeds maximum » sous ASan, dépassement de mémoire du fuzz). Atteint dès `flif_read_info_from_memory`, donc dès `Initialize` de l'Explorateur. Corrigé en lisant octet par octet et en refusant le fichier à la fin des données. | `tests/regression/flif/crash-*`, `oom-*` (14 fichiers trouvés par le fuzz, < 100 octets) |

- Corpus de régression : `tests/regression/flif/` (versionné, 24 Ko). Il est passé en second dossier de corpus à
  `web.flif.fuzz` (exécuté d'abord) et seul, une fois chaque fichier, par `web.flif.regression.unit` (quelques
  millisecondes, niveau `quick`). Règle : tout nouveau plantage trouvé par un fuzz y est ajouté après correction
  (`tests/regression/README.md`).
- Le harnais de fuzz (`tests/fuzz/fuzz_backend.cpp`) borne maintenant *pixels × images* à 4 Mpx (avant : pixels
  seulement). Un fichier FLIF de 4×4 pixels annonçant des millions d'images prenait plus de 20 s sous ASan.
  En production la borne est celle du décodeur (100 Mpx au total, images comprises, `flif.cpp`).
- Nombreux plantages « mémoire » du fuzz avant correctif (≈ 15 en quelques secondes) : tous venaient du correctif
  0002 ; un seul du 0001.
