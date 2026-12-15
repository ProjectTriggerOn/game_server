#!/bin/sh
# Server lifecycle conformance suite over loopback. Seven things a dedicated
# server must get right before anyone can play on it:
#
#   1. bind      A server that cannot take its port MUST die, not pretend.
#   2. lurker    A connected peer that has not asked to join is not a player:
#                no spawn, no snapshots.
#   3. join      ...and once it does ask, it becomes one.
#   4. phantom   Idle peers do not count toward MatchConfig::MIN_PLAYERS, so
#                clients parked on the title screen cannot start - and burn -
#                a match nobody is playing.
#   5. match     The control for 4: two peers that DO join must still carry the
#                room WAITING -> COUNTDOWN -> PLAYING.
#   6. silent    A joined player that stops sending input while its peer is
#                still up must stop acting on its last command.
#   7. version   A peer speaking another protocol version is dropped with
#                DisconnectReason::VERSION_MISMATCH and never sees MAP_INFO.
#
# Usage: tools/run_sessiontest.sh [port]   (default 7901; only 7900-7999)
#=============================================================================
set -u

PORT="${1:-7901}"
MAP="${MAP:-yard.map}"
SRV=./game_server
TEST=./session_test

case "$PORT" in
    79[0-9][0-9]) ;;
    *) echo "invalid port '$PORT': the test lab only allows 7900-7999" >&2; exit 2 ;;
esac

for bin in "$SRV" "$TEST"; do
    if [ ! -x "$bin" ]; then
        echo "missing $bin - build with: make && make tools"
        exit 2
    fi
done

LOGDIR=$(mktemp -d "${TMPDIR:-/tmp}/sessiontest.XXXXXX") || exit 2
S1=
FAILED=0

cleanup() {
    if [ -n "${S1:-}" ]; then
        kill "$S1" 2>/dev/null || true
        wait "$S1" 2>/dev/null || true
        S1=
    fi
    rm -rf "$LOGDIR"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

echo "===== server session suite | port=$PORT | map=$MAP ====="

#-----------------------------------------------------------------------------
# 1. bind: the second server on a taken port must exit 1 with the diagnostic.
#-----------------------------------------------------------------------------
echo
echo "--- [1/7] bind: a server that cannot take its port must exit 1 with the diagnostic"
"$SRV" --port="$PORT" --map="$MAP" > "$LOGDIR/server.log" 2>&1 &
S1=$!
sleep 2

if ! kill -0 "$S1" 2>/dev/null; then
    echo "   FAIL the first server did not stay up - port $PORT already in use?"
    cat "$LOGDIR/server.log"
    exit 2
fi
if ! grep -q "Listening on port $PORT" "$LOGDIR/server.log"; then
    echo "   FAIL the first server never reported listening on port $PORT"
    cat "$LOGDIR/server.log"
    exit 2
fi

# The second one must reject the taken port: exit status 1 with the bind
# diagnostic. A crash, a timeout or a missing timeout utility all fail.
if ! command -v timeout >/dev/null 2>&1; then
    echo "   FAIL timeout utility is missing"
    FAILED=1
else
    timeout 5 "$SRV" --port="$PORT" --map="$MAP" > "$LOGDIR/second.log" 2>&1
    RC=$?
    if [ "$RC" -ne 1 ]; then
        echo "   FAIL second server exited $RC, expected the bind-failure status 1"
        grep -E "ERROR|Running|Tick:" "$LOGDIR/second.log" | head -4 | sed 's/^/        /'
        FAILED=1
    elif ! grep -q "Cannot serve on UDP port" "$LOGDIR/second.log"; then
        echo "   FAIL second server exited 1 without the bind diagnostic"
        cat "$LOGDIR/second.log"
        FAILED=1
    else
        echo "   PASS second server exited 1 with the bind diagnostic"
    fi
fi

#-----------------------------------------------------------------------------
# 2-7. connect/join split and version gate, against the healthy first server.
#-----------------------------------------------------------------------------
echo
echo "--- [2/7] lurker"
"$TEST" --scenario lurker --port "$PORT" --secs 8 || FAILED=1

echo
echo "--- [3/7] join"
"$TEST" --scenario join --port "$PORT" --secs 8 || FAILED=1

echo
echo "--- [4/7] phantom"
"$TEST" --scenario phantom --port "$PORT" --secs 16 || FAILED=1

echo
echo "--- [5/7] match"
"$TEST" --scenario match --port "$PORT" || FAILED=1

echo
echo "--- [6/7] silent"
"$TEST" --scenario silent --port "$PORT" || FAILED=1

echo
echo "--- [7/7] version"
"$TEST" --scenario version --port "$PORT" --version 1 || FAILED=1

kill "$S1" 2>/dev/null
wait "$S1" 2>/dev/null
S1=

echo
if [ "$FAILED" -ne 0 ]; then
    echo "--- server log (WARN/ERROR/last ticks) ---"
    grep -E "WARN|ERROR|Tick:" "$LOGDIR/server.log" | tail -20
fi
if [ "$FAILED" -eq 0 ]; then
    echo "===== ALL PASS ====="
else
    echo "===== FAILURES ====="
fi
exit "$FAILED"
