#!/bin/sh
# Copy this working tree to the lab box and run a command there.
# A per-worktree flock on the lab serializes concurrent runs so they
# cannot delete each other's synced tree mid-build.
set -u

if [ "$#" -eq 0 ]; then
    echo "usage: sh tools/lab.sh <command...>" >&2
    exit 2
fi

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || exit 2
NAME=$(basename "$ROOT")

bad=0
case "$NAME" in
    ''|.*) bad=1 ;;
esac
case "$NAME" in
    *[!A-Za-z0-9._-]*) bad=1 ;;
esac
if [ "$bad" -ne 0 ]; then
    echo "lab.sh: refusing unsafe worktree name '$NAME'" >&2
    exit 2
fi

ARCHIVE=$(mktemp) || { echo "lab.sh: mktemp failed" >&2; exit 2; }
trap 'rm -f "$ARCHIVE"' EXIT HUP INT TERM

if ! tar --exclude=.git --exclude=build --exclude='*.o' -cf "$ARCHIVE" -C "$ROOT" .; then
    echo "lab.sh: tar failed; nothing was sent" >&2
    exit 1
fi

ssh lab "
set -e
mkdir -p \"\$HOME/triggeron\"
exec 9>\"\$HOME/triggeron/.$NAME.lock\"
flock 9
rm -rf \"\$HOME/triggeron/$NAME\"
mkdir -p \"\$HOME/triggeron/$NAME\"
cd \"\$HOME/triggeron/$NAME\"
tar -xf -
find . -type f \( -name '*.sh' -o -name Makefile -o -name '*.cpp' -o -name '*.h' \) -exec sed -i 's/\r\$//' {} +
set +e
$*
" < "$ARCHIVE"
