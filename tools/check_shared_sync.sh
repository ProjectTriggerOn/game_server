#!/bin/sh
# The byte compare must catch a CR-only edit, so it gets no normalization flags.
# The file-list compare names a missing or extra file independently of content.
set -u

if [ "$#" -gt 1 ]; then
    echo "usage: sh tools/check_shared_sync.sh [client_root]" >&2
    exit 2
fi

client_root=${1:-../game_client}

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || {
    echo "check_shared_sync: cannot locate the repo root from $0" >&2
    exit 2
}

# A relative client_root belongs to the caller's cwd, not to the repo root.
case $client_root in
    /*|[A-Za-z]:/*|[A-Za-z]:\\*) ;;
    *) client_root=$PWD/$client_root ;;
esac

server_shared=$ROOT/Shared
client_shared=$client_root/Shared

if [ ! -d "$server_shared" ]; then
    echo "check_shared_sync: $server_shared: not found" >&2
    exit 2
fi
if [ ! -d "$client_shared" ]; then
    echo "check_shared_sync: $client_shared: not found (the client needs a byte-identical copy of Shared/)" >&2
    exit 1
fi

tmp=$(mktemp -d) || { echo "check_shared_sync: mktemp -d failed" >&2; exit 2; }
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

list_files() {
    ( cd -- "$1" && find . -type f -print | sed 's|^\./||' | LC_ALL=C sort ) > "$2"
}

status=0

if ! list_files "$server_shared" "$tmp/server.list" || ! list_files "$client_shared" "$tmp/client.list"; then
    echo "check_shared_sync: cannot list the files under Shared/" >&2
    exit 2
fi

if ! diff -u "$tmp/server.list" "$tmp/client.list"; then
    echo "check_shared_sync: file sets differ ('-' server-only, '+' client-only)" >&2
    status=1
fi

if ! diff -r "$server_shared" "$client_shared"; then
    echo "check_shared_sync: file contents differ" >&2
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "check_shared_sync: Shared/ matches $client_shared"
fi
exit "$status"
