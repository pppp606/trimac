# trimac

One BLE keyboard, three Macs, no reconnect wait.

trimac sits between an external Bluetooth keyboard and up to three Macs
and forwards your typing to whichever one you pick. All three hosts stay
connected at the same time, so switching is a change of destination
rather than a reconnect: **measured at 7-22 ms**.

```text
BLE keyboard ──BLE HID──▶ XIAO nRF52840 ──BLE HID──┬─▶ Mac A
                          + 3 buttons              ├─▶ Mac B
                          + 6 status LEDs          └─▶ Mac C
```

## What it does

- **Instant switching** between three Macs, by button or by keyboard
  shortcut (`Control + Option + 1/2/3`)
- **Status lights**: a green LED shows which Mac is selected; it blinks
  while a slot is waiting to be paired
- **Per-slot pairing**: each Mac sees its own separate keyboard, so one
  host's stale pairing entry can never disturb the others
- **Re-pair from the device**: hold a button for 3 s to give that slot a
  fresh identity - no need to dig through the host's Bluetooth settings
  first
- **Keymap on the router** (CapsLock -> Control, Command <-> Option), so
  the same layout follows you to every Mac without configuring each one.
  Off by default; see [notes below](#keymap)
- Nothing to install on the Macs: trimac is an ordinary BLE keyboard to
  them

## Hardware

| Part | Qty | Notes |
|---|---|---|
| Seeed Studio XIAO nRF52840 | 1 | the Sense variant works too |
| Tactile switch | 3 | host select |
| 3 mm LED, green | 3 | selected slot |
| 3 mm LED, blue | 3 | attention (see roadmap) |
| 330 Ω resistor | 3 | for the green LEDs |
| 150 Ω resistor | 3 | for the blue LEDs |
| Breadboard and jumper wires | - | |

### Wiring

| Slot | Button | Green LED | Blue LED |
|---|---|---|---|
| A | D0 | D3 | D7 |
| B | D1 | D4 | D8 |
| C | D2 | D5 | D9 |

Buttons connect between the pin and GND (internal pull-ups, no resistor
needed). Each LED goes pin → resistor → LED anode, cathode → GND. The
full connection list is in [hardware/trimac.net](hardware/trimac.net).

**Do not use D6.** The board maps it to UART TX, which idles high and
will keep an LED lit no matter what the firmware writes. trimac disables
`uart0` in `app.overlay` so D6/D7 are free, but D6 is left unused. Full
story in [docs/buttons.md](docs/buttons.md).

## Build and flash

Requires nRF Connect SDK v3.4.0. See
[firmware/README.md](firmware/README.md) for the toolchain setup.

```sh
cd /opt/nordic/ncs/v3.4.0
nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 -- \
  west build -b xiao_ble/nrf52840 -d ~/Dev/trimac/firmware/build ~/Dev/trimac/firmware
```

Flash by copying `firmware/build/firmware/zephyr/zephyr.uf2` onto the
UF2 drive that appears after a double-tap of the reset button. Once
trimac is running, `trimac dfu` on the console reboots into the
bootloader so no button press is needed.

## Using it

| Action | Result |
|---|---|
| Short press a button | switch to that Mac |
| `Control + Option + 1/2/3` | same, from the keyboard |
| Hold one button 3 s | re-pair that slot |
| Hold all three 3 s | pair a new input keyboard |

Console commands over USB (`screen /dev/cu.usbmodem* 115200`):

```text
trimac status            # links, selected slot, keymap
trimac bonds             # bonds per identity vs. the slot table
trimac select A|B|C      # switch host
trimac repair A|B|C      # re-pair one slot
trimac keymap on|off     # keymap translation (persisted)
trimac leds ...          # LED wiring helpers
trimac dfu               # reboot into the UF2 bootloader
```

Pairing walkthroughs are in [docs/pairing.md](docs/pairing.md).

## Documentation

- [Architecture](docs/architecture.md) - module layout, why all hosts
  stay connected, measured switch times
- [Pairing](docs/pairing.md) - step by step, plus the failure modes worth
  knowing about
- [Buttons and LEDs](docs/buttons.md) - wiring, pin traps, behaviour
- [Shortcuts](docs/shortcuts.md)
- [Wiring netlist](hardware/trimac.net) - every connection, with values
- [Keyboard compatibility](docs/keyboard-compat.md) - report formats and
  what a future Report Map parser would need
- [Keymap roadmap](docs/keymap-future.md) - taking Karabiner-Elements
  configuration files

## Status

Everything above runs on hardware. Verified with a Logitech MX Keys and
three Macs.

Known gaps:

- <a id="keymap"></a>**Keymap is off by default.** If a host already
  swaps Command/Option, translating here too cancels out. Turn it on once
  the host-side remapping is gone. Only the fixed PoC map exists so far;
  real use wants Karabiner-style rules
  ([docs/keymap-future.md](docs/keymap-future.md))
- **Blue LEDs are wired but idle.** They are meant to show which Mac has
  an agent waiting for you - see the roadmap
- Input reports are handled as 8-byte boot format or the 7-byte variant
  real keyboards send. NKRO bitmap reports are logged but not decoded
- Keyboard input only: no mouse, consumer control, LED output or battery
  forwarding

## Roadmap

**Attention lights.** Bridge
[agent-beacon](https://github.com/pppp606/agent-beacon)'s attention
protocol into the existing HID links, so a Mac whose Claude Code session
is waiting for a human lights its blue LED. Glance at the lights, press
that button, answer. Because each host already owns a slot, the colour
bits agent-beacon uses to tell hosts apart are unnecessary here.

## Versions

| Component | Version |
|---|---|
| nRF Connect SDK | v3.4.0 |
| Zephyr | bundled with NCS v3.4.0 |
| nrfutil | 8.2.0 |
| Board target | `xiao_ble/nrf52840` |

## License

MIT
