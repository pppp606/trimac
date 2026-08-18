# Buttons and status LEDs

Three buttons pick the host, and two LEDs above each button show what is
going on.

Buttons were not in the original plan - the keyboard shortcut was meant
to be the only way to switch. They earned their place after using the
thing: **the shortcut needs the keyboard link to be up**, which is
exactly what is missing when something has gone wrong, and pairing work
means looking at the host's screen rather than the keyboard anyway. Both
inputs go through the same `router_select_slot()` path, so they behave
identically.

## Wiring

| Slot | Button | nRF pin | Green LED | Blue LED |
|---|---|---|---|---|
| A | D0 | P0.02 | D3 | D7 |
| B | D1 | P0.03 | D4 | D8 |
| C | D2 | P0.28 | D5 | D9 |

Buttons go between the pin and GND; internal pull-ups mean no resistor
is needed. LEDs go pin → resistor → anode (long leg), cathode → GND;
330 Ω for green, 150 Ω for blue at 3.3 V.

```text
XIAO                 buttons
────                 ───────
D0  ─────────────────  SW1 ──┐
D1  ─────────────────  SW2 ──┤
D2  ─────────────────  SW3 ──┤
GND ─────────────────────────┘
```

The full connection list, including resistors, is in
[hardware/trimac.net](../hardware/trimac.net).

To move a pin, edit the `<&xiao_d N ...>` numbers in
`firmware/app.overlay`.

### D6 is unusable - and why that took an hour to find

The board's pinctrl assigns **P1.11 (D6) to UART TX**. While the UART is
enabled the peripheral owns the pin, and since UART TX idles high, an
LED wired there **cannot be turned off**: writing `0` from GPIO code is
immediately overridden. The giveaway was `gpio get` returning `1`
straight after `gpio set ... 0`.

trimac's console is USB CDC, so the UART is dead weight. `app.overlay`
releases it:

```dts
&uart0 {
	status = "disabled";
};
```

That frees both D6 and D7. D7 is used for a blue LED; D6 is left alone.

Other pins the board reserves:

| Pin | Reserved for | Usable? |
|---|---|---|
| D4 / D5 | I2C SDA/SCL | yes, i2c is disabled |
| D6 / D7 | UART TX/RX | only after disabling `uart0` |
| D8 / D9 / D10 | SPI SCK/MISO/MOSI | yes, spi is disabled |

Check `xiao_ble-pinctrl.dtsi` before claiming a new pin. When a GPIO
write seems to have no effect, suspect a peripheral holding the pin
before suspecting the wiring.

## What the lights mean

| Green LED | Meaning |
|---|---|
| on | this slot is selected |
| blinking | this slot is waiting to be paired |

Blue LEDs are wired but not driven yet; they are reserved for the
attention feature on the roadmap.

Wiring helpers on the console:

```text
trimac leds            # sweep all six, 1.2 s each
trimac leds all        # everything on
trimac leds none       # everything off and held there
trimac leds A [blue]   # hold one LED on
trimac leds dump       # port, pin and level behind each LED
trimac leds off        # back to the normal display
```

`leds dump` settled the wiring hunt. Watching LEDs by eye produces
contradictory reports ("the one I turned off is lit"); reading the pins
does not. Note that on nRF a read-back of an output pin is not always
meaningful, so trust `dump` for *which pin* and your eyes for
*which LED*.

## Gestures

| Gesture | Result |
|---|---|
| short press | switch to that host (3-22 ms measured) |
| hold one button 3 s | re-pair that slot |
| hold all three 3 s | forget the keyboard and pair a new one |

The console counts down every 0.5 s while a button is held. Three
seconds is deliberately long: holding a switch press slightly too long
must not wipe a pairing.

Re-pairing a slot does, in order:

1. release that slot's advertising set and link - `bt_id_reset()`
   returns `-EBUSY` while either is live
2. drop the bond and generate a **new BLE address**
3. start advertising again on the new address

The new address is what makes this reliable: a stale `trimac` entry
still sitting on the host cannot collide with it.

## Implementation notes (bugs worth not repeating)

- **Do not stop the timer after firing an action.** When the long-press
  handler stopped rescheduling, nothing was left to notice the release,
  so `held` and `combo_fired` stayed set and *every later press was
  silently ignored*.
- **Do not mix raw GPIO reads into the press count.** Counting pins that
  had not been debounced made a single press look like the
  all-buttons gesture, which skipped the switch. Count only the tracked
  `held` flags.
- As a safety net, a press edge arriving while the button is already
  marked held re-reads the pin and clears the state if it is actually
  released, so one lost edge cannot wedge the buttons.

`firmware/src/buttons.c` uses GPIO interrupts with 30 ms debounce. The
firmware runs fine with no buttons wired (`no host-select buttons
configured` in the log), and `trimac select A|B|C` does the same job
from the console.
