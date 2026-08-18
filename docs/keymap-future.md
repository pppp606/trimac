# キーマップの将来案（未実装・メモ）

Milestone 4 で実装したのは PoC 範囲の固定マップのみ
（Caps Lock → Left Control、Command ⇄ Option）。
実運用では以下が必要になるという見通しを記録しておく。

## 案: Karabiner-Elements 形式の設定ファイルを読み込む

独自フォーマットを設計するのではなく、**Karabiner-Elements の
complex modifications と同じ JSON 形式**をそのまま受け付けられると
望ましい。

理由:

- 既存の設定資産をそのまま持ち込める（下記の実利用例）
- 記法が枯れており、修飾キーの mandatory / optional の扱いなど
  必要な表現力が既に整理されている
- Web上に大量の作例があり、ユーザーが調べて書ける

課題（実装時に検討すること）:

- **JSONパーサをファームに載せるか**: Zephyr には `zephyr/data/json.h`
  があるが、Karabinerの入れ子構造をそのまま扱うのは重い。
  ホスト側（PC）で JSON → コンパクトなバイナリ表へ変換し、
  それを書き込む方式が現実的。btrouter 側は表を引くだけにする。
- **設定の転送手段**: USB CDC（開発時）で十分。将来的に
  BLE経由やUSB MSCで置き換えるかは要検討。
- **保存先**: settings/NVS。ルール数が増えるなら専用パーティション。
- **`from` の表現力**: `mandatory` / `optional` の組み合わせ判定が
  必要。`optional: ["any"]` まで対応するかは要判断。
- **`to` が複数キーの場合**: 同時押しの再現には送信順序と
  タイミングの制御が要る。
- **PoC の固定マップとの関係**: Caps→Ctrl と Cmd⇄Opt も
  simple_modifications 相当として同じ仕組みに載せ替えるのが素直。

## 実利用例（このプロジェクトのユーザーが現在使っている設定）

Emacs風のカーソル移動。Control + 文字キーを別のキーへ変換する
「keyのkeyへの変換」であり、Milestone 4 の修飾キー変換だけでは
表現できない。実装時はこれが通ることを目標にする。

```json
{
    "description": "Emacs",
    "manipulators": [
        {
            "description": "control+Pで上カーソル",
            "from": {
                "key_code": "p",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "up_arrow" }],
            "type": "basic"
        },
        {
            "description": "control+Nで下カーソル",
            "from": {
                "key_code": "n",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "down_arrow" }],
            "type": "basic"
        },
        {
            "description": "control+Bで左カーソル",
            "from": {
                "key_code": "b",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "left_arrow" }],
            "type": "basic"
        },
        {
            "description": "control+Fで右カーソル",
            "from": {
                "key_code": "f",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "right_arrow" }],
            "type": "basic"
        },
        {
            "description": "control+Mでエンター",
            "from": {
                "key_code": "m",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "return_or_enter" }],
            "type": "basic"
        },
        {
            "description": "control+Hでバックスペース",
            "from": {
                "key_code": "h",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "delete_or_backspace" }],
            "type": "basic"
        },
        {
            "description": "control+MでEnter",
            "from": {
                "key_code": "m",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock"]
                }
            },
            "to": [{ "key_code": "return_or_enter" }],
            "type": "basic"
        },
        {
            "description": "control+Hでdelete/backspace",
            "from": {
                "key_code": "h",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock"]
                }
            },
            "to": [{ "key_code": "delete_or_backspace" }],
            "type": "basic"
        },
        {
            "description": "⌘+Ctrl+Mで⌘+Ctrl+Enter",
            "from": {
                "key_code": "m",
                "modifiers": {
                    "mandatory": ["control", "command"],
                    "optional": ["caps_lock"]
                }
            },
            "to": [
                {
                    "key_code": "return_or_enter",
                    "modifiers": ["command"]
                }
            ],
            "type": "basic"
        },
        {
            "description": "control+shift+MでShift+Enter",
            "from": {
                "key_code": "m",
                "modifiers": {
                    "mandatory": ["control", "shift"],
                    "optional": ["caps_lock"]
                }
            },
            "to": [
                {
                    "key_code": "return_or_enter",
                    "modifiers": ["shift"]
                }
            ],
            "type": "basic"
        },
        {
            "description": "control+Oでスペース",
            "from": {
                "key_code": "o",
                "modifiers": {
                    "mandatory": ["control"],
                    "optional": ["caps_lock", "shift", "option"]
                }
            },
            "to": [{ "key_code": "spacebar" }],
            "type": "basic"
        }
    ]
}
```

この設定が btrouter 側で動けば、接続先Macに Karabiner を入れる必要が
なくなる。逆に言えば、ここまで到達して初めて「Mac側の設定を全部やめる」
判断ができる。Milestone 4 の固定マップ（Cmd⇄Opt）を既定で無効に
しているのも、Mac側設定をまだ外せない現状に合わせたもの。

関連: [keyboard-compat.md](keyboard-compat.md)
