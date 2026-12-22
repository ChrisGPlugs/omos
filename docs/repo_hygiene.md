<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Repository hygiene

The repository holds OMOS's source, tests and documents only. These never enter it, in any branch or tag:
ROM, BIOS and MCPX dumps, flash dumps, Xenium recovery images, EEPROM backups, memory-unit and hard disk images,
private archives (Config Magic, XeniumOS material, research bundles), the recovery work's analysis outputs, and
run evidence (`out/`, `logs/`: EEPROM images, flash images, logs with serial numbers).

- **`.gitignore`** ignores those patterns, the local research folders (`docs/research/`, `xenium research/`,
  `xenium_*/`) and run output. Public in `docs/research/`: three files, `PROVENANCE.md`,
  `XENIUM_OPENXENIUM_PROVENANCE.md` and `EEPROM_HDD_LIBRARIES_PROVENANCE.md`, and the published specifications in
  `docs/research/specs/` (CC BY 4.0, decision 60; the hook accepts only Markdown files and `LICENSE` there).
- **`tools/hooks/pre-commit`** refuses a commit that stages a file matching the same patterns (even one forced with
  `git add -f`), a file over 1 MiB, or a file whose SHA-256 is on the private deny-list. It names the file and the
  reason, never the contents. It also warns, without refusing, when a file the commit adds is source or a document
  with no `SPDX-License-Identifier` line (OMOS's own files: `GPL-2.0-or-later`). Install it once per clone:

  ```sh
  git config core.hooksPath tools/hooks
  ```
- **`tools/hooks/allowlist`** lists the paths (shell globs) that may pass the pattern and size checks anyway: only
  OMOS's own flash images, under `releases/`. Adding to it is the maintainer's call.
- **The private deny-list** is a text file kept outside the repository, one SHA-256 per line (`#` starts a comment),
  for the known private files (dumps, recovery images, archives). Point `OMOS_HYGIENE_DENYLIST` at it; the hook works
  without it.

Before a branch or tag is pushed somewhere public, its whole history (`git rev-list --all`) is scanned for the same
things, and findings are reported by path, commit, size and SHA-256 only. History is rewritten only with the
maintainer's yes ([`docs/decisions.md`](decisions.md) 52).
