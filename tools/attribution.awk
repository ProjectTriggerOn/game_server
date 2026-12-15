# Reads a flood-test server log and prints one line:
#   ATTACKER <attackerId> <victimId> <throttleCount>
#   AMBIGUOUS <id>...
#   NOJOIN
#
# The victim is the player named by its join line. The attacker must be the
# ONLY non-victim connection logged after that join. Throttle reports count
# only while that connection is live (after its connect line, and before its
# disconnect line when one was logged).

function id_after(marker,    s) {
    s = $0
    sub(marker, "", s)
    sub(/ .*/, "", s)
    return s
}

/Player [0-9]+ joined/ {
    if (!joined) {
        joined = 1
        victim = id_after(".*Player ")
    }
}

joined && /Client connected as Player [0-9]+/ {
    id = id_after(".*Client connected as Player ")
    if (id != victim && !(id in candidate)) {
        candidate[id] = 1
        ids[++count] = id
        connectLine[id] = NR
    }
}

/Peer throttled: Player [0-9]+/ {
    id = id_after(".*Peer throttled: Player ")
    throttleLines[id] = throttleLines[id] " " NR
}

/Player [0-9]+ disconnected/ {
    id = id_after(".*Player ")
    if (!(id in disconnectLine)) {
        disconnectLine[id] = NR
    }
}

END {
    if (!joined) {
        print "NOJOIN"
        exit 1
    }
    if (count != 1) {
        printf "AMBIGUOUS"
        for (i = 1; i <= count; ++i) {
            printf " %s", ids[i]
        }
        printf "\n"
        exit 1
    }
    attacker = ids[1]
    start = connectLine[attacker]
    stop = (attacker in disconnectLine) ? disconnectLine[attacker] : 0
    throttles = 0
    n = split(throttleLines[attacker], parts, " ")
    for (i = 1; i <= n; ++i) {
        line = parts[i] + 0
        if (line > start && (stop == 0 || line < stop)) {
            ++throttles
        }
    }
    printf "ATTACKER %s %s %d\n", attacker, victim, throttles
}
