#!/bin/sh
set -eu

image=triggeron-netsim:sdd
if [ "$#" -eq 0 ]; then
    set -- ideal s50 s100 s100@60 s100@144 s150 hitch load
fi
for scenario do
    case "$scenario" in
        ideal|s50|s100|s100@60|s100@144|s150|hitch|load) ;;
        *) echo "unknown scenario: $scenario" >&2; exit 2 ;;
    esac
done

uname -r
docker build -f tools/Dockerfile.netsim -t "$image" .
results=$(mktemp ./netsim.XXXXXX)
trap 'rm -f "$results"' EXIT

run_scenario() {
    name=triggeron-netsim-$(echo "$1" | tr @ -)-$$
    docker run --rm --name "$name" --network none --cap-add NET_ADMIN "$image" sh -ec '
        scenario=$1
        hz=250
        seconds=300
        labels="A B"
        case "$scenario" in
            ideal) ;;
            # Keep peers connected through the last 120 s sample. Their
            # wall-clock exit otherwise races the tick 7744 status line.
            load) seconds=121; labels="A B C D E F G H I J" ;;
            s50) set -- 25ms 5ms 1% ;;
            s150) set -- 75ms 15ms 5% ;;
            *) set -- 50ms 10ms 3% ;;
        esac
        case "$scenario" in
            s100@60) hz=60 ;;
            s100@144) hz=144 ;;
        esac
        if [ "$scenario" != ideal ] && [ "$scenario" != load ]; then
            # A child pfifo alone still allows overtaking on the lab kernel.
            tc qdisc add dev lo root handle 1: netem delay "$1" "$2" distribution normal loss "$3" rate 1gbit
            tc qdisc add dev lo parent 1:1 handle 10: pfifo limit 1000
        fi

        ./game_server --port=7902 --min-players=99 >server.log 2>&1 &
        server=$!
        sleep 1
        kill -0 "$server" || { cat server.log; exit 1; }
        bots=""
        for label in $labels; do
            script=all
            if [ "$scenario" != load ] && [ "$label" = B ]; then script=move; fi
            ./bot_client --port 7902 --secs "$seconds" --label "$label" --script "$script" \
                --recv-quantize-hz "$hz" >"$label.json" 2>"$label.log" &
            bots="$bots $!"
        done
        if [ "$scenario" = hitch ]; then
            sleep 30
            kill -STOP "$server"
            sleep 1
            kill -CONT "$server"
            for pid in $bots; do kill -USR1 "$pid"; done
        fi
        failed=0
        for pid in $bots; do wait "$pid" || failed=1; done
        kill -TERM "$server"
        wait "$server"
        tc -s qdisc show dev lo
        for label in $labels; do
            if [ "$failed" = 1 ]; then tail -20 "$label.log"; fi
            grep -E " resync | resumed | mismatch | timeout |corrected=1|underruns=\+[1-9]" "$label.log" || :
            if [ "$label" = A ]; then
                grep -m1 " trace " A.log || :
                if [ "$scenario" = hitch ]; then grep -E " trace t=3[0-5]\." A.log || :; fi
            fi
            cat "$label.json"
        done
        if [ "$scenario" = load ]; then grep " Tick: " server.log; fi
        grep " TickStats " server.log
        exit "$failed"
    ' netsim "$1"
}

gate() {
    python3 - "$1" "$results" <<'PY'
import json
import re
import sys

scenario, path = sys.argv[1:]
lines = open(path).read().splitlines()
bots = [json.loads(line) for line in lines if line.startswith("{")]
if [b["label"] for b in bots] != list("ABCDEFGHIJ" if scenario == "load" else "AB"):
    sys.exit("missing bot results")
if any(min(b["snapshots"], b["comparable"], b["ticks"], b["server_ticks"],
           b["remote_samples"]) <= 0 for b in bots):
    sys.exit("missing samples")
a = bots[0]
failed = False
print("scenario | metric | measured | target | result")

def check(metric, value, target, ok):
    global failed
    failed |= not ok
    print(f"{scenario} | {metric} | {value} | {target} | {'PASS' if ok else 'FAIL'}")

def percent(num, den, limit, strict=False):
    value = 100 * a[num] / a[den]
    check(num + "/" + den, f"{value:.6f}%", ("<" if strict else "<=") + f"{limit}%",
          value < limit if strict else value <= limit)

if scenario in ("ideal", "s100"):
    percent("corrected", "comparable", 1)
if scenario in ("s100", "s150"):
    percent("corrected_pos_ge_1cm", "snapshots", 1 if scenario == "s100" else 5)
if scenario == "s100":
    check("fire_mismatches", a["fire_mismatches"], "==0", a["fire_mismatches"] == 0)
    for field, limit in [("shots", 1000), ("taps", 200)]:
        check(field, a[field], f">={limit}", a[field] >= limit)
    percent("underruns", "server_ticks", 0.5, strict=True)
    for field, limit in [("interp_delay_ms_avg", 50), ("interp_delay_ms_p95", 60),
                         ("interp_extrapolated_pct", 1)]:
        check(field, a[field], f"<={limit}", a[field] <= limit)
    percent("snap_reordered", "snapshots", 1)
elif scenario == "s150":
    streak = a["longest_corrected_streak"]
    check("longest_corrected_streak", streak, "<=3", streak <= 3)
elif scenario == "hitch":
    if not any(line.startswith("[A] resumed ") for line in lines):
        sys.exit("missing resume marker")
    check("recovery_s", a["recovery_s"], "<=2", a["recovery_s"] <= 2)
elif scenario == "load":
    stats = [line for line in lines if " TickStats " in line]
    if len(stats) != 1:
        sys.exit("missing or duplicate TickStats")
    match = re.search(r"TickStats n=(\d+) p50=[\d.]+ms p99=(\d+\.\d+)ms max=[\d.]+ms", stats[0])
    if not match or int(match[1]) < 121 * 64:
        sys.exit("invalid or incomplete run-wide TickStats")
    p99 = float(match[2])
    check("TickStats p99", p99, "<2ms", p99 < 2)
    # The server gets one second to start. Require all 120 subsequent reports.
    status = [line for line in lines if " Tick: " in line]
    expected = list(range(128, 121 * 64 + 1, 64))
    window = [re.search(r" Tick: (\d+) \| Clients: \d+ \| Players: (\d+) \|", line)
              for line in status]
    if not all(window):
        sys.exit("malformed status line")
    samples = [(int(m[1]), int(m[2])) for m in window if 128 <= int(m[1]) <= 121 * 64]
    good = sum(count == 10 for _, count in samples)
    check("Players: 10", f"{good}/{len(samples)}", "120/120", samples == [(t, 10) for t in expected])
elif scenario != "ideal":
    print(f"{scenario} | RTT mean | {a['rtt_ms_avg']}ms | report only | REPORT")
sys.exit(int(failed))
PY
}

failed=0
for scenario do
    echo "===== $scenario ====="
    result=0
    run_scenario "$scenario" >"$results" || result=$?
    cat "$results"
    if [ "$result" -ne 0 ] || ! gate "$scenario"; then
        echo "$scenario FAIL"
        failed=1
    fi
done
exit "$failed"
