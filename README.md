<p align="center">
  English | <a href="./README_JP.md">日本語</a>
</p>

# TriggerOn Server

Authoritative game server for TriggerOn — a multiplayer networked FPS. Runs on Linux, deployed via Docker.

The Windows client is [game_client](https://github.com/ProjectTriggerOn/game_client). The two share the wire protocol, so they are released together.

## Features

- The server simulates up to ten players at 64 Hz (15.625 ms per tick). Both teams can score in the same tick. The client’s offline mock runs the same `GameServer`, including countdown and combat.
- The client predicts movement and recoil with the deterministic C++17 code in `Shared/`. Each tick it sends a command and up to three previous commands. The server buffers 32 ticks and reports input lead and underruns. The client adjusts its clock and adds a margin for jitter.
- On missing input the server clears button edges and repeats recent movement for up to 250 ms. Lag compensation keeps 128 ticks (2 s) of position history and limits rewind to 500 ms.
- Two joined players start a 5 s countdown. The first team to 10 kills wins, with a 60 s time limit. Respawn timers run only during `PLAYING`.

## Requirements

**Native build:**
- Linux (Debian/Ubuntu recommended)
- g++ with C++17 support
- make

**Docker build:**
- Docker

## Quick Start

```bash
make
./game_server --port=7777 --map=yard.map   # the default; client: [network].map = "yard"
# or the small engine-test box:
./game_server --port=7777 --map=default.map
```

## Docker

```bash
# Build
docker build -t triggeron-server .

# Run
docker run -p 7777:7777/udp triggeron-server
```

The image ships `default.map` and `yard.map` at `/app/` and runs with `/app` as its working directory, so the default `--map=yard.map` resolves. To run the small engine-test box instead, pass `--map=default.map`. To simulate any other map, mount it over one of the shipped names:

```bash
docker run -p 7777:7777/udp -v ./my.map:/app/yard.map triggeron-server
```

### Docker Compose

To pull and run the published image from Docker Hub:

```yaml
# docker-compose.yml
services:
  game-server:
    image: pisto3/triggeron_game_server:latest
    ports:
      - "7777:7777/udp"
    restart: unless-stopped
```

```bash
docker compose up -d
```

## Server options

| Option | Default | Behavior |
| --- | --- | --- |
| `--port` | 7777 | UDP port, 1–65535 |
| `--map` | `yard.map` | Unreadable files trigger the compiled fallback. Check the collision checksum before playing. |
| `--min-players` | 2 | Joined players required for countdown, 1–99. A value above ten keeps the server in warm-up. |
| `--lagcomp-log` | off | Log the viewed tick, rewind time and hit result. |

Use `--name=value` for options with arguments. Invalid values stop startup. Unknown flags generate a warning.

## Protocol v2

The client sends `PROTOCOL_VERSION` in ENet connect data. A mismatch disconnects the peer before map transfer. A connected peer only becomes a player after joining. Sizes include the type byte.

| Packet | Direction | Bytes |
| --- | --- | ---: |
| `MAP_INFO` | Server → client | 69 |
| `JOIN_REQUEST` | Client → server | 1 |
| `INPUT` | Client → server | 133 |
| `SNAPSHOT` | Server → client | 573 |

`Network/net_limits.h` sets the following limits.

| Resource | Limit |
| --- | --- |
| Input per peer | 4 packets/tick (256/s), bucket depth 32 |
| Events per poll | 4096 |
| Packet size | 1024 bytes |

## Tests

Run from the repository root. The session suite checks port conflicts, spectators, joining, idle peers, match start, stale input, protocol mismatch and admission after a full room frees a slot. Test tools use ports 7900–7999. Network simulation requires Linux, Docker and Python 3. Only the disposable container’s loopback uses netem.

```sh
make && make tools && make test && make digest
./build/sim_digest yard.map --out build/digest_gcc.txt
sh tools/check_shared_sync.sh ../game_client
sh tools/run_sessiontest.sh 7901
sh tools/run_floodtest.sh 7902
sh tools/docker_smoke.sh
sh tools/run_netsim.sh
```

On Windows, run `powershell -File tools/msvc_shared_tests.ps1` with VS 2022 Build Tools. Compare `build/msvc/digest.txt` byte for byte with the Linux digest.

## Project structure

- `main.cpp`, `Network/` — CLI, 64 Hz scheduling, ENet transport, limits and timing reports
- `Shared/` — wire format, simulation, prediction, clocks and map loader mirrored in the client
- `Shared/server/` — authoritative simulation and transport interface used by both the dedicated server and mock
- `tests/`, `tools/` — unit tests, session and load checks, network simulation and Docker smoke test
- `ThirdParty/enet/` — ENet headers and Linux static library
