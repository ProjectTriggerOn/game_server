<p align="center">
  <a href="./README.md">English</a> | 日本語
</p>

# TriggerOn Server

マルチプレイヤー FPS「TriggerOn」のサーバー権威型ゲームサーバー。Linux 上で動作し、Docker によるデプロイに対応。

Windows クライアントは [game_client](https://github.com/ProjectTriggerOn/game_client) です。通信プロトコルを共有しているため、両方を揃えてリリースしています。

## 主な機能

- 最大 10 人のプレイヤーを 64 Hz（1 tick あたり 15.625 ms）で処理します。同じ tick 内で両チームが得点できます。クライアントのオフラインモックも同じ `GameServer` でカウントダウンから戦闘まで処理します。
- クライアントは `Shared/` の決定論的な C++17 コードで移動と反動を予測します。毎 tick の入力に過去最大 3 件を添えて送信します。サーバーは 32 tick 分の入力を保持し、先行量と入力不足の回数を通知します。クライアントは時計を調整し、通信の揺らぎに応じて先行量を増やします。
- 入力が届かない場合、ボタンを押した瞬間の情報を消し、最長 250 ms まで直近の移動を継続します。ラグ補償用に 128 tick（2 秒）の位置履歴を保持し、最大 500 ms 巻き戻します。
- 2 人が参加すると 5 秒のカウントダウンが始まります。制限時間は 60 秒で、先に 10 キルしたチームの勝利です。復活タイマーは `PLAYING` 中だけ進みます。

## 動作環境

**ネイティブビルド:**
- Linux（Debian / Ubuntu 推奨）
- C++17 対応の g++
- make

**Docker ビルド:**
- Docker

## クイックスタート

```bash
make
./game_server --port=7777 --map=yard.map
# または小さなエンジン検証用ボックス:
./game_server --port=7777 --map=default.map
```

## Docker

```bash
# ビルド
docker build -t triggeron-server .

# 実行
docker run -p 7777:7777/udp triggeron-server
```

イメージには `default.map` と `yard.map` が `/app/` に同梱され、作業ディレクトリが `/app` のため既定の `--map=yard.map` がそのまま解決されます。小さなエンジン検証用ボックスで動かす場合は `--map=default.map` を渡してください。別のマップで動かす場合は同梱名のいずれかにマウントしてください。

```bash
docker run -p 7777:7777/udp -v ./my.map:/app/yard.map triggeron-server
```

### Docker Compose

Docker Hub から公開イメージを取得して実行する場合:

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

## サーバーオプション

| オプション | 既定値 | 動作 |
| --- | --- | --- |
| `--port` | 7777 | UDP ポート、1–65535 |
| `--map` | `yard.map` | 読み込めない場合は内蔵マップを使用します。プレイ前に衝突判定用のチェックサムを確認してください。 |
| `--min-players` | 2 | 開始に必要な参加人数、1–99。10 を超えるとウォームアップが続きます。 |
| `--lagcomp-log` | 無効 | 表示 tick、巻き戻し時間、命中結果を記録します。 |

値は `--name=value` 形式で指定します。不正な値では起動を中止し、未知のオプションには警告を出します。

## プロトコル v2

ENet 接続時に `PROTOCOL_VERSION` を送信します。版が異なる場合はマップ情報の送信前に切断します。接続後、参加要求を送った時点でプレイヤーになります。サイズには種別の 1 バイトを含みます。

| パケット | 方向 | バイト数 |
| --- | --- | ---: |
| `MAP_INFO` | サーバー → クライアント | 69 |
| `JOIN_REQUEST` | クライアント → サーバー | 1 |
| `INPUT` | クライアント → サーバー | 133 |
| `SNAPSHOT` | サーバー → クライアント | 573 |

`Network/net_limits.h` で以下の上限を設定しています。

| 対象 | 上限 |
| --- | --- |
| 接続ごとの入力 | 4 パケット/tick（256/秒）、バケット容量 32 |
| 1 回のポーリング | 4096 イベント |
| パケットサイズ | 1024 バイト |

## テスト

リポジトリのルートで実行します。セッションテストはポート競合、観戦、参加、待機中の接続、試合開始、入力停止、バージョン不一致、満員時の拒否と空き枠への再接続を検証します。テスト用ポートは 7900–7999 です。ネットワークシミュレーションには Linux、Docker、Python 3 が必要です。netem は使い捨てコンテナのループバックにだけ適用します。

```sh
make && make tools && make test && make digest
./build/sim_digest yard.map --out build/digest_gcc.txt
sh tools/check_shared_sync.sh ../game_client
sh tools/run_sessiontest.sh 7901
sh tools/run_floodtest.sh 7902
sh tools/docker_smoke.sh
sh tools/run_netsim.sh
```

Windows では VS 2022 Build Tools を使い `powershell -File tools/msvc_shared_tests.ps1` を実行します。`build/msvc/digest.txt` と Linux の出力がバイト単位で一致するか確認します。

## ディレクトリ構成

- `main.cpp`、`Network/` — 起動設定、64 Hz の制御、ENet 通信、受信制限、処理時間の集計
- `Shared/` — クライアントと共有する通信形式、シミュレーション、予測、時計、マップ読み込み
- `Shared/server/` — 専用サーバーとモックが使うゲーム処理と通信インターフェース
- `tests/`、`tools/` — 単体・セッション・負荷テスト、通信環境の再現、Docker 起動確認
- `ThirdParty/enet/` — ENet ヘッダーと Linux 用静的ライブラリ
