# Regression corpus (fuzz findings)

Small inputs that once crashed (or exhausted memory in) a decoder. They are versioned on purpose: each one is
re-run on every `<module>.<format>.regression.unit` test and at the start of the matching fuzz test.
Add a file here when the fuzzer finds a defect, after fixing it; name it after the defect, not the date.

| Folder | Library defect fixed | Port patch |
|---|---|---|
| `flif/` `crash-plane-type-1.flif` | libflif decodes a plane as `Plane<alpha_t>` without checking its real type (wild read) | `ports/libflif/0001-check-plane-types.patch` |
| `flif/` `crash-*`, `oom-*` (libFuzzer hashes) | libflif sizes the metadata chunk buffer from the length in the file (allocation of terabytes) | `ports/libflif/0002-bound-metadata-chunk.patch` |
