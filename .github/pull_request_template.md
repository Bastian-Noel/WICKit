## What and why

<!-- What does this change, and why? Link the issue (Fixes #123). -->

## Type

- [ ] Bug fix
- [ ] New format or module
- [ ] Improvement / refactor
- [ ] App (WinUI) or CLI
- [ ] Documentation, build, CI

## Checklist

- [ ] `tools\build.ps1 -Preset dev -Tests quick` passes (`-Tests full` for decoder changes)
- [ ] Tests added or updated (unit / e2e; fuzz target and regression file for parser changes)
- [ ] Untrusted input: bounds-checked reads, no trusted header sizes, 100 Mpx limit, no exception through COM
- [ ] `docs/PROGRESS.md` / `docs/DECISIONS.md` / `CHANGELOG.md` updated when relevant
- [ ] New dependency or ported code: licence checked (GPL-compatible), `THIRD_PARTY_NOTICES.md` and `docs/LICENSING.md` updated
- [ ] Not tested on a real Explorer (say so) or tested in Windows Sandbox / VM (say how)

## Notes for reviewers

<!-- Risky parts, things you were unsure about, sample files (only if you may share them). -->
