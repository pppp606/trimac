/*
 * leds - per-slot status lights.
 *
 * Two LEDs sit above each host button:
 *   green - which slot is selected (and, blinking, which one is pairing)
 *   blue  - that host is waiting for a human (Claude Code attention)
 */
#ifndef BTROUTER_LEDS_H_
#define BTROUTER_LEDS_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Set up the LED GPIOs. Returns -ENODEV when none are wired up, in
 * which case the firmware simply runs without lights.
 */
int leds_init(void);

/* Selected slot: its green LED is lit, the others are dark. */
void leds_set_selected(uint8_t slot);

/* Slot open for pairing: its green LED blinks instead of staying lit. */
void leds_set_pairing(uint8_t slot, bool pairing);

/* Attention (blue) per slot: a host is waiting for its human. */
void leds_set_attention(uint8_t slot, bool waiting);

/*
 * Light one LED on its own to check the wiring, naming it on the
 * console as it goes. Restores the normal display afterwards.
 */
void leds_selftest(void);

/*
 * Hold one LED on (or all off) while the wiring is checked. Pass
 * HOST_SLOT_COUNT as slot to return to the normal display.
 */
void leds_hold(uint8_t slot, bool blue);
void leds_hold_clear(void);

/* Light every LED at once, for checking the wiring in one go. */
void leds_hold_all(void);

/* Hold every LED off, so anything still lit is not driven by us. */
void leds_hold_none(void);

/* Log the actual GPIO port/pin and level behind each LED. */
void leds_dump(void);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_LEDS_H_ */
