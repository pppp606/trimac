/*
 * router - keyboard state ownership and forwarding.
 *
 * Owns the current keyboard state, decides what reaches the host and
 * (from Milestone 5 on) runs the host-switch state machine. Input
 * reports enter here from input_keyboard; output goes to
 * output_keyboard.
 */
#ifndef BTROUTER_ROUTER_H_
#define BTROUTER_ROUTER_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * USB HID boot keyboard state: an 8-bit modifier bitmap plus up to six
 * concurrently pressed keys. All internal processing uses this shape,
 * whatever report layout the physical keyboard happens to send.
 */
struct keyboard_state {
	uint8_t modifiers;
	uint8_t keys[6];
};

/*
 * Router state machine. Milestone 5 implements detection and
 * suppression; the actual host switch (SWITCHING_HOST /
 * WAITING_FOR_HOST) arrives with multi-host support in Milestone 6.
 */
enum router_state {
	ROUTER_IDLE,
	ROUTER_FORWARDING,
	ROUTER_SWITCH_SHORTCUT_HELD,
	ROUTER_SWITCHING_HOST,
	ROUTER_WAITING_FOR_HOST,
};

/* Called when a switch shortcut selects a host slot (0 = A, 1 = B…). */
typedef void (*router_switch_cb_t)(uint8_t slot);

void router_init(router_switch_cb_t switch_cb);

/*
 * Request a host slot from outside the keyboard path (physical
 * buttons, shell). Sends Release All to the current host first, the
 * same as the keyboard shortcut does.
 */
void router_select_slot(uint8_t slot);

/* Diagnostics. */
const char *router_state_name(void);
uint8_t router_selected_slot(void);

/*
 * Feed one input report from the keyboard (report ID stripped).
 * Normalizes, applies policy and forwards to the selected host.
 */
void router_handle_input_report(uint8_t report_id, const uint8_t *data,
				size_t len);

/*
 * Drop all held keys: clears the internal state and sends an empty
 * report to the host. Called on keyboard loss, host switches, parse
 * errors and state resets.
 */
void router_release_all(void);

/* Called when a host becomes ready, to start from a clean slate. */
void router_host_connected(void);

/*
 * Enable/disable keymap translation at runtime. Off means reports are
 * forwarded unchanged, which is how btrouter behaved through Milestone
 * 3 - useful for A/B testing against a host that already remaps keys.
 */
void router_set_keymap_enabled(bool enabled);
bool router_keymap_enabled(void);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_ROUTER_H_ */
