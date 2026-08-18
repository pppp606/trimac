/*
 * output_keyboard - BLE Peripheral / HID over GATT server.
 *
 * Advertises as a standard BLE HID keyboard, pairs with a Mac and
 * sends boot-format input reports to it. One advertising set and one
 * link per host slot, all live at the same time.
 */
#ifndef TRIMAC_OUTPUT_KEYBOARD_H_
#define TRIMAC_OUTPUT_KEYBOARD_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <zephyr/bluetooth/addr.h>

/* Called once a host connection is encrypted and ready for reports. */
typedef void (*output_ready_cb_t)(void);

/* True when `addr` is a bonded output host (a Mac), not the keyboard. */
bool output_keyboard_is_host(const bt_addr_le_t *addr);


/*
 * Point the advertiser (and the connection) at another host slot.
 * Only the selected host is connected at a time, so the current link
 * is dropped first.
 */
int output_keyboard_select_slot(uint8_t slot);
uint8_t output_keyboard_active_slot(void);

/* True when that slot has a live, encrypted link right now. */
bool output_keyboard_slot_connected(uint8_t slot);

/*
 * Release a slot's advertising set and connection so its BLE identity
 * can be reset (bt_id_reset() returns -EBUSY while either is live).
 * Call output_keyboard_start() afterwards to advertise again.
 */
void output_keyboard_release_slot(uint8_t slot);

/*
 * Offer exactly one slot for pairing. Unpaired slots are otherwise
 * kept off the air, so a host sees a single trimac entry to pair
 * with. Pass HOST_SLOT_COUNT to withdraw the offer.
 */
void output_keyboard_set_pairing_slot(uint8_t slot);

/* Diagnostics: advertising state and connected host address (or NULL). */
bool output_keyboard_advertising(void);
const bt_addr_le_t *output_keyboard_host_addr(void);

/*
 * Drop all output host bonds and restart advertising, leaving the
 * input keyboard bond untouched. Used when a host got into a stale
 * pairing state and has to be re-paired from scratch.
 */
int output_keyboard_unpair_hosts(void);

/*
 * Pairing passkey entry. macOS requires authenticated pairing for HID
 * keyboards, so the host displays a 6-digit passkey that has to be
 * "typed" by this device. While pending, the router captures digits
 * from the real keyboard instead of forwarding them.
 */
bool output_keyboard_passkey_pending(void);
int output_keyboard_passkey_submit(unsigned int passkey);


/* One-time init (registers the HID service). Call before bt_enable(). */
int output_keyboard_init(output_ready_cb_t ready_cb);

/* Start advertising as a HID keyboard (no-op if already connected). */
int output_keyboard_start(void);

/* True when a host is connected with encryption established. */
bool output_keyboard_ready(void);

/*
 * Send a boot-format input report [modifiers, reserved, key1..key6]
 * to the connected host. Returns -ENOTCONN when no host is ready.
 */
int output_keyboard_send(const uint8_t report[8]);

/* Send an empty report so no key is left stuck on the host side. */
int output_keyboard_release_all(void);

#ifdef __cplusplus
}
#endif

#endif /* TRIMAC_OUTPUT_KEYBOARD_H_ */
