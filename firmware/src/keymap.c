#include <string.h>

#include <zephyr/sys/util.h>

#include "keymap.h"

/*
 * PoC map:
 *   Caps Lock     -> Left Control
 *   Left Command  <-> Left Option      (HID: LGui <-> LAlt)
 *   Right Command <-> Right Option     (HID: RGui <-> RAlt)
 *
 * macOS calls them Command/Option; on the wire they are Gui/Alt.
 */

uint8_t map_key(uint8_t usage_id)
{
	if (usage_id == HID_KEY_CAPS_LOCK) {
		/* becomes a modifier; see map_keyboard_state() */
		return 0;
	}
	return usage_id;
}

uint8_t map_modifiers(uint8_t modifiers)
{
	uint8_t out = modifiers & ~(HID_MOD_LGUI | HID_MOD_LALT |
				    HID_MOD_RGUI | HID_MOD_RALT);

	if (modifiers & HID_MOD_LGUI) {
		out |= HID_MOD_LALT;
	}
	if (modifiers & HID_MOD_LALT) {
		out |= HID_MOD_LGUI;
	}
	if (modifiers & HID_MOD_RGUI) {
		out |= HID_MOD_RALT;
	}
	if (modifiers & HID_MOD_RALT) {
		out |= HID_MOD_RGUI;
	}
	return out;
}

struct keyboard_state map_keyboard_state(
	const struct keyboard_state *input)
{
	struct keyboard_state out = {
		.modifiers = map_modifiers(input->modifiers),
	};
	size_t n = 0;

	for (size_t i = 0; i < ARRAY_SIZE(input->keys); i++) {
		uint8_t usage = input->keys[i];

		if (usage == 0) {
			continue;
		}
		if (usage == HID_KEY_CAPS_LOCK) {
			out.modifiers |= HID_MOD_LCTRL;
			continue;
		}

		usage = map_key(usage);
		if (usage != 0) {
			out.keys[n++] = usage;
		}
	}

	return out;
}
