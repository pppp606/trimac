# btrouter

外部BLEキーボードと複数のMacの間に入り、キーボード入力を選択中のMacへ転送する
ハードウェアルーター。Seeed Studio XIAO nRF52840 上で動作する。

```text
外部BLEキーボード ──BLE HID──▶ XIAO nRF52840 ──BLE HID──▶ Mac A / B / C
```

- 設計と全体仕様: [docs/architecture.md](docs/architecture.md)
- ペアリング手順: [docs/pairing.md](docs/pairing.md)
- ショートカット一覧: [docs/shortcuts.md](docs/shortcuts.md)
- 物理ボタンでの切替（配線・方針変更の経緯）: [docs/buttons.md](docs/buttons.md)
- キーボード互換性の方針（将来作業）: [docs/keyboard-compat.md](docs/keyboard-compat.md)
- キーマップの将来案（Karabiner形式の取り込み）: [docs/keymap-future.md](docs/keymap-future.md)
- ビルド・書き込み・ログ確認: [firmware/README.md](firmware/README.md)

## 現在の進捗

| Milestone | 内容 | 状態 |
|---|---|---|
| 0 | 環境構築・ビルド・書き込み・ログ確認 | ✅ 実機確認済み |
| 1 | BLEキーボード入力受信とログ出力 | ✅ 実機確認済み |
| 2 | MacへのBLE HID送信 | ✅ 実機確認済み |
| 3 | 単一Macへの中継 | ✅ 実機確認済み |
| 4 | キーマップ | ✅ 変換を実機確認（下記注記あり） |
| 5 | 切替ショートカット検出 | ✅ 実機確認済み |
| — | 物理ボタン3個での切替（指示書外の追加） | ✅ 実機確認済み |
| 6 | 2台のMac切替 | ✅ 実機確認済み（切替 **3〜22ms**） |
| 7 | 3台対応 | ✅ Mac 3台の同時接続を実機確認 |
| 8 | 再ペアリング操作 | ✅ 物理ボタン3秒長押しで実装・実機確認 |

Milestone 8 の注記: 指示書は `Ctrl+Opt+Shift+数字` の2秒長押しを
指定していたが、操作が複雑すぎるため**物理ボタンの3秒長押し**に
変更した（同じボタンの短押しは切替）。押している間はコンソールに
残り秒数が出るので、切替のつもりの長押しに気づける。
シェルからは `btrouter repair A|B|C` でも実行できる。

**接続方式は同時接続を採用**。指示書の第一案（選択中の1台だけ接続）は
切替に0.5〜2.8秒かかり実用に耐えなかったため、指示書が示していた
条件に従って全ホスト同時接続へ変更した。切替は「どの接続に送るか」の
変更だけになり、実測3〜22msで完了する。
詳細は [docs/architecture.md](docs/architecture.md)。

この結果、**フォールバック構成（ESP32-C3の追加）は不要**。

Milestone 4 の注記: 変換自体は実機のログで確認済み
（`Option 0x04→0x08` / `Command 0x08→0x04` / `CapsLock 0x00→0x01`）。
ただし検証時のMacが修飾キーを入れ替える設定だったため、体感上は
二重変換で元に戻る。完了条件「Karabiner停止・修飾キー設定を初期状態
にしても期待どおり」は、Mac側設定を戻せるタイミングで最終確認する。
**キーマップは既定で無効**（`btrouter keymap on|off` で切替、設定は
永続化）。Mac側の修飾キー入れ替えを残したままだと二重変換になるため。
Mac側設定を外せる状態になったら有効化する。
実運用にはKarabiner形式の設定取り込みが必要という見通しがあり、
[docs/keymap-future.md](docs/keymap-future.md) に実例つきで記録した。

Milestone 2 時点で、**BLE Central（キーボード受信）と BLE Peripheral
（Macへ送信）の同時動作**が実機で確認できている（指示書が懸念していた
最大の技術リスクをクリア）。フォールバック構成（ESP32-C3追加）は不要。

## 使用バージョン

| コンポーネント | バージョン |
|---|---|
| nRF Connect SDK | v3.4.0 |
| Zephyr | NCS v3.4.0 同梱版 |
| ツールチェーン | nrfutil sdk-manager が導入する NCS v3.4.0 用バンドル |
| nrfutil | 8.2.0 |
| ボードターゲット | `xiao_ble/nrf52840` |

## 制約（PoC）

- 入力レポートは 8バイトBoot形式（modifiers, reserved, key×6）と
  7バイト形式（modifiers, key×6。Logitech MX Keys等の実機で確認）を
  Boot形式へ正規化して扱う。それ以外（NKROビットマップ等）は
  rawログのみでデコードしない。Report Map の解析は行っていない。
- 対象はキーボード入力のみ。マウス・Consumer Control・LED出力・
  バッテリー転送は扱わない。
- 接続先Macとの接続は選択中の1台のみ（Milestone 6以降で実装）。

## 実機検証で得た知見（MX Keys / 2026-07-30）

- **MX KeysはEasy-Switchチャンネルごとに別のBLE識別子**を持つ
  （例: `D4:D1:xx:xx:xx:77` と `...:7B` はチャンネル違い）。
  ペアリングし直すとボンド対象アドレスが変わる。
- **ボンド済みキーボードの再接続advertisingは超短時間バースト**。
  「スキャン→発見→接続開始」方式では2発目のadvを掴めず
  0x3e (CONN_FAIL_TO_ESTABLISH) で失敗する。対策として
  **accept list + `bt_conn_le_create_auto`**（コントローラ常駐の
  自動接続）を採用。保存済み全ボンドをaccept listへ登録する。
- ペアリングはPasskey Entry必須（MITM）。パスキーはUSBコンソールに
  表示され、30秒以内にキーボード側で打鍵する。
- GATT発見は `CONFIG_BT_GATT_DM_MAX_ATTRS` 既定値(35)では不足
  （MX KeysのHIDサービスは60属性超）。120へ拡大済み。
- 複数Input Report購読時はATTリクエストスロット既定値
  （`CONFIG_BT_ATT_TX_COUNT=3`）では不足。8へ拡大済み。

## 出力側（Mac）で判明した知見（2026-07-31）

- **macOSはBLE HIDキーボードに認証付き（MITM）ペアリングを要求する。**
  IO能力なし（Just Works）では `security failed (err 4)` で拒否される。
  対策として btrouter は**キーボードとして振る舞い**、macOSが表示する
  6桁パスキーを**実物のキーボードから打たせて**認証する
  （`auth_passkey_entry` → router がキー入力を捕捉 → `passkey_submit`）。
  入力した数字はMacへは転送されない。
- **CentralとPeripheralで別々のBLE識別子を使う。**
  id 0 = キーボード側、id 1 = Mac側。これにより
  `btrouter new-identity` でMac側の識別子だけを作り直せる
  （ホスト側に消せない古いペアリングが残ったときの脱出口）。
- **拡張アドバタイジング（`CONFIG_BT_EXT_ADV=y`）が必須。**
  レガシー広告はコントローラのランダムアドレスを1つしか持てず、
  Central側がスキャン/接続中は `bt_le_adv_start()` が `-EACCES` で
  失敗し続ける。
- **スキャンは `CONFIG_BT_SCAN_WITH_IDENTITY=y`**。既定のNRPAスキャンは
  同じくアドレススロットを奪い、広告開始を妨げる。
- macOSが暗号化確立後に再ペアリングを要求してくることがある。
  Zephyrは既存ボンドがあると拒否して切断されるため、
  `CONFIG_BT_SMP_APP_PAIRING_ACCEPT=y` + `pairing_accept` で受け入れる。
- キーボードはキーボード用以外のInput Report（Consumer Control等）も
  送ってくる。これを解析エラー扱いにして Release All を送ると
  実際の入力が打ち消されるため、単に無視する。
