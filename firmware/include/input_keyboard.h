/*
 * input_keyboard - BLE Central / HID over GATT client.
 *
 * Discovers, pairs with and stays connected to the external BLE
 * keyboard, subscribes to its HID input reports and (for Milestone 1)
 * logs them. Later milestones feed the reports into the router module
 * via the callback below.
 */
#ifndef BTROUTER_INPUT_KEYBOARD_H_
#define BTROUTER_INPUT_KEYBOARD_H_

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Called from BT RX context for every HID input report received from
 * the keyboard. `data` is the raw report payload (report ID stripped),
 * `len` its length.
 *
 * `data == NULL` means the keyboard link was lost: the callee must
 * drop any held keys.
 */
typedef void (*input_report_cb_t)(uint8_t report_id,
				  const uint8_t *data, size_t len);

/* One-time init. Call after bt_enable() + settings_load(). */
int input_keyboard_init(input_report_cb_t cb);

/*
 * Start operating: reconnect to the bonded keyboard if one exists,
 * otherwise scan for pairing candidates. Safe to call again to force a
 * restart (any existing link is dropped).
 */
int input_keyboard_start(void);

/* Remove the stored keyboard bond and go back to discovery scanning. */
int input_keyboard_unpair(void);

/* Diagnostics: one-word state name and whether reports are flowing. */
const char *input_keyboard_state_name(void);
bool input_keyboard_ready(void);

/*
 * Most recent passkey generated for pairing with the keyboard.
 * Returns -ENOENT when none has been generated since boot.
 */
int input_keyboard_last_passkey(unsigned int *passkey);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_INPUT_KEYBOARD_H_ */
