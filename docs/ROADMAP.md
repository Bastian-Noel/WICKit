# Feuille de route et formats cibles

> Extrait de `CLAUDE.md` le 2026-12-10, sans modification. Les numéros de section (§) sont ceux de `CLAUDE.md`, cités tels quels dans le code et les notes.

## 15. Feuille de route

| Jalon | Contenu | Résultat attendu |
|---|---|---|
| **0** | Dépôt, CMake/vcpkg, presets, `core` minimal, `omniprobe`, `check_formats.py`, CI | Build vert, sonde fonctionnelle |
| **1** | `img_legacy`, `img_web` ; enregistrement ; CLI install/uninstall/doctor | Chaîne complète validée, miniatures WebP/JXL |
| **2** | `img_heif` (HEVC via FFmpeg d'abord), `img_raw`, `img_pro` | Couverture des besoins courants |
| **3** | `video` ; application WinUI 3 portable (§10 : installation, état, aperçu), runtime dans Program Files + entrée Applications, `clear-cache`, pack d'icônes (§6.4) ; bundles de dépendances | Première version publiable |
| **4** | Plugin HEVC Media Foundation, `img_layers`, `img_vector` + worker, `video_pro` ; récupération guidée des SDK propriétaires (`omnicodec fetch`) | Couverture complète |
| **5** | Encodeurs WIC, HDR complet, animations, ARM64, fuzzing longue durée | Version aboutie |

---

## 18. Support des formats (cible)

✅ complet · ⚠️ partiel · ❌ non

### Photo

| Format | Module | Lecture | Écriture | Notes |
|---|---|---|---|---|
| HEIC / HEIF | heif | ✅ 8–12 bits, tuiles, séquences | ✅ (`ENCODERS` + `HEVC_SOFTWARE`) | Cartes de profondeur ignorées |
| AVIF | heif | ✅ 8–12 bits, alpha, séquences | ✅ (`ENCODERS`) | — |
| JPEG XL | web | ✅ jusqu'au flottant, animation | ✅ | Recompression JPEG sans perte |
| WebP | web | ✅ alpha, animation | ✅ | — |
| RAW | raw | ✅ aperçu + développement | ❌ | DNG 1.7 JXL : SDK DNG requis |
| BPG | heif | ✅ | ✅ | — |
| JPEG 2000 | pro | ✅ 1–16 bits, HTJ2K | ✅ | — |
| FLIF | web | ✅ | ✅ | — |
| SVG | vector | ✅ statique | ❌ | — |
| EPS | vector | ✅ | ❌ | Hors processus |
| AI | vector | ⚠️ si compatible PDF | ❌ | — |
| PSD / PSB | layers | ✅ composite, 8/16/32 bits | ❌ | — |
| XCF | layers | ⚠️ composition des modes courants | ❌ | — |
| KRA / ORA | layers | ✅ | ❌ | — |
| AFPHOTO | — | ❌ | ❌ | Format fermé |
| OpenEXR | pro | ✅ demi/flottant | ✅ | Tone mapping |
| DPX | pro | ✅ | ✅ | Log → linéaire |
| HDR | pro | ✅ | ✅ | Tone mapping |
| TGA, PCX, XPM, PBM/PGM/PPM | legacy | ✅ | ✅ | — |

### Vidéo (miniatures + propriétés)

| Format | Module | Support | Notes |
|---|---|---|---|
| HEVC, AV1, VP8/VP9, WebM, Ogg, MPEG-1/2, Theora | video | ✅ | Ne pas écraser Windows par défaut |
| MPEG audio, AC-3 | video | ⚠️ propriétés + pochette si présente | — |
| FLV, 3GP, DivX/Xvid | video | ✅ | — |
| RM / RMVB | video | ✅ RealVideo 1–4 et 6 | — |
| SWF | video | ⚠️ flux intégrés | Ruffle hors processus en option |
| VOB / IFO | video | ✅ VOB, ⚠️ IFO | libdvdnav |
| H.266 / VVC | video | ✅ | vvdec en option |
| ProRes, ProRes RAW, DNxHD/HR, CineForm | video | ✅ | FFmpeg ≥ 8.0 pour ProRes RAW |
| BRAW, R3D | video_pro | ✅ | SDK propriétaires |
