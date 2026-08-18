# キーボード互換性の方針（将来作業メモ）

Milestone 8（ルーター機能完成）後に着手する想定。2026-07-30〜31 の
Milestone 1 実機検証での議論を記録する。

## 背景

BLEキーボードの入力レポート形式は機種ごとに異なる。各機種は
Report Map（レポート記述子）で自分の形式を自己申告し、macOS等の
汎用OSはこれを完全に構文解析することで任意のキーボードに対応している。

現PoCは Report Map を解析せず、実測した2形式のみ対応している:

| 形式 | 対応状況 |
|---|---|
| 8バイト Boot形式（modifiers, reserved, key×6） | ✅ `normalize_report()` |
| 7バイト（modifiers, key×6。MX Keys実測） | ✅ 同上 |
| NKROビットマップ等 | ❌ rawログのみ |

機種差の吸収は `input_keyboard.c` の `normalize_report()` 1箇所に
閉じており、下流（router/keymap/出力側）は内部表現 KeyboardState
のみに依存する。新形式対応時もこの構造を維持すること。

## 対応方針（適用順のフォールバック）

```text
1. 既知の形式（8/7バイト） → 現状の normalize_report() のまま
2. Report Map解析に成功    → 方針B: 対応表で抽出
3. 解析不能・未知の形式    → 方針A: Boot Protocolへ強制切替
4. それも不可              → rawログを出して非対応と報告
```

### 方針A: Boot Protocol強制（安い保険・半日仕事）

HOGPのProtocol Mode書き込みで、キーボードを固定8バイトBoot形式に
切り替えさせる。`bt_hogp_pm_write()` を接続確立後に呼ぶだけ。

- 長所: 実装数行。Boot対応機なら機種差が完全に消える
- 短所: Boot Report特性を持たない機種には効かない。
  Consumerレポート（音量キー等）が失われる（現スコープでは対象外）

### 方針B: Report Map簡易パーサー（本命・数日仕事）

接続時に `bt_hogp_map_read()`（API調査済み）でReport Mapを読み、
キーボード関連フィールドだけを解析してレポートIDごとの抽出表を作る。

```c
struct report_plan {
    uint8_t report_id;
    uint16_t modifier_bit_offset;   /* 修飾キー8ビットの位置 */
    enum { KEYS_ARRAY, KEYS_BITMAP } key_type;
    uint16_t key_bit_offset;
    uint8_t  key_count;             /* ARRAY: キーコード個数 */
    uint8_t  usage_min;             /* BITMAP: bit0のUsage ID */
};
```

- 解析対象: Usage Page / Usage範囲 / Report ID / Report Size /
  Report Count / Input属性（配列型 or ビットマップ型）のみ。
  マウス・Consumer・ベンダーページは読み飛ばす
- 実行時は通知ごとに対応表で機械的に抽出 → KeyboardState へ正規化
- NKROビットマップは「立っているビット位置 + usage_min」で復元
- パーサーは純粋関数として実装し、実機のReport Mapダンプを使って
  ホスト上（native_sim等）でユニットテストする。機種対応の拡大は
  ダンプ収集だけで可能

## 関連知識（実機検証で確認した事実）

### パスキー入力はHIDとして届かない

ペアリング時にキーボードで打つ6桁は、キーボード内部のSMP
（ペアリングプロトコル）に直接消費され、HIDレポートとしては
送信されない（盗聴対策）。したがって「ペアリング中の打鍵から
レポート形式を推定する」ことは原理的に不可能。
そもそもInput Report購読は暗号化確立後にしか行えない。

### 「実データからの形式推定」の限界

レポート長は購読後すぐ分かる（現状の8/7バイト判定はこれ）が、
中身のビットの意味はデータだけからは確定できない。確実にやるには
「特定キーを押させて観察する」キャリブレーションが必要になり
UXが悪い。Report Mapを読めば推定自体が不要（正解表がある）。

### macOSのキーボード設定アシスタント

Macがキーボードとペアリングすると「Shiftの隣のキーを押して
ください」という配列判定アシスタントが出ることがある。これは
レポート形式ではなく**物理配列（ANSI/ISO/JIS）の判定**で、届いた
Usage ID（ISO: 0x64、JIS: 0x87等）で分類している。
（＝キャリブレーション方式を配列判定に限定して使っている例）

btrouterへの影響:

- 入力側: 配列の違いは転送に影響しない（Usage IDをそのまま転送し、
  解釈はMac側の仕事）
- 出力側: MacがbtrouterとペアリングするとこのアシスタントがMac側に
  表示されるはず。**Milestone 2（固定`a`送信のみ）の段階では指示
  どおりに押せないのでキャンセルしてよい**（後からシステム設定→
  キーボードで変更可能）。Milestone 3以降は入力キーボードを打てば
  完了できる
- Macから見えるのは btrouter という1台のキーボードだけなので、
  配列判定は1回きり。裏の物理キーボードを差し替えてもMac側設定は
  維持される（ルーター構成の利点）
