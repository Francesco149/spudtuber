# spudtuber: operator guide

A minimal 3D VTuber app (Windows first). What it does: README.md. How it is built: docs/architecture.md.

- **Private data stays out of this repo**, always: avatars, Warudo scenes, recordings, decompiled or paid reference
  material, host names. They live in the sibling folder `../spudtuber-private` (see its README). `.gitignore` blocks the
  usual file types; check `git status` before committing anyway. This repo is meant to become public.
- MagicaCloth, Warudo and Unity may be studied for what a setting means; never copy their code, names of internals or
  comments.
- Style: plain C, small files, comments say why. Few dependencies: a new one needs a reason in THIRD_PARTY.md.
- Build and test headless: docs/architecture.md "Testing without a person". Look at pictures, not only at logs.
- Performance is a feature: run `--bench` before and after touching rig, cloth, render or tracking.
- Windows test PCs run the program in the logged-in session through a scheduled task; ssh has no desktop.
- Release: `tools/package.sh` makes `dist/spudtuber-VERSION-windows-x64.zip`.
- State, decisions and what is next: STATUS.md.
