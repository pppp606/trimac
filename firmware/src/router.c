#include <string.h>
#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include "router.h"
#include "keymap.h"
#include "output_keyboard.h"

LOG_MODULE_REGISTER(router, LOG_LEVEL_INF);

/* Keyboard reports arrive from BT RX context; serialize state access. */
static K_MUTEX_DEFINE(state_lock);

static struct keyboard_state current;
/*
 * Off by default: hosts that already remap Command/Option would
 * otherwise translate twice and cancel out. Turn it on once the
 * host-side remapping has been removed - doing the mapping here
 * instead of per host is the point. Persisted across reboots.
 */
static bool keymap_enabled;

#define KEYMAP_KEY "btrouter/keymap"

static int keymap_settings_set(const char *name, size_t len,
			       settings_read_cb read_cb, void *cb_arg)
{
	uint8_t val;

	if (len != sizeof(val) || read_cb(cb_arg, &val, sizeof(val)) < 0) {
		return -EINVAL;
	}
	keymap_enabled = val != 0;
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(btrouter_keymap, "btrouter/keymap", NULL,
			       keymap_settings_set, NULL, NULL);

static enum router_state state = ROUTER_IDLE;
static router_switch_cb_t on_switch;
static uint8_t selected_slot;

#define SWITCH_SLOT_COUNT 3

/*
 * Switch shortcut: Control + Option + 1/2/3, detected on the raw
 * (untranslated) state. Deliberately not on the mapped state: the
 * keymap swaps Command and Option, so detecting after translation
 * would make the physical key combination depend on the keymap.
 * macOS calls it Option; on the wire it is Alt.
 */
static int shortcut_slot(const struct keyboard_state *raw)
{
	bool ctrl = raw->modifiers & (HID_MOD_LCTRL | HID_MOD_RCTRL);
	bool alt = raw->modifiers & (HID_MOD_LALT | HID_MOD_RALT);

	if (!ctrl || !alt) {
		return -1;
	}

	for (size_t i = 0; i < ARRAY_SIZE(raw->keys); i++) {
		uint8_t usage = raw->keys[i];

		/* 1..3 on the number row (0x1E..) or the keypad (0x59..) */
		if (usage >= 0x1E && usage < 0x1E + SWITCH_SLOT_COUNT) {
			return usage - 0x1E;
		}
		if (usage >= 0x59 && usage < 0x59 + SWITCH_SLOT_COUNT) {
			return usage - 0x59;
		}
	}
	return -1;
}

static bool any_key_held(const struct keyboard_state *raw)
{
	if (raw->modifiers != 0) {
		return true;
	}
	for (size_t i = 0; i < ARRAY_SIZE(raw->keys); i++) {
		if (raw->keys[i] != 0) {
			return true;
		}
	}
	return false;
}

void router_set_keymap_enabled(bool enabled)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	/* drop held keys so nothing stays pressed across the change */
	memset(&current, 0, sizeof(current));
	keymap_enabled = enabled;
	k_mutex_unlock(&state_lock);
	output_keyboard_release_all();

	uint8_t val = enabled ? 1 : 0;

	settings_save_one(KEYMAP_KEY, &val, sizeof(val));
	LOG_INF("[router] keymap %s", enabled ? "enabled" : "disabled");
}

bool router_keymap_enabled(void)
{
	return keymap_enabled;
}

/*
 * Normalize a received input report into keyboard_state:
 *  - 8 bytes: boot layout [modifiers, reserved, key1..key6]
 *  - 7 bytes: [modifiers, key1..key6], no reserved byte. Common for
 *    report-protocol BLE keyboards (e.g. Logitech MX Keys report id 1)
 */
static bool normalize(const uint8_t *data, size_t len,
		      struct keyboard_state *out)
{
	if (len == 8) {
		out->modifiers = data[0];
		memcpy(out->keys, &data[2], 6);
		return true;
	}
	if (len == 7) {
		out->modifiers = data[0];
		memcpy(out->keys, &data[1], 6);
		return true;
	}
	return false;
}

static void to_boot_report(const struct keyboard_state *state,
			   uint8_t out[8])
{
	out[0] = state->modifiers;
	out[1] = 0;
	memcpy(&out[2], state->keys, 6);
}

/*
 * While the host waits for a pairing passkey, digits typed on the real
 * keyboard are consumed here instead of being forwarded. Enter submits.
 */
static char passkey_buf[7];
static uint8_t passkey_len;
static uint8_t prev_keys[6];

static int usage_to_digit(uint8_t usage)
{
	if (usage >= 0x1E && usage <= 0x26) {	/* 1-9 */
		return usage - 0x1E + 1;
	}
	if (usage == 0x27) {			/* 0 */
		return 0;
	}
	if (usage >= 0x59 && usage <= 0x61) {	/* keypad 1-9 */
		return usage - 0x59 + 1;
	}
	if (usage == 0x62) {			/* keypad 0 */
		return 0;
	}
	return -1;
}

static bool was_pressed(uint8_t usage)
{
	for (int i = 0; i < 6; i++) {
		if (prev_keys[i] == usage) {
			return true;
		}
	}
	return false;
}

/* Returns true when the report was consumed by passkey entry. */
static bool passkey_capture(const struct keyboard_state *state)
{
	if (!output_keyboard_passkey_pending()) {
		passkey_len = 0;
		memcpy(prev_keys, state->keys, sizeof(prev_keys));
		return false;
	}

	for (int i = 0; i < 6; i++) {
		uint8_t usage = state->keys[i];
		int digit;

		if (usage == 0 || was_pressed(usage)) {
			continue;	/* only react to new presses */
		}

		digit = usage_to_digit(usage);
		if (digit >= 0) {
			if (passkey_len < 6) {
				passkey_buf[passkey_len++] = '0' + digit;
				LOG_INF("[router] passkey digit %u/6",
					passkey_len);
			}
			/*
			 * Host passkeys are always six digits, so submit
			 * as soon as they are in. Waiting for Enter cost
			 * us several failed pairings: the host's own
			 * entry dialog times out, and a missed Enter
			 * looks identical to a dropped digit.
			 */
			if (passkey_len == 6) {
				passkey_buf[6] = '\0';
				output_keyboard_passkey_submit(
					atoi(passkey_buf));
				passkey_len = 0;
			}
		} else if (usage == 0x28 || usage == 0x58) {	/* Enter */
			if (passkey_len == 6) {
				passkey_buf[6] = '\0';
				output_keyboard_passkey_submit(
					atoi(passkey_buf));
			} else {
				LOG_WRN("[router] need 6 digits, got %u",
					passkey_len);
			}
			passkey_len = 0;
		} else if (usage == 0x2A) {			/* Backspace */
			if (passkey_len > 0) {
				passkey_len--;
			}
		}
	}

	memcpy(prev_keys, state->keys, sizeof(prev_keys));
	return true;
}

static void send_state(const struct keyboard_state *state)
{
	struct keyboard_state mapped;
	uint8_t report[8];
	int err;

	/*
	 * Translation happens here, on the way out: switch-shortcut
	 * detection (Milestone 5) must see the untranslated state, or
	 * the Command/Option swap would make the physical shortcut
	 * depend on the keymap.
	 */
	mapped = keymap_enabled ? map_keyboard_state(state) : *state;

	if (mapped.modifiers != state->modifiers) {
		LOG_INF("[router] modifiers 0x%02x -> 0x%02x",
			state->modifiers, mapped.modifiers);
	}

	to_boot_report(&mapped, report);

	err = output_keyboard_send(report);
	if (err == -ENOTCONN) {
		return;		/* no host yet: nothing to do */
	}
	if (err) {
		LOG_WRN("[router] send failed (err %d)", err);
	}
}

void router_init(router_switch_cb_t switch_cb)
{
	memset(&current, 0, sizeof(current));
	on_switch = switch_cb;
	state = ROUTER_FORWARDING;
}

const char *router_state_name(void)
{
	switch (state) {
	case ROUTER_IDLE:			return "idle";
	case ROUTER_FORWARDING:			return "forwarding";
	case ROUTER_SWITCH_SHORTCUT_HELD:	return "shortcut-held";
	case ROUTER_SWITCHING_HOST:		return "switching-host";
	case ROUTER_WAITING_FOR_HOST:		return "waiting-for-host";
	}
	return "?";
}

uint8_t router_selected_slot(void)
{
	return selected_slot;
}

void router_select_slot(uint8_t slot)
{
	if (slot >= SWITCH_SLOT_COUNT) {
		return;
	}

	k_mutex_lock(&state_lock, K_FOREVER);
	selected_slot = slot;
	memset(&current, 0, sizeof(current));
	/*
	 * A button press does not hold any key, so there is nothing to
	 * wait for: go straight back to forwarding.
	 */
	if (state != ROUTER_SWITCH_SHORTCUT_HELD) {
		state = ROUTER_FORWARDING;
	}
	k_mutex_unlock(&state_lock);

	output_keyboard_release_all();
	LOG_INF("[router] host %c selected, release all sent",
		'A' + slot);

	if (on_switch != NULL) {
		on_switch(slot);
	}
}

void router_handle_input_report(uint8_t report_id, const uint8_t *data,
				size_t len)
{
	struct keyboard_state next;

	/*
	 * Keyboards expose several input reports (Consumer Control for
	 * media keys, vendor reports such as Logitech HID++). Only the
	 * keyboard report is in scope; anything whose length does not
	 * match a keyboard layout is ignored, not treated as an error -
	 * releasing keys on every media-key report would cancel real
	 * typing.
	 */
	if (!normalize(data, len, &next)) {
		LOG_DBG("[router] ignoring non-keyboard report id=%u "
			"len=%u", report_id, (unsigned int)len);
		return;
	}

	k_mutex_lock(&state_lock, K_FOREVER);

	if (passkey_capture(&next)) {
		/* digits belong to pairing, never to the host */
		k_mutex_unlock(&state_lock);
		return;
	}

	/*
	 * While the switch shortcut is still held, nothing reaches the
	 * host: releasing the keys one at a time would otherwise leak
	 * "Control", "Option" or the digit into whichever host is
	 * selected.
	 */
	if (state == ROUTER_SWITCH_SHORTCUT_HELD) {
		if (!any_key_held(&next)) {
			LOG_INF("[router] shortcut keys released, "
				"forwarding resumed to host %c",
				'A' + selected_slot);
			memset(&current, 0, sizeof(current));
			state = ROUTER_FORWARDING;
		}
		k_mutex_unlock(&state_lock);
		return;
	}

	int slot = shortcut_slot(&next);

	if (slot >= 0) {
		LOG_INF("[router] shortcut detected: host %c",
			'A' + slot);
		selected_slot = slot;
		state = ROUTER_SWITCH_SHORTCUT_HELD;

		/* never leave modifiers pressed on the old host */
		memset(&current, 0, sizeof(current));
		output_keyboard_release_all();
		LOG_INF("[router] release all sent to current host");
		LOG_INF("[router] waiting for shortcut keys release");

		if (on_switch != NULL) {
			on_switch((uint8_t)slot);
		}
		k_mutex_unlock(&state_lock);
		return;
	}

	current = next;
	send_state(&current);
	k_mutex_unlock(&state_lock);
}

void router_release_all(void)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	memset(&current, 0, sizeof(current));
	send_state(&current);
	k_mutex_unlock(&state_lock);
}

void router_host_connected(void)
{
	LOG_INF("[router] host ready, sending empty report");
	router_release_all();
}
