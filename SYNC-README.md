# mochiberry — Windows ⇄ Android sync cheat sheet

Project on this PC: `E:\bcf\mochiberry` (Git Bash: `/e/bcf/mochiberry`)
Copy on the phone (Termux): `~/projects/mochiberry`
Transport: `rsync -az` over SSH, key `~/.ssh/termux_key`, port `8022`.

## The two commands

```bash
cd /e/bcf/mochiberry

bash sync-mochiberry.sh          # PUSH: Windows -> phone (mirrors, --delete ON)
bash sync-mochiberry.sh pull     # PULL: phone -> Windows (no delete; asks before overwriting)
```

- **push** (default) — Windows is the source of truth. Files deleted on Windows are also
  deleted on the phone, but only inside `~/projects/mochiberry`.
- **pull** — brings phone changes back to `E:\bcf\mochiberry`. `--delete` is **off**: nothing on
  Windows is removed. It shows a preview first and waits for `y` before overwriting anything.
  `bash sync-mochiberry.sh pull --delete` also deletes Windows files that are missing on the
  phone — only use that when you are sure the phone copy is complete.

## Handy extras

```bash
bash sync-mochiberry.sh status        # what a push would change, transfers nothing
bash sync-mochiberry.sh --dry-run     # same idea for push or pull
PHONE_HOST=192.168.1.50 bash sync-mochiberry.sh   # temporary IP override
WITH_TEST262=1 bash sync-mochiberry.sh            # also sync the test262 submodule (54k files)
```

## If the phone's IP changes

Edit **one line** in `sync-mochiberry.sh`:

```bash
PHONE_HOST="${PHONE_HOST:-192.168.100.12}"
```

or run it with `PHONE_HOST=<new-ip> bash sync-mochiberry.sh`. The phone must be on the same Wi-Fi
and Termux `sshd` must be running (`sshd` in Termux; check with `pgrep -l sshd`).

## What is NOT synced

`build/`, `build_*/`, `dist/`, `node_modules/`, `.tmp/`, `__pycache__/`, `*.pyc`, `.venv/`,
`venv/`, `.cache/`, `target/`, `.DS_Store`, `Thumbs.db`, `desktop.ini`, `*.swp`, `*.part`.
`test262/` is skipped too (a separate submodule, 54k files) — it has its own mode, see
[test262: its own path](#test262-its-own-path) below.

`.git/` **is** synced (only ~7 MB), so the phone copy has the full history.

## test262: its own path

`test262/` is 54k files, so it never travels with a normal push. It has a mode of its own with
different rules — git first, and nothing destructive:

```bash
bash sync-mochiberry.sh test262          # Windows -> phone, non-destructive
bash sync-mochiberry.sh test262 --dry-run  # show the plan, change nothing
WITH_TEST262=1 bash sync-mochiberry.sh   # same as `test262`
```

The rules on this path:

- **git first.** If `test262/` on the PC is a real checkout, the phone gets
  `git submodule update --init --depth 1 test262` and then that exact commit. No file copying.
- **rsync fallback** only when the PC copy is not a git checkout (ours ships as plain files with
the commit pinned in the parent repo): `rsync -a --update` — `--update` means an older local
file never overwrites a newer file on the phone.
- **never `--delete`.** The flag is refused outright on this path (`exit 2`); extra files on the
phone are left alone.
- **backup before touching anything.** `--backup --backup-dir=../.sync-bak/<date>` on the rsync
route; on the git route the previous phone commit is written to
`~/projects/mochiberry/.sync-bak/<date>/test262-previous-sha.txt`. Use `--no-backup` to skip.
- **diverged submodules are not merged.** If both sides sit on different commits, both ids and
timestamps are printed, the script says which side is newer, and it stops. Nothing changes
until you answer `y` (or pass `--yes`). `.sync-bak/` is excluded from every push.

## Requirements (already set up once)

- Windows: rsync at `~/.local/rsync-win/bin/rsync.exe` (the script adds it to PATH itself).
  Git Bash has no rsync by default, so this bundled copy is what makes it work.
- Phone: `pkg install rsync` (installed: 3.5.2). Destination folder is created on first push.

## mbjs CLI quirk: `-e` without `-C`

`-e` (eval) does not auto-detect module vs script. The `module` flag defaults to `-1`
(truthy) in `mbjs-cli.c`, so `mbjs -e 'print(typeof this);'` evaluates the expression in
module mode: top-level `this` is `undefined`. Pass `-C` (`--script`) to get classic-script
semantics: `mbjs -C -e 'print(typeof this);'` prints `object true` for sloppy code and
`undefined false` in strict mode.
