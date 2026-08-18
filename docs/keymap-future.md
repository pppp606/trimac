# Keymap roadmap

What exists today is the fixed proof-of-concept map: Caps Lock ->
Left Control and Command <-> Option. Real use needs more, and this is
the plan.

## Take Karabiner-Elements configuration as-is

Rather than inventing a format, accept the **same JSON that
Karabiner-Elements complex modifications use**.

Why:

- existing configurations carry over unchanged (see the real example
  below)
- the notation is mature - mandatory vs. optional modifiers and so on
  are already worked out
- there are plenty of examples online, so users can look things up

Open questions for whoever implements it:

- **Where does the JSON get parsed?** Zephyr has `zephyr/data/json.h`,
  but Karabiner's nested structures are heavy for the device. Converting
  JSON to a compact binary table on the host and flashing that, leaving
  the firmware to do table lookups, is the realistic split.
- **How does the table get there?** USB CDC is enough during
  development. BLE or USB MSC later, if it matters.
- **Where is it stored?** settings/NVS, or a dedicated partition once
  rule counts grow.
- **How much of `from` is supported?** `mandatory` and `optional`
  combinations are needed. Whether to go as far as `optional: ["any"]`
  is a judgement call.
- **Multi-key `to`?** Reproducing a chord needs ordering and timing
  control on the way out.
- **What happens to the current fixed map?** Caps->Ctrl and Cmd<->Opt
  are `simple_modifications` in Karabiner terms; folding them into the
  same mechanism is the tidy answer.

## The configuration this needs to run

Emacs-style cursor movement, in daily use by this project's author.
These are key-to-key translations conditioned on modifiers, which the
Milestone 4 modifier-only map cannot express. Getting this to work is
the target.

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

Once this runs on trimac, the Macs no longer need Karabiner installed.
Equally: only then does removing the host-side configuration become a
sensible thing to do - which is why the fixed Command/Option swap ships
disabled by default.

Related: [keyboard-compat.md](keyboard-compat.md)
