# アーキテクチャ

## 全体構成

```text
外部BLEキーボード
        │ BLE HID (HOGP)
        ▼
XIAO nRF52840
  ├─ input_keyboard : BLE Central / HID over GATT Client
  ├─ router         : 入力状態管理・切替ショートカット検出・状態機械
  ├─ keymap         : キー・修飾キー変換
  ├─ host_slots     : Mac A/B/C スロット管理
  ├─ settings       : 永続化
  └─ output_keyboard: BLE Peripheral / HID over GATT Server
        │ BLE HID (HOGP)
        ▼
 Mac A / Mac B / Mac C（選択中の1台のみ接続）
```

nRF52840 は BLE Central（キーボード側）と BLE Peripheral（Mac側）を
同時に持つ。SoftDevice Controller はマルチロールをサポートしており、
`CONFIG_BT_CENTRAL=y` と `CONFIG_BT_PERIPHERAL=y` の併用で実現する。
**Milestone 2 で実機確認済み**（キーボード接続を維持したまま Mac と
ペアリング・HID送信ができる）。

ロールごとの接続の振り分けは、接続コールバック内で
`bt_conn_get_info()` の `role` を見て行う。`input_keyboard` は
`BT_CONN_ROLE_CENTRAL` のみ、`output_keyboard` は
`BT_CONN_ROLE_PERIPHERAL` のみを処理する。ペアリング方式も
ロールで異なるため（キーボード側はPasskey Entry、Mac側はJust Works）、
キーボード向けの認証コールバックは `bt_conn_auth_cb_overlay()` で
該当接続にだけ適用する。

## モジュール責務

| モジュール | 責務 | 実装状況 |
|---|---|---|
| `input_keyboard` | キーボードの探索・接続・ボンディング・HOGP subscribe・再接続 | Milestone 1 で実装済み |
| `output_keyboard` | Mac への Advertising・HID送信・Release All | Milestone 2 で実装済み |
| `router` | 入力状態・切替検出・抑止・状態機械 | 状態管理と転送は実装済み（切替はM5〜） |
| `keymap` | Caps→Ctrl、Cmd⇄Opt 変換 | Milestone 4 で実装済み |
| `host_slots` | スロット管理・スロット別ボンディング | 未実装（M6〜） |
| `settings` | 選択スロット等の永続化 | 未実装（M6〜） |

## Milestone 1 の処理フロー

```text
起動
 ├─ bt_enable + settings_load（ボンディング情報の復元）
 ├─ ボンド有り → 該当アドレスをフィルタして再接続スキャン
 └─ ボンド無し → HIDS UUID / keyboard appearance でスキャン
                  10秒ウィンドウで候補収集
                  候補1台 → 接続・ペアリング
                  候補複数 → ログ表示のみ、再スキャン
接続後
 ├─ bt_conn_set_security(L2) → 必要ならペアリング
 │    パスキー要求時は USBコンソールへ 6桁を表示
 ├─ bt_gatt_dm で HID サービス発見
 ├─ bt_hogp_handle_assign → ready で全 Input Report へ subscribe
 └─ 通知受信 → raw hex + 押下/解放の差分をログ出力
切断
 └─ 1秒後に再接続スキャンへ戻る
```

## 使用ライブラリ（nRF Connect SDK）

- `bt_scan`（`CONFIG_BT_SCAN`）: フィルタ付きスキャン。UUID / appearance /
  アドレスフィルタと connect_if_match を使用。
- `bt_gatt_dm`（`CONFIG_BT_GATT_DM`）: GATTサービスディスカバリ。
- `bt_hogp`（`CONFIG_BT_HOGP`）: HID over GATT クライアント。
  Report Map の読み出し、Input/Output/Feature レポートの列挙、
  通知 subscribe、Boot/Report Protocol Mode の取得・切替を提供する。
- `settings` + `CONFIG_BT_SETTINGS`: ボンディング情報のフラッシュ永続化
  （NVS、`storage_partition`）。

## 複数Mac対応の設計（Milestone 6 で実装済み）

Milestone 3 までの実機検証で判明した制約を踏まえ、以下の方針で
実装した。Milestone 6 で 2台の実機切替まで確認済み。

### 接続方式: 全ホストと同時接続する

指示書は「選択中のMacだけと接続し、非選択Macは切断」を第一案とし、
「再接続時間が実用上遅すぎる場合に限り同時接続を検討」としていた。
実測の結果、**同時接続方式を採用した**。

| 方式 | 切替所要時間（実測） |
|---|---|
| 切断→再接続（第一案） | 527 / 603 / 1207 / 2179 / 2775 ms |
| **同時接続（採用）** | **3 / 22 ms** |

切断→再接続方式の所要時間はほぼ全てホスト側の待ち時間だった。
btrouter側の処理（切断→広告セット再構築→広告開始）は0.25秒で
終わっており、残りはmacOSが広告を受信して接続してくるまでの遅延。
macOSのBLEスキャンは間欠動作なので、ここは短縮できない。

同時接続では切替が「どの接続へレポートを送るか」の変更だけになり、
ホスト側の応答を待つ必要がなくなる。

実装:

- スロットごとに広告セット（`bt_le_ext_adv`）と接続を持ち、全て同時に動かす
- `CONFIG_BT_EXT_ADV_MAX_ADV_SET=3`
- `CONFIG_BT_CTLR_SDC_PERIPHERAL_COUNT=3`
  （Central併用時の既定値は1なので明示指定が必要）
- `CONFIG_BT_HIDS_MAX_CLIENT_COUNT=3`
- 接続は キーボード1 + Mac3 = 最大4（`CONFIG_BT_MAX_CONN=4`）

この結果、**フォールバック構成（ESP32-C3の追加）は不要**と判断できる。

注意: `bt_hids` の購読通知コールバックは接続を識別できないため、
スロットごとの購読状態は追跡していない。送信可否は接続の暗号化状態で
判定し、購読前の送信はライブラリ側でエラーになるに任せている。

初回のみホスト側が古い状態を整理するためのリトライ
（`security failed (err 9)` → 再接続）が入るが、一度整理されれば
0.5秒台で安定する。指示書が同時接続方式への切り替え条件としていた
「再接続時間が実用上遅すぎる場合」には該当しないため、
**単一接続方式のまま**とする。

### スロットごとに別のBLE識別子を持たせる

```text
identity 0 : 入力側（キーボードへの Central 接続）
identity 1 : Mac A
identity 2 : Mac B
identity 3 : Mac C
```

`CONFIG_BT_ID_MAX=4` とし、`bt_id_create()` でスロット分の識別子を
生成する。広告は拡張アドバタイジング（`CONFIG_BT_EXT_ADV=y`）の
広告セットを識別子ごとに作って切り替える。

**理由**: 3台のMacが「同じアドレスの同じデバイス」と交互に接続する
構成は、macOS側のペアリング情報と実際の状態が食い違いやすく、
Milestone 3 でそれに起因する接続不能・登録解除不能に繰り返し
遭遇した。識別子を分ければ各Macから見て独立したキーボードになり、
1台のトラブルが他へ波及しない。スロット単位の再ペアリング
（`bt_id_reset`）も自然に実装できる。

### ペアリング手順（各スロット1回だけ必要）

macOSはHIDキーボードに認証付きペアリングを要求するため、
6桁パスキーの打鍵が必須（[pairing.md](pairing.md) 参照）。
Milestone 8 のペアリングショートカットは以下の流れになる。

```text
Ctrl + Opt + Shift + 2 を2秒長押し
        ↓
スロットBを再ペアリングモードへ
（bt_id_reset でスロットBの識別子を再生成し、そのIDで advertising）
        ↓
Mac B のBluetooth設定から btrouter に接続
        ↓
Mac B が6桁パスキーを表示
        ↓
入力側キーボードで打鍵 + Enter（router が捕捉、Macへは転送しない）
        ↓
スロットBのボンド確立・永続化
```

ペアリング中も入力側キーボードとの接続は維持する（パスキー入力に
必要なため）。他スロットのボンドと入力側キーボードのボンドは
一切触らない。

### 接続方式

指示書どおり、まずは選択中の1台だけと接続する方式で実装する。
切替所要時間を実測し、実用上遅すぎる場合に限り同時接続維持を
検討する。

## 今後の設計メモ

- 切替ショートカット検出はキーマップ変換前の生レポートで行う
  （Cmd⇄Opt 交換の影響を受けないため）。
- 切替時は旧Macへ Release All → 全キー解放待ち → 切断 → 新Mac接続 →
  空レポート送信 → 転送再開、の順（詳細はリポジトリ直下の指示書参照）。
