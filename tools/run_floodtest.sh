#!/bin/sh
# Single-client-flood scenario over loopback. The attacker floods InputPackets;
# the victim is a normal 64 packets/s player whose snapshot interval must stay
# at the 64 Hz tick period (15.625ms).
#
# Timeline (30s):
#   T+0s    server starts (pinned to core 0), then the "up" check
#   T+2s    VICTIM: a normal 64/s player joins and measures its snapshot interval
#   T+12s   ATTACKER: blasts packets as fast as possible for 15s
#   T+27s   flood ends; the victim runs 5s more, then everything is torn down
#
# The run fails closed: all 15 flood-window seconds must carry a snapshot
# sample inside 14.0625-17.1875 ms, the attacker's own ID must be throttled,
# and the server must still be alive to shut down cleanly with one TickStats.
#
# Override the attacker mode with FLOOD_MODE=junk for a malformed flood.
# Usage: tools/run_floodtest.sh [port]   (default 7902; only 7900-7999)
set -u

PORT="${1:-7902}"
case "$PORT" in
    79[0-9][0-9]) ;;
    *) echo "invalid port '$PORT': the test lab only allows 7900-7999" >&2; exit 2 ;;
esac

SRV=./game_server
CLIENT=./floodtest
for bin in "$SRV" "$CLIENT"; do
    if [ ! -x "$bin" ]; then
        echo "missing $bin - build with: make && make tools"
        exit 2
    fi
done

NCORES=$(nproc)
FLOOD_MODE="${FLOOD_MODE:-flood}"
echo "===== flood test | cores=$NCORES | attacker mode=$FLOOD_MODE | port=$PORT ====="

# Core pinning (server isolated so tick slowdown is attributable to packet work,
# not CPU theft). Falls back to no pinning when fewer than 3 cores are available.
if [ "$NCORES" -ge 3 ]; then
    SRV_PIN="taskset -c 0"
    VIC_PIN="taskset -c 1"
    LOAD_PIN="taskset -c 2-$((NCORES - 1))"
else
    SRV_PIN=""; VIC_PIN=""; LOAD_PIN=""
    echo "(warning: <3 cores, not pinning - server/clients will share cores)"
fi

LOG=$(mktemp -d "${TMPDIR:-/tmp}/floodtest.XXXXXX") || exit 2
SRV_PID=
VIC_PID=
FAILED=0

cleanup() {
    if [ -n "${SRV_PID:-}" ]; then
        kill "$SRV_PID" 2>/dev/null || true
        wait "$SRV_PID" 2>/dev/null || true
        SRV_PID=
    fi
    if [ -n "${VIC_PID:-}" ]; then
        kill "$VIC_PID" 2>/dev/null || true
        wait "$VIC_PID" 2>/dev/null || true
        VIC_PID=
    fi
    rm -rf "$LOG"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

$SRV_PIN "$SRV" --port="$PORT" --map=yard.map > "$LOG/server.log" 2>&1 &
SRV_PID=$!
sleep 2

# Fail closed: no clients may run against a server that is not up.
if ! kill -0 "$SRV_PID" 2>/dev/null; then
    echo "--- FAIL server exited during startup ---"
    cat "$LOG/server.log"
    exit 1
fi
if ! grep -q "Listening on port $PORT" "$LOG/server.log"; then
    echo "--- FAIL server never reported listening on port $PORT ---"
    cat "$LOG/server.log"
    exit 1
fi
echo "--- server up (pid $SRV_PID)"

$VIC_PIN "$CLIENT" --label VICTIM --port "$PORT" --rate 64 --secs 30 \
    > "$LOG/victim.log" 2>&1 &
VIC_PID=$!

sleep 10
echo "--- [T+12s] >>> FLOOD START <<<"
$LOAD_PIN "$CLIENT" --label ATTACKER --port "$PORT" --"$FLOOD_MODE" --secs 15 \
    > "$LOG/attacker.log" 2>&1
ATTACK_RC=$?
echo "--- [T+27s] >>> FLOOD END <<<"

wait "$VIC_PID" 2>/dev/null
VIC_RC=$?
VIC_PID=
sleep 1

SRV_ALIVE=0
if kill -0 "$SRV_PID" 2>/dev/null; then
    SRV_ALIVE=1
    kill "$SRV_PID" 2>/dev/null || true
fi
wait "$SRV_PID" 2>/dev/null
SRV_RC=$?
SRV_PID=

# Victim: every flood-window second needs a sample, compared before display
# rounding against the true 64 Hz period +-10% (14.0625-17.1875 ms).
echo
echo "===== VICTIM snapshot intervals (flood window t=11..25s) ====="
sed -n 's|^\[VICTIM\] t=\([0-9][0-9]*\)s .*snapInterval(avg/max)=\([0-9][0-9.]*\)/[0-9][0-9.]*ms samples=\([0-9][0-9]*\).*|\1 \2 \3|p' \
    "$LOG/victim.log" > "$LOG/samples.txt"

if [ ! -s "$LOG/samples.txt" ]; then
    echo "   FAIL no VICTIM progress lines with a snapshot sample"
    FAILED=1
else
    awk '
        {
            t = $1 + 0
            if (t < 11 || t > 25) next
            seen[t]++
            if (seen[t] == 1) { avg[t] = $2 + 0; samples[t] = $3 + 0 }
        }
        END {
            bad = 0
            for (k = 11; k <= 25; ++k) {
                if (seen[k] == 0) {
                    printf "   FAIL missing second t=%ds\n", k
                    bad = 1
                    continue
                }
                if (seen[k] > 1) {
                    printf "   FAIL duplicate second t=%ds (%d lines)\n", k, seen[k]
                    bad = 1
                }
                if (samples[k] == 0) {
                    printf "   FAIL zero-sample second t=%ds\n", k
                    bad = 1
                    continue
                }
                printf "   t=%ds samples=%d avg=%.6fms\n", k, samples[k], avg[k]
                if (avg[k] < 14.0625 || avg[k] > 17.1875) {
                    printf "   FAIL t=%ds avg=%.6fms outside 14.0625-17.1875ms\n",
                           k, avg[k]
                    bad = 1
                }
            }
            exit bad
        }
    ' "$LOG/samples.txt" || FAILED=1
fi

# Attacker: the unique non-victim connection after the join must be throttled.
echo
echo "===== THROTTLE ATTRIBUTION ====="
ATTRIBUTION=$(awk -f tools/attribution.awk "$LOG/server.log")
KIND=$(printf '%s\n' "$ATTRIBUTION" | cut -d' ' -f1)
case "$KIND" in
    ATTACKER)
        ATTACKER_ID=$(printf '%s\n' "$ATTRIBUTION" | cut -d' ' -f2)
        VICTIM_ID=$(printf '%s\n' "$ATTRIBUTION" | cut -d' ' -f3)
        ATTACKER_THROTTLES=$(printf '%s\n' "$ATTRIBUTION" | cut -d' ' -f4)
        echo "   victim Player $VICTIM_ID (its 'Player N joined' line)"
        echo "   attacker Player $ATTACKER_ID (the only non-victim connection after that join)"
        if [ "$ATTACKER_THROTTLES" -ge 1 ]; then
            echo "   PASS attacker throttled ($ATTACKER_THROTTLES report(s))"
        else
            echo "   FAIL no 'Peer throttled: Player $ATTACKER_ID' line while it was connected"
            FAILED=1
        fi
        if grep -qE "Peer throttled: Player ${VICTIM_ID} " "$LOG/server.log"; then
            echo "   WARN victim was also throttled (accepted, not a failure):"
            grep -E "Peer throttled: Player ${VICTIM_ID} " "$LOG/server.log" | head -2 | sed 's/^/        /'
        fi
        ;;
    AMBIGUOUS)
        echo "   FAIL ambiguous attacker attribution: candidates:$(printf '%s\n' "$ATTRIBUTION" | cut -d' ' -f2- | sed 's/^/ /')"
        FAILED=1
        ;;
    *)
        echo "   FAIL could not attribute the attacker (${ATTRIBUTION:-no attribution output})"
        FAILED=1
        ;;
esac

# Server: alive at the shutdown signal, exit 0, exactly one run-wide summary.
echo
echo "===== SERVER SHUTDOWN ====="
if [ "$SRV_ALIVE" -ne 1 ]; then
    echo "   FAIL server died before the shutdown signal"
    FAILED=1
fi
if [ "$SRV_RC" -ne 0 ]; then
    echo "   FAIL server shutdown exit status $SRV_RC"
    FAILED=1
fi
TICKSTATS=$(grep -c "TickStats n=" "$LOG/server.log" || true)
if [ "$TICKSTATS" -eq 1 ]; then
    echo "   PASS $(grep "TickStats n=" "$LOG/server.log")"
else
    echo "   FAIL expected one TickStats line, found $TICKSTATS"
    FAILED=1
fi

# Client exit statuses.
if [ "$ATTACK_RC" -ne 0 ]; then
    echo "   FAIL attacker exited $ATTACK_RC"
    tail -5 "$LOG/attacker.log" | sed 's/^/        /'
    FAILED=1
fi
if [ "$VIC_RC" -ne 0 ]; then
    echo "   FAIL victim exited $VIC_RC"
    tail -5 "$LOG/victim.log" | sed 's/^/        /'
    FAILED=1
fi

echo
echo "===== SERVER STATUS LINES (Tick / Net / throttle per ~1s) ====="
grep -E "Tick:|Net:|throttled" "$LOG/server.log" | tail -20 || true

echo
if [ "$FAILED" -eq 0 ]; then
    echo "===== ALL PASS ====="
else
    echo "===== FAILURES ====="
fi
exit "$FAILED"
