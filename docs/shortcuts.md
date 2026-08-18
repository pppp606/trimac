# Keyboard shortcuts

Typed on the input keyboard. Matching happens on the **untranslated**
report, so the physical keys are what count regardless of the keymap -
otherwise swapping Command and Option would move the shortcut too. What
macOS calls Option is Alt on the wire.

None of these key combinations reach the Macs.

## Switching hosts

| Shortcut | Result |
|---|---|
| Control + Option + 1 | switch to Mac A |
| Control + Option + 2 | switch to Mac B |
| Control + Option + 3 | switch to Mac C |

Either Control and either Option works, and the digit can come from the
number row or the keypad.

On a match:

1. release all keys on the current host
2. forwarding stops until every shortcut key is released, so nothing
   leaks into either host
3. reports are pointed at the new slot, starting with an empty report

Keys pressed during the switch are discarded rather than replayed.

## Re-pairing

Done with the physical buttons rather than a shortcut - hold a slot's
button for 3 s. The four-key chord the original design called for was
more awkward than useful. See [buttons.md](buttons.md).

## Keymap

Off by default; enable with `trimac keymap on`.

| Pressed | Sent |
|---|---|
| Caps Lock | Left Control |
| Left Command | Left Option |
| Left Option | Left Command |
| Right Command | Right Option |
| Right Option | Right Command |

Leave it off while a host still swaps Command and Option itself,
otherwise the two translations cancel out. See
[keymap-future.md](keymap-future.md) for where this is headed.
