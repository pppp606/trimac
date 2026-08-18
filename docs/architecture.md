# Architecture

```text
BLE keyboard
        │ BLE HID (HOGP)
        ▼
XIAO nRF52840
  ├─ input_keyboard  : BLE Central / HID over GATT client
  ├─ router          : keyboard state, switch detection, forwarding
  ├─ keymap          : key and modifier translation
  ├─ host_slots      : the Mac A/B/C table and their BLE identities
  ├─ buttons / leds  : physical controls and status lights
  └─ output_keyboard : BLE Peripheral / HID over GATT server
        │ BLE HID (HOGP)  - all three links live at once
        ▼
 Mac A        Mac B        Mac C
```

The nRF52840 is a Central toward the keyboard and a Peripheral toward
every Mac at the same time. The SoftDevice Controller supports this
multirole; `CONFIG_BT_CENTRAL=y` and `CONFIG_BT_PERIPHERAL=y` are both
set. Four concurrent links (one keyboard, three hosts) run in practice.

Connections are routed to the right module by role: the callbacks check
`bt_conn_get_info()` and `input_keyboard` handles only
`BT_CONN_ROLE_CENTRAL`, `output_keyboard` only
`BT_CONN_ROLE_PERIPHERAL`. Pairing differs per role too - Just Works
toward the keyboard, Passkey Entry toward the Macs - so authentication
callbacks are applied per connection with `bt_conn_auth_cb_overlay()`.

## Modules

| Module | Responsibility |
|---|---|
| `input_keyboard` | discovery, bonding, HOGP subscribe, auto-reconnect |
| `output_keyboard` | one advertising set and HID link per slot, report sending |
| `router` | keyboard state, switch shortcut detection and suppression, passkey capture |
| `keymap` | CapsLock -> Control, Command <-> Option |
| `host_slots` | slot table, per-slot BLE identity, persistence |
| `buttons` | short press / long press / all-buttons gestures |
| `leds` | selected-slot and pairing indication |

## All hosts stay connected

The original plan was to keep only the selected Mac connected and drop
the others, reconnecting on each switch. Measurements killed that idea.

| Approach | Switch time (measured) |
|---|---|
| Disconnect and reconnect | 527 / 603 / 1207 / 2179 / 2775 ms |
| **All hosts connected** | **3 / 7 / 8 / 13 / 14 / 22 ms** |

Almost all of the reconnect cost was the host: trimac finished its own
work (disconnect, rebuild the advertising set, start advertising) in
about 250 ms, and the rest was macOS noticing the advertisement and
connecting. macOS scans on a duty cycle, so that delay cannot be tuned
away from this side.

Keeping every link up turns a switch into "which connection do reports
go to", with nothing to wait for.

What that needs:

- one `bt_le_ext_adv` advertising set and one connection per slot
- `CONFIG_BT_EXT_ADV_MAX_ADV_SET=3`
- `CONFIG_BT_CTLR_SDC_PERIPHERAL_COUNT=3` - the controller defaults to a
  single peripheral link when the central role is also built in
- `CONFIG_BT_HIDS_MAX_CLIENT_COUNT=3`
- `CONFIG_BT_MAX_CONN=4` (three hosts plus the keyboard)

This also settles the fallback question: a second chip (the ESP32-C3
idea) is not needed.

Caveat: `bt_hids` does not tell its subscription callback which
connection subscribed, so per-slot subscription state is not tracked.
Readiness is decided from the link's encryption state, and a send before
the host has subscribed is left to fail in the library.

## One BLE identity per slot

```text
identity 0 : central side (the keyboard)
identity 1 : Mac A
identity 2 : Mac B
identity 3 : Mac C
```

`CONFIG_BT_ID_MAX=4`, with `bt_id_create()` filling in the slot
identities at startup.

Sharing a single address across three Macs was tried first and caused
repeated trouble: a host would hold a pairing entry that no longer
matched, refuse to connect, and refuse to be deleted from its own
Bluetooth UI. Separate identities make trimac look like three
independent keyboards, so one host's confusion cannot spread. It also
makes per-slot re-pairing a local operation - `bt_id_reset()` on that
identity alone, leaving the other slots and the keyboard bond untouched.

## Advertising policy

Only what is needed is on air, so a host's device list never shows
several identical entries:

| Slot state | Advertises |
|---|---|
| paired, connected | no |
| paired, disconnected | yes, so the host can reconnect |
| unpaired | no |
| offered for pairing | yes |

Exactly one slot can be offered for pairing at a time; the offer is
withdrawn automatically once that slot bonds.

## Switch sequence

Detection runs on the **untranslated** report. The keymap swaps Command
and Option, so matching after translation would make the physical
shortcut depend on the keymap.

```text
Control + Option + 2  (or a press of button B)
        ↓
release all keys on the current host
        ↓
suppress forwarding until every shortcut key is released
        ↓
point reports at slot B, send an empty report first
```

Keys held down during a switch are discarded rather than replayed.

## nRF Connect SDK libraries used

- `bt_scan` - filtered scanning by UUID, appearance and address
- `bt_gatt_dm` - GATT service discovery
- `bt_hogp` - HID over GATT client: report map, report enumeration,
  notification subscribe, protocol mode
- `bt_hids` - HID over GATT server toward the hosts
- `settings` with `CONFIG_BT_SETTINGS` - bonds and the slot table in NVS
