#!/usr/bin/env bash
# sync-mochiberry.sh - mirror this project folder to/from the Android phone (Termux over SSH)
#
#   bash sync-mochiberry.sh          # PUSH  (Windows -> phone), --delete ON
#   bash sync-mochiberry.sh pull     # PULL  (phone -> Windows), --delete OFF
#   bash sync-mochiberry.sh pull --delete     # PULL and also delete Windows files missing on phone (dangerous)
#   bash sync-mochiberry.sh status   # show what a push would change (no transfers)
#
#   bash sync-mochiberry.sh test262  # test262 submodule only (54k files): git first,
#                                    # never --delete, always --update, always a backup.
#                                    # WITH_TEST262=1 is an alias for this mode.
#
# Extra flags: --dry-run (show what would happen, change nothing)
#              --yes (answer yes to the divergent-submodule question)
#              --no-backup (test262 mode only: skip the backup step)

set -uo pipefail

# ---------------------------------------------------------------- settings ---
# Phone address. Change ONLY here, or override per run:  PHONE_HOST=192.168.1.50 bash sync-mochiberry.sh
PHONE_HOST="${PHONE_HOST:-192.168.100.12}"
PHONE_PORT="${PHONE_PORT:-8022}"
PHONE_USER="${PHONE_USER:-u0_a176}"
SSH_KEY="${SSH_KEY:-$HOME/.ssh/termux_key}"
REMOTE_DIR="${REMOTE_DIR:-projects/mochiberry}"   # relative to Termux home (~)

# Set WITH_TEST262=1 to also sync the test262 submodule (54k files, ~200 MB, much slower)
WITH_TEST262="${WITH_TEST262:-0}"
# -----------------------------------------------------------------------------

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="push"
DELETE_PULL=0
DRY=0

YES=0
DO_BACKUP=1
for arg in "$@"; do
  case "$arg" in
    push)          MODE="push" ;;
    pull)          MODE="pull" ;;
    status)        MODE="push"; DRY=1 ;;
    test262)       MODE="test262" ;;
    --delete)      DELETE_PULL=1 ;;
    --dry-run|-n)  DRY=1 ;;
    --yes|-y)      YES=1 ;;
    --no-backup)   DO_BACKUP=0 ;;
    -h|--help)
      sed -n '2,14p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0 ;;
    *) echo "Unknown argument: $arg  (use: push | pull | status | test262 | --delete | --dry-run | --yes)" >&2; exit 2 ;;
  esac
done
[ "${WITH_TEST262:-0}" = "1" ] && MODE="test262"
if [ "$MODE" = "test262" ] && [ "$DELETE_PULL" = "1" ]; then
  echo "REFUSED: --delete is never allowed on the test262 path (see SYNC-README.md)." >&2
  exit 2
fi

REMOTE="${PHONE_USER}@${PHONE_HOST}:${REMOTE_DIR}/"

# Windows needs the bundled rsync that we installed into ~/.local/rsync-win
if ! command -v rsync >/dev/null 2>&1; then
  if [ -x "$HOME/.local/rsync-win/bin/rsync.exe" ]; then
    PATH="$HOME/.local/rsync-win/bin:$PATH"
  else
    echo "ERROR: rsync not found on Windows." >&2
    echo "       Expected ~/.local/rsync-win/bin/rsync.exe" >&2
    exit 1
  fi
fi

# What never travels: build output, caches, editor/OS junk
EXCLUDES=(
  --exclude='build/'
  --exclude='build_*/'
  --exclude='dist/'
  --exclude='node_modules/'
  --exclude='.tmp/'
  --exclude='__pycache__/'
  --exclude='*.pyc'
  --exclude='.venv/'
  --exclude='venv/'
  --exclude='.cache/'
  --exclude='target/'
  --exclude='.DS_Store'
  --exclude='Thumbs.db'
  --exclude='desktop.ini'
  --exclude='*.swp'
  --exclude='*.part'
)
# test262 always has its own path (mode `test262`); the backups it writes must
# never travel with a normal push either.
EXCLUDES+=(--exclude='test262/' --exclude='.sync-bak/')

SSH_OPTS="-o BatchMode=yes -o ConnectTimeout=10 -i $SSH_KEY -p $PHONE_PORT"
RSYNC_OPTS=(-az --human-readable --stats --partial "${EXCLUDES[@]}")

# ------------------------------------------------------------- preflight ----
if [ "$MODE" != "test262" ]; then   # test262 prints its own banner below
  echo "=============================================================="
  if [ "$MODE" = "pull" ]; then
    echo " DIRECTION : PULL   phone -> Windows  (Windows files are OVERWRITTEN)"
    if [ "$DELETE_PULL" = "1" ]; then
      echo " DELETE    : ON  -- files that exist only on Windows WILL BE DELETED"
    else
      echo " DELETE    : OFF -- nothing on Windows is deleted (safe default)"
    fi
  else
    echo " DIRECTION : PUSH   Windows -> phone  (mirror; extra phone files deleted)"
    echo " DELETE    : ON  -- only files inside $REMOTE_DIR are affected"
  fi
  echo " SOURCE    : $SRC_DIR"
  echo " DEST      : ${PHONE_USER}@${PHONE_HOST}  (~/${REMOTE_DIR})"
  [ "$DRY" = "1" ] && echo " MODE      : DRY RUN (nothing is changed)"
  echo "=============================================================="
fi

if [ ! -f "$SSH_KEY" ]; then
  echo "ERROR: SSH key not found: $SSH_KEY" >&2; exit 1
fi

if ! ssh $SSH_OPTS "$PHONE_USER@$PHONE_HOST" 'command -v rsync >/dev/null' 2>/dev/null; then
  echo "ERROR: cannot reach the phone or rsync is missing there." >&2
  echo "  * Is the phone on the same Wi-Fi and sshd running (port $PHONE_PORT)?" >&2
  echo "  * If the IP changed: edit PHONE_HOST at the top of this script." >&2
  echo "  * Install rsync on the phone:  pkg install rsync" >&2
  exit 1
fi

# ------------------------------------------------------- test262 submodule ---
# 54k files, so it gets its own path with its own rules:
#   * git route first: `git submodule update --init --depth 1` on each side
#   * rsync fallback only for content that is not a submodule checkout
#   * --update (never overwrite newer), a backup before touching, NEVER --delete
if [ "$MODE" = "test262" ]; then
  T262="$SRC_DIR/test262"
  DATE_TAG=$(date +%Y%m%d-%H%M%S)
  BK_REL="../.sync-bak/$DATE_TAG"
  echo "=============================================================="
  echo " TARGET    : test262 submodule only"
  echo " DIRECTION : Windows -> phone   (the PC stays the source of truth)"
  echo " DELETE    : NEVER  (--delete is refused on this path)"
  echo " UPDATE    : only-newer (rsync --update); git route checks out the pinned commit"
  echo " BACKUP    : phone:~/$REMOTE_DIR/.sync-bak/$DATE_TAG/"
  [ "$DO_BACKUP" = "0" ] && echo " BACKUP    : DISABLED by --no-backup"
  [ "$DRY" = "1" ] && echo " MODE      : DRY RUN (nothing is changed)"
  echo " SOURCE    : $T262"
  echo " DEST      : ${PHONE_USER}@${PHONE_HOST}:${REMOTE_DIR}/test262"
  echo "=============================================================="

  [ -d "$T262" ] || { echo "ERROR: no test262/ inside $SRC_DIR" >&2; exit 1; }

  # which commit is each side at?
  if [ -e "$T262/.git" ]; then
    local_sha=$(git -C "$T262" rev-parse HEAD 2>/dev/null)
    local_time=$(git -C "$T262" log -1 --format=%ct 2>/dev/null)
    local_kind="git checkout"
  else
    local_sha=$(git -C "$SRC_DIR" ls-tree HEAD test262 2>/dev/null | awk '{print $3}')
    local_time=""
    local_kind="plain files; commit pinned in the parent repo"
  fi
  remote_sha=$(ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" \
    "cd $REMOTE_DIR 2>/dev/null && { git -C test262 rev-parse HEAD 2>/dev/null || git ls-tree HEAD test262 2>/dev/null | awk '{print \$3}'; }" 2>/dev/null)
  remote_time=$(ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" \
    "cd $REMOTE_DIR/test262 2>/dev/null && git log -1 --format=%ct 2>/dev/null" 2>/dev/null)

  echo " local commit : ${local_sha:-<none>}   [$local_kind]"
  echo " phone commit : ${remote_sha:-<none>}"

  if [ -n "$local_sha" ] && [ -n "$remote_sha" ] && [ "$local_sha" != "$remote_sha" ]; then
    newer="unknown (no commit timestamps)"
    if [ -n "$local_time" ] && [ -n "$remote_time" ]; then
      if [ "$local_time" -gt "$remote_time" ]; then newer="Windows (local) is newer"; else newer="the phone is newer"; fi
    fi
    echo
    echo "!! SUBMODULE DIVERGED - files are NOT merged, nothing is copied blindly"
    echo "   windows : $local_sha $( [ -n "$local_time" ] && date -d @"$local_time" '+%Y-%m-%d %H:%M' 2>/dev/null )"
    echo "   phone   : $remote_sha $( [ -n "$remote_time" ] && date -d @"$remote_time" '+%Y-%m-%d %H:%M' 2>/dev/null )"
    echo "   newer   : $newer"
    if [ "$YES" != "1" ]; then
      if [ -t 0 ]; then
        printf "Align the phone to the Windows commit %s? [y/N] " "$local_sha"
        read -r ans
        case "$ans" in y|Y|yes|YES) ;; *) echo "Aborted. Nothing changed on either side."; exit 3 ;; esac
      else
        echo "Aborted: no --yes and stdin is not a terminal. Nothing changed." >&2
        exit 3
      fi
    fi
  fi

  if [ "$DRY" = "1" ]; then
    echo
    echo " (dry-run) would $( [ -e "$T262/.git" ] && echo "run git submodule update --init --depth 1 + checkout $local_sha" || echo "rsync -a --update --backup (no --delete)" )"
    exit 0
  fi

  if [ -e "$T262/.git" ]; then
    echo
    echo " route  : git (submodule update --init --depth 1) - no file copying, no --delete"
    if [ "$DO_BACKUP" = "1" ]; then
      ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" \
        "mkdir -p ~/$REMOTE_DIR/.sync-bak/$DATE_TAG && { git -C ~/$REMOTE_DIR/test262 rev-parse HEAD 2>/dev/null || echo '<no test262 checkout>'; } > ~/$REMOTE_DIR/.sync-bak/$DATE_TAG/test262-previous-sha.txt" 2>/dev/null
      echo " backup : previous phone commit recorded in ~/$REMOTE_DIR/.sync-bak/$DATE_TAG/test262-previous-sha.txt"
    fi
    ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" "cd ~/$REMOTE_DIR && git submodule update --init --depth 1 test262" \
      || { echo "ERROR: git submodule update failed on the phone" >&2; exit 1; }
    ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" "cd ~/$REMOTE_DIR/test262 && git checkout -q $local_sha" \
      || { echo "ERROR: could not check out $local_sha on the phone" >&2; exit 1; }
    rc=0
  else
    echo
    echo " route  : rsync fallback (local test262 is a plain directory, not a git checkout)"
    echo " flags  : -a --update --backup( --backup-dir=$BK_REL )   [NO --delete]"
    BK=()
    if [ "$DO_BACKUP" = "1" ]; then BK=(--backup --backup-dir="$BK_REL"); fi
    rsync -a --human-readable --stats --update "${BK[@]}" \
      -e "ssh $SSH_OPTS" "$T262/" "$PHONE_USER@$PHONE_HOST:$REMOTE_DIR/test262/" 2>&1 | tail -14
    rc=${PIPESTATUS[0]}
  fi

  echo
  echo " verify:"
  echo "   files windows : $(find "$T262" -type f 2>/dev/null | wc -l)"
  echo "   files phone   : $(ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" "find ~/$REMOTE_DIR/test262 -type f 2>/dev/null | wc -l" 2>/dev/null)"
  echo "   phone commit  : $(ssh -n $SSH_OPTS "$PHONE_USER@$PHONE_HOST" "cd ~/$REMOTE_DIR/test262 2>/dev/null && git rev-parse HEAD 2>/dev/null" 2>/dev/null || echo '<not a git checkout>')"
  exit "$rc"
fi

# ---------------------------------------------------------------- run -------
START=$(date +%s)
[ "$DRY" = "1" ] && RSYNC_OPTS+=(--dry-run)

if [ "$MODE" = "pull" ]; then
  if [ "$DELETE_PULL" = "1" ]; then RSYNC_OPTS+=(--delete); fi
  echo "Preview of what would be overwritten/created on Windows:"
  rsync "${RSYNC_OPTS[@]}" -e "ssh $SSH_OPTS" "$REMOTE" "$SRC_DIR/" 2>&1 \
    | grep -E '^(deleting |Number of|Total file size|Total transferred)' || true
  if [ "$DRY" != "1" ]; then
    echo
    printf "Overwrite local files in %s with the phone copy? [y/N] " "$SRC_DIR"
    read -r reply
    case "$reply" in
      y|Y|yes|YES) ;;
      *) echo "Aborted. Nothing changed on Windows."; exit 1 ;;
    esac
  fi
  rsync "${RSYNC_OPTS[@]}" -e "ssh $SSH_OPTS" "$REMOTE" "$SRC_DIR/" 2>&1 | tail -18
  rc=${PIPESTATUS[0]}
else
  rsync "${RSYNC_OPTS[@]}" --delete -e "ssh $SSH_OPTS" "$SRC_DIR/" "$REMOTE" 2>&1 | tail -18
  rc=${PIPESTATUS[0]}
fi

END=$(date +%s)
echo "--------------------------------------------------------------"
echo "Finished in $((END-START))s (rsync exit $rc)"
[ "$rc" -ne 0 ] && echo "rsync reported an error above." >&2
exit "$rc"
