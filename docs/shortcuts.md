# ショートカット一覧

すべて外部BLEキーボード上で入力する。検出はキーマップ変換**前**の
物理キー（HID上は Control + Alt）で行う。これらの組み合わせは
接続先Macへは送信されない。

## 接続先切替

検出と抑止は Milestone 5 で実装・実機確認済み。
実際のホスト切替は Milestone 6〜7 で実装する。

| ショートカット | 動作 |
|---|---|
| Control + Option + 1 | Mac A へ切替 |
| Control + Option + 2 | Mac B へ切替 |
| Control + Option + 3 | Mac C へ切替 |

数字は数字段・テンキーどちらでもよい。

- Control は左右どちらでも可、Option（HID: Alt）も左右どちらでも可。
- 成立時: 旧Macへ Release All → ショートカット全キーの解放を待つ →
  切断 → 新Mac接続 → 空レポート → 転送再開。
- 切替中に押された通常キーは破棄する（再送しない）。

## 再ペアリング（Milestone 8 で実装予定）

| ショートカット | 動作 |
|---|---|
| Control + Option + Shift + 1 を2秒長押し | Mac A スロットを再ペアリング |
| Control + Option + Shift + 2 を2秒長押し | Mac B スロットを再ペアリング |
| Control + Option + Shift + 3 を2秒長押し | Mac C スロットを再ペアリング |

## キーマップ（Milestone 4 で実装予定）

| 入力 | 出力 |
|---|---|
| Caps Lock | Left Control |
| Left Command | Left Option |
| Left Option | Left Command |
| Right Command | Right Option |
| Right Option | Right Command |
