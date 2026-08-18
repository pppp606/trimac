/*
 * keymap - key and modifier translation, done on btrouter itself.
 *
 * Deliberately free of any Bluetooth dependency: it maps one
 * keyboard_state to another and nothing else, so it can be reasoned
 * about (and tested) on its own.
 */
#ifndef BTROUTER_KEYMAP_H_
#define BTROUTER_KEYMAP_H_

#include <stdint.h>

#include "router.h"

#ifdef __cplusplus
extern "C" {
#endif

/* HID usage IDs used by the map. */
#define HID_KEY_CAPS_LOCK 0x39
#define HID_MOD_LCTRL     BIT(0)
#define HID_MOD_LSHIFT    BIT(1)
#define HID_MOD_LALT      BIT(2)
#define HID_MOD_LGUI      BIT(3)
#define HID_MOD_RCTRL     BIT(4)
#define HID_MOD_RSHIFT    BIT(5)
#define HID_MOD_RALT      BIT(6)
#define HID_MOD_RGUI      BIT(7)

/*
 * Translate a single key usage ID. Keys that become modifiers (Caps
 * Lock) return 0 here and are folded into the modifier byte by
 * map_keyboard_state().
 */
uint8_t map_key(uint8_t usage_id);

/* Translate the modifier bitmap (Command <-> Option, both sides). */
uint8_t map_modifiers(uint8_t modifiers);

/* Translate a whole keyboard state. */
struct keyboard_state map_keyboard_state(
	const struct keyboard_state *input);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_KEYMAP_H_ */
