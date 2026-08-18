# trimac firmware

Zephyr / nRF Connect SDK application for the XIAO nRF52840.

## Versions

- nRF Connect SDK **v3.4.0** (with its bundled Zephyr)
- Toolchain: the v3.4.0 bundle installed by `nrfutil sdk-manager`
- Board target: `xiao_ble/nrf52840`

## Toolchain setup (once)

```sh
nrfutil install sdk-manager
nrfutil sdk-manager install v3.4.0
```

This downloads several GB (toolchain plus SDK) and takes a while on a
slow connection.

## Build

`west build` has to run inside the west workspace, so invoke it from the
SDK directory and point `-d` at this tree:

```sh
cd /opt/nordic/ncs/v3.4.0
nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 -- \
  west build -b xiao_ble/nrf52840 \
    -d ~/Dev/trimac/firmware/build ~/Dev/trimac/firmware
```

Output: `~/Dev/trimac/firmware/build/firmware/zephyr/zephyr.uf2`

- `-b xiao_ble/nrf52840` can be omitted on rebuilds
- Sense boards run this same build - the IMU and microphone are unused
- `nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 --shell`
  opens a shell with the environment set up, if you prefer
- add `-p` for a pristine build; needed when devicetree overlays change

## Flash (UF2)

The XIAO ships with the Adafruit UF2 bootloader, so no debugger is
needed.

### While trimac is running

```sh
# attach a reader first - without one the command never reaches the port
(cat /dev/cu.usbmodem* > /tmp/serial.log &)
printf 'trimac dfu\r\n' > /dev/cu.usbmodem*
# once XIAO-SENSE mounts
cp build/firmware/zephyr/zephyr.uf2 /Volumes/XIAO-SENSE/
```

The board reboots into the new firmware as soon as the copy finishes.
Bonds live in the storage partition and survive flashing.

### First time, or if the firmware is unresponsive

1. Double-tap the reset button next to the USB connector.
2. Copy the `.uf2` onto the `XIAO-SENSE` drive that appears.

The 1200 bps touch reset that Arduino firmware supports does **not**
work here - Zephyr does not implement it.

## Console (USB CDC ACM)

The board appears as `/dev/cu.usbmodem*` and carries both the log and a
Zephyr shell.

```sh
screen /dev/cu.usbmodem* 115200
# quit with Ctrl-a k
```

Boot messages scroll past before a terminal can attach. Press Enter for
the `uart:~$` prompt and use `trimac status` to see where things stand.

### Commands

```text
trimac status            # link state, selected slot, keymap
trimac bonds             # bonds per identity next to the slot table
trimac select A|B|C      # switch host (same as a button press)
trimac repair A|B|C      # re-pair one slot (same as a 3 s hold)
trimac passkey           # show the keyboard pairing passkey
trimac passkey 123456    # submit a host's passkey
trimac keymap on|off     # keymap translation (persisted)
trimac unpair-input      # forget the keyboard and rescan
trimac restart-input     # re-establish the keyboard link
trimac leds ...          # LED wiring helpers, see docs/buttons.md
trimac dfu               # reboot into the UF2 bootloader
```

## Build options

- `CONFIG_TRIMAC_LOG_REPORTS=y` logs every input report (raw bytes plus
  decoded press/release). Off by default - it is far too noisy for
  normal use and adds latency.
- `CONFIG_TRIMAC_SCAN_WINDOW_SECONDS` sets the keyboard discovery window
  (default 10).

## Log examples

Keyboard pairing and connection:

```text
<inf> trimac: trimac boot
<inf> input: [input] scanning (discovery, 10 s window)
<inf> input: [input] keyboard discovered: D4:D1:.. "MX Keys M" rssi=-52
<inf> input: [input] single candidate .., connecting
<inf> input: [input] security established (level 2)
<inf> input: [input] hid service discovered (reports: 6, protocol mode: report)
<inf> input: [input] report subscribed (id=1 size=0)
```

Switching hosts:

```text
<inf> buttons: [button] host B selected
<inf> trimac: [router] switching A -> B
<inf> trimac: [router] switch completed in 18 ms (link was already up)
```
