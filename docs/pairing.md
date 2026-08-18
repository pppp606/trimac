# Pairing

Two directions pair independently: the keyboard trimac listens to, and
the Macs trimac types on. They use different authentication methods for
reasons explained at the end.

## The input keyboard

### First pairing

1. Put the keyboard into pairing mode (whatever that is on your model -
   usually holding a channel button until it blinks fast).
2. Hold **all three buttons for 3 s**. trimac forgets the current
   keyboard and starts scanning.
3. trimac scans in 10 s windows:
   - exactly one candidate → connects and pairs automatically
   - several candidates → lists them on the console and connects to
     none, so take the others out of pairing mode and wait for the next
     window
4. Most keyboards pair without a passkey (Just Works). If yours insists
   on an authenticated pairing, a six digit code appears on the console:

```text
[input] ======================================
[input]   PASSKEY: 123456
[input]   type it on the keyboard + Enter
[input] ======================================
```

   Type it on the keyboard being paired and press Enter. If the log
   scrolled past it:

```text
trimac passkey
```

   The digits are consumed by the pairing protocol and never forwarded
   as keystrokes.
5. `[input] bonded` means done. The bond is stored in flash and the
   keyboard reconnects on its own after a reboot.

### Reconnecting

trimac arms a controller-side auto-connect against the bonded address,
so the keyboard is picked up the moment it advertises. Most keyboards
start advertising when you press a key.

A plain scan-then-connect approach does **not** work here: bonded
keyboards send very short reconnect advertising bursts, and by the time
a scan callback has stopped scanning and started an initiator the burst
is over, failing with `0x3e` (connection failed to establish).

### Forgetting the keyboard

Hold all three buttons for 3 s, or from the console:

```text
trimac unpair-input
```

Remove trimac from the keyboard's own pairing list too before pairing
again.

### Why Just Works here

Neither trimac nor the keyboard has a display, so of the BLE pairing
methods only **Just Works** can complete. Passkey Entry and Numeric
Comparison both assume one side can show six digits.

trimac therefore declares no IO capability and tries Just Works first.
If the peer refuses, it falls back to Passkey Entry and prints the code
on the USB console. That fallback is the only case where USB is
required, and since this project is built and flashed by hand, USB is
present then anyway - which is why no display (OLED and such) was added.

The Mac side is different: macOS requires authenticated pairing for HID
keyboards, so Just Works is not available there. That works out because
the Mac has a screen and can be the one showing the digits.

## The Macs

Each Mac gets its own slot (A/B/C) with its own BLE address, so their
pairing records never interfere. **Other slots stay connected while you
pair**, so pairing one Mac does not interrupt the others.

### Pairing a slot

1. Select the slot (button, or `trimac select A|B|C`).
2. On that Mac: System Settings → Bluetooth → connect to
   **`trimac slot X`** under "Other Devices".
3. The Mac shows a six digit passkey. **Type it on the input keyboard.**
   It is submitted automatically on the sixth digit - no Enter needed
   (pressing it does no harm). The digits are not forwarded to the Mac.
   - If the keyboard is unavailable: `trimac passkey 123456` from the
     console. **Never do both** - a double submission fails the pairing.
4. `slot X: bonded to ...` means done.
5. If macOS opens its keyboard setup assistant ("press the key next to
   Shift"), just follow it on the input keyboard. See
   [keyboard-compat.md](keyboard-compat.md).

### Only one slot is advertised at a time

Several identical entries in a host's device list make it impossible to
know which one to pick, so trimac advertises only what is needed:

| Slot state | Advertises |
|---|---|
| paired, connected | no |
| paired, disconnected | yes, so the host can reconnect |
| unpaired | no |
| offered for pairing | yes |

So "Other Devices" shows exactly the one slot you are pairing right now,
and the offer ends by itself once it bonds. On a fresh device with
nothing paired, the selected slot is offered automatically so the first
Mac can be paired out of the box.

### Re-pairing a slot

Hold that slot's button for 3 s, or:

```text
trimac repair A|B|C
```

This drops the slot's bond **and gives it a fresh BLE address**, so a
stale entry still sitting on the host cannot collide with the new
pairing. Other slots and the keyboard bond are untouched.

### When it will not pair

Hard-won notes from doing this many times:

- **Enter the passkey on one side only.** Typing on the keyboard while
  also sending `trimac passkey ...` submits twice and fails with
  `security failed`.
- **macOS times out its passkey prompt.** Typing slowly gets
  `security failed (err 9)`. Auto-submitting on the sixth digit exists
  for this reason.
- Digits show up as `passkey digit N/6`; `submitting passkey` right
  after 6/6 means it went out.
- **Clear both sides before retrying.** If the Mac forgot trimac but
  trimac still holds the bond (or the other way round), you get
  `security failed (err 4)` on repeat. Re-pair the slot to reset it.
- **Check reality with `trimac bonds`.** A `bonded` line in the log does
  not guarantee a bond survived; this command prints the actual bonds
  Zephyr holds next to the slot table.
- Old entries on the host can hide the new advertisement. If a Mac has
  ever paired with this XIAO under a different firmware - the address is
  fixed in the chip and does not change when you reflash - it may list
  it under that old name and not show it as a new device. Remove those
  entries.
