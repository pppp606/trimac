# btrouter firmware

XIAO nRF52840 用 Zephyr / nRF Connect SDK アプリケーション。

## 使用バージョン

- nRF Connect SDK **v3.4.0**（Zephyr 同梱版）
- ツールチェーン: `nrfutil sdk-manager` が導入する v3.4.0 用バンドル
- ボードターゲット: `xiao_ble/nrf52840`

## 環境構築（初回のみ）

```sh
# nrfutil 本体（~/.local/bin に配置済み）
nrfutil install sdk-manager
nrfutil sdk-manager install v3.4.0
```

## ビルド

`west build` は west ワークスペース（SDKディレクトリ）内で実行する
必要があるため、SDKディレクトリから `-d` でビルド先を指定して実行する。

```sh
cd /opt/nordic/ncs/v3.4.0
nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 -- \
  west build -b xiao_ble/nrf52840 \
    -d ~/Dev/btrouter/firmware/build ~/Dev/btrouter/firmware
```

成果物: `~/Dev/btrouter/firmware/build/firmware/zephyr/zephyr.uf2`

- 2回目以降は `-b xiao_ble/nrf52840` を省略できる。
- ボードが Sense バリアント（XIAO nRF52840 Sense）でも、IMU・マイクを
  使わない本ファームウェアはこのビルドのまま動作する
  （厳密なターゲット名は `xiao_ble/nrf52840/sense`）。
- `nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 --shell`
  で環境入りのシェルを開いてから `west build ...` してもよい。

## 書き込み（UF2）

XIAO nRF52840 は Adafruit UF2 ブートローダーを搭載しており、
デバッガ無しで書き込める。

### 通常の書き込み（ボタン操作不要）

btrouter 動作中は shell コマンドでブートローダーへ入れる:

```sh
# ポートに読み手を付けてから送る（読み手が居ないとコマンドが届かない）
(cat /dev/cu.usbmodem* > /tmp/serial.log &)
printf 'btrouter dfu\r\n' > /dev/cu.usbmodem*
# XIAO-SENSE がマウントされたら
cp build/firmware/zephyr/zephyr.uf2 /Volumes/XIAO-SENSE/
```

書き込み完了と同時に自動リブートする。ボンディング情報は
フラッシュ末尾の storage_partition にあり、書き込みでは消えない。

### 初回・ファーム無応答時

1. リセットボタン（USBコネクタ横の小さいボタン）を**素早く2回**押す。
2. `XIAO-SENSE` ドライブがマウントされたら UF2 をコピーする。

なお Arduino 系ファームで使える 1200bps タッチリセットは
Zephyr ファームでは動かない（未実装のため）。

## ログ確認（USB CDC ACM）

ファームウェア起動後、`/dev/tty.usbmodem*` として CDC ACM コンソールが
現れる（Zephyr shell 兼ログ出力）。

```sh
screen /dev/tty.usbmodem* 115200
# 終了は Ctrl-a k
```

起動直後のログはターミナル接続前に流れてしまうことがある。
その場合は接続後に Enter で shell プロンプト（`uart:~$`）を確認し、
`btrouter restart-input` で接続シーケンスをやり直せばログを追える。

### shell コマンド

```text
btrouter status          # 接続状態・選択スロット・キーマップの一覧
btrouter bonds           # 識別子ごとの実ボンドとスロット表の突き合わせ
btrouter select A|B|C    # 接続先スロットの切替（物理ボタン短押しと同じ）
btrouter repair A|B|C    # スロットの再ペアリング（物理ボタン3秒長押しと同じ）
btrouter passkey 123456  # ホストのペアリング用パスキーを送信
btrouter keymap on|off   # キーマップ変換の切替（永続化）
btrouter unpair-input    # 入力キーボードのボンドを削除して再探索
btrouter restart-input   # 入力キーボードとの接続をやり直す
btrouter testkeys on|off # Macへ3秒ごとに 'a' を送るテスト送信（M2検証用）
btrouter dfu             # UF2ブートローダーへリブート（書き込み用）
```

## ログ例

ペアリング〜受信:

```text
[00:00:00.123] <inf> btrouter: btrouter boot (milestone 1: input keyboard receive)
[00:00:00.456] <inf> input: [input] scanning (discovery, 10 s window)
[00:00:03.210] <inf> input: [input] keyboard discovered: DC:2C:26:xx:xx:xx (random) "HHKB-Hybrid" rssi=-52
[00:00:10.457] <inf> input: [input] single candidate DC:2C:26:xx:xx:xx (random) "HHKB-Hybrid", connecting
[00:00:11.010] <inf> input: [input] connected: DC:2C:26:xx:xx:xx (random)
[00:00:11.500] <inf> btrouter: [input] PASSKEY: type 835021 on the keyboard, then press Enter
[00:00:18.900] <inf> btrouter: [input] bonded
[00:00:18.950] <inf> input: [input] security established (level 4)
[00:00:19.400] <inf> input: [input] hid service discovered (reports: 3, protocol mode: report)
[00:00:19.600] <inf> input: [input] report subscribed (id=1 size=8)
```

キー押下（`a`）:

```text
<inf> input: [input] report raw
                     00 00 04 00 00 00 00 00
<inf> input: [input] key pressed:  a (0x04)
```

修飾キー（左Shift押下→解放）:

```text
<inf> input: [input] modifier pressed:  LShift
<inf> input: [input] modifier released: LShift
```

キー解放:

```text
<inf> input: [input] report raw
                     00 00 00 00 00 00 00 00
<inf> input: [input] key released: a (0x04)
```

## ビルドオプション

- `CONFIG_BTROUTER_LOG_REPORTS=n` : レポート毎のログを止める
  （遅延計測・ログ削減用）。
- `CONFIG_BTROUTER_SCAN_WINDOW_SECONDS` : 探索ウィンドウ秒数（既定10）。
