/*
 * buttons - physical host-select buttons.
 *
 * Three buttons wired to the XIAO header select a host slot directly.
 * Not in the original spec (which listed physical buttons as a
 * non-goal), added because selecting a host must also work when the
 * keyboard link is down - the shortcut cannot be typed then.
 */
#ifndef BTROUTER_BUTTONS_H_
#define BTROUTER_BUTTONS_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Short press: select that host slot. */
typedef void (*button_slot_cb_t)(uint8_t slot);

/* Long press: re-pair that host slot. */
typedef void (*button_repair_cb_t)(uint8_t slot);

/* All buttons held together: re-pair the input keyboard. */
typedef void (*button_kbd_pair_cb_t)(void);

/*
 * Set up the button GPIOs. Returns 0 when at least one button is
 * usable, -ENODEV when none are configured in the devicetree (the
 * firmware then simply runs without buttons).
 */
int buttons_init(button_slot_cb_t select_cb, button_repair_cb_t repair_cb,
		 button_kbd_pair_cb_t kbd_pair_cb);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_BUTTONS_H_ */
