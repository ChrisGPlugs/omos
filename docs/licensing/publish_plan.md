<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Publishing OMOS: the plan

OMOS goes public as a **new repository with one commit** holding the relicensed tree (decision 56). The full history
stays in the private repository, renamed `omos-archive`. Every step below is the owner's to run; nothing here has
been run. Check [`public_release_checklist.md`](public_release_checklist.md) first: every item must be ticked or
accepted as open.

Paths assume the workspace `~/dev/xodk` and the current repository at `~/dev/xodk/omos`.

The first public version is **0.1.0** (decision 57): the source goes public first, and the binaries are released only after the
owner has flash-tested the 0.1.0 image on a Xenium and on the Aladdin (section 6).

## 0. Build 0.1.0 on omos/licensing

The tree must be committed, OXOS must be at `b27a198` on `omos/xenium-2bl-priming`, and the memory-units XODK must be built from
`845f1ab` (`sdk/xodk_memory_units/xodk`, the README's build section).

```sh
cd ~/dev/xodk/omos
git switch omos/licensing && git status --short      # must be empty
git -C ../OXOS rev-parse --short HEAD                 # b27a198
python3 -I tools/omos_handoff.py --set 0.1.0          # VERSION 0.0.14 -> 0.1.0, images in out/flash, a row in docs/flash_builds.md
git add VERSION docs/flash_builds.md
git commit -m "OMOS 0.1.0: the first beta's images (VERSION and the build row)."
```

The row names the private commit the build ran on. The public commit's tree is that commit's tree plus this row, with `VERSION`
already 0.1.0 during the build, so the images are built from the published source. The release notes say so (section 6). Flash-test
these images (Xenium and Aladdin) before section 6. The source can go public before that test.

## 1. Merge in the private repository

`main` is an ancestor of `dev`, and `dev` of `omos/licensing`, so both merges are fast-forwards.

```sh
cd ~/dev/xodk/omos
git status --short                      # must be empty
git fetch origin                        # never --prune-tags: it deletes local-only tags
git switch dev   && git merge --ff-only omos/licensing
git switch main  && git merge --ff-only dev
git push origin dev main                # the private repo, before it is renamed
git rev-parse main^{tree} dev^{tree} omos/licensing^{tree}   # all three the same tree
```

## 2. Make the single commit in a separate fresh clone

```sh
cd ~/dev/xodk
git clone --no-local --branch main ~/dev/xodk/omos omos-public      # a plain copy; nothing of the old repo's config
cd omos-public
git checkout --orphan first main        # the same tree, no parent
git commit -m "OMOS 0.1.0: first public release, GPL-2.0-or-later"
git branch -D main                      # drop the branch with the old history
git branch -m first main
git branch dev main                     # dev and main on the one commit
git tag -l | xargs -r git tag -d        # no tags go public
git remote remove origin                # it pointed at the private clone
git for-each-ref --format='%(refname)'  # expect exactly refs/heads/dev and refs/heads/main
git rev-list --count main               # expect 1
git rev-parse main^{tree}               # the same tree as step 1's
git config core.hooksPath tools/hooks   # the hygiene hook (decision 52)
```

Write the new commit's id down: the release tag (section 6) goes on it.

## 3. Rename the private repository and create the public one

```sh
gh repo rename omos-archive --repo ChrisGPlugs/omos --yes          # stays private
gh repo view ChrisGPlugs/omos-archive --json visibility -q .visibility   # PRIVATE
gh repo create ChrisGPlugs/omos --public \
    --description "OMOS (Open Modchip OS): a modchip OS for the original Xbox, powered by OXOS. GPL-2.0-or-later."
```

Create it empty: no README, licence or .gitignore from GitHub, and no `--source`/`--push`.

## 4. Push only main and dev

```sh
cd ~/dev/xodk/omos-public
git remote add origin https://github.com/ChrisGPlugs/omos.git
git push origin main dev                # these two branches only
gh repo edit ChrisGPlugs/omos --default-branch main
git ls-remote origin                    # exactly refs/heads/main and refs/heads/dev, one commit
```

Never `git push --mirror`, `--all` or `--tags` from any clone: they would publish the archive's branches and tags.
The release tag `v0.1.0` is made and pushed on its own, in section 6 (`git push origin v0.1.0`).

## 5. Point the old repository at the archive

GitHub redirects a renamed repository's old URL, but not once a new repository takes the name, so the old clone must
be repointed or it would push into the public repository:

```sh
cd ~/dev/xodk/omos
git remote set-url origin https://github.com/ChrisGPlugs/omos-archive.git
git remote -v
```

## 6. Release 0.1.0 (after the hardware test)

Only after the 0.1.0 images have been flash-tested on a Xenium and on the Aladdin:

```sh
cd ~/dev/xodk/omos-public                # or the new omos clone
git tag -a v0.1.0 -m "OMOS 0.1.0" main  # the single public commit
git push origin v0.1.0                  # this tag only
gh release create v0.1.0 --repo ChrisGPlugs/omos --prerelease --title "OMOS 0.1.0 (beta)" --notes-file RELEASE_NOTES.md \
    ../omos/out/flash/omos_xenium_2mb_v0.1.0.bin* ../omos/out/flash/omos_aladdin_1mb_v0.1.0.bin* \
    ../omos/out/flash/omos_xenium_2mb_v0.1.0.manifest.json ../omos/out/flash/omos_aladdin_1mb_v0.1.0.manifest.json \
    ../omos/out/flash/omos_flash_v0.1.0.xbe*
```

The release notes must:
- name the kernel's corresponding source: **OXOS at commit `b27a198`** on the public fork ChrisGPlugs/oxos (branch
  `omos/xenium-2bl-priming`; kooscode/oxos v0.6.10 `aac0ba8` + 10 commits). The images' boot bank is built from it (GPL-2.0);
- name the OMOS source: the release's own commit (the tag `v0.1.0`), whose tree the images were built from (section 0);
- name the XODK the manager and the flash tool are built with: ChrisGPlugs/xodk `845f1ab` (branch `feature/memory-units-0.1.14`);
- give the SHA-256 of each file (the `.sha256` files and the `docs/flash_builds.md` row);
- say the board models tested on hardware, and that it is a beta: back up the flash first;
- list the limitations, at least: "BIOS images must be 256 KiB; 512 KiB and 1 MiB banks are not yet available (planned for a future
  milestone)", and that the manager reports the hard disk's security but does not lock or unlock drives (L1).

No other release assets: no earlier images (0.0.x), and no start images for the test suites.

## How work continues

- **New work happens in a fresh clone of the public repository.** The tools find `OXOS/`, `xemu-xenium/` and `sdk/`
  as siblings, so the clone must sit in the workspace. Suggested: rename the old folder, then clone into its place:
  ```sh
  cd ~/dev/xodk
  mv omos omos-archive
  mv omos-public omos                   # or: git clone https://github.com/ChrisGPlugs/omos.git omos
  cd omos && git config core.hooksPath tools/hooks
  ```
- **What stays only in the archive folder:** ignored local material is not in any clone: `out/` (run evidence and the
  flash images, including the 0.0.7 start images the flash suites need until the test audit: [`docs/testing.md`](../testing.md)), `xenium research/`,
  `xenium_tests/`, `docs/research/`'s specifications and the other ignored folders. Copy what the new clone needs (for
  example `out/flash/`) by hand; keep research material in the archive folder.
- **The old local repository is the archive.** Its remote points at `omos-archive`; it is for reading history, not for
  new commits. New branches start from the public `dev`.
- The forks OMOS builds with (`ChrisGPlugs/oxos`, `ChrisGPlugs/xodk`, `ChrisGPlugs/xemu`) are not affected.
