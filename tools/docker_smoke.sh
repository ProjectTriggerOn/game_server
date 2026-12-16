#!/bin/sh
set -eu

image=triggeron-server-smoke-$(date +%s)-$$
id=
cleanup() {
    if [ -n "$id" ]; then
        docker stop "$id" >/dev/null || :
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

docker build -t "$image" .
id=$(docker run -d --rm --network none "$image" --port=7903)
for second in $(seq 1 30); do
    if docker logs "$id" 2>&1 | grep -F "Loaded map 'yard'"; then
        test "$(docker inspect -f '{{.State.Running}}' "$id")" = true
        exit 0
    fi
    sleep 1
done
docker logs "$id" >&2
exit 1
