/*
 * host_slots - the Mac A/B/C table.
 *
 * Each slot owns its own BLE identity, so every host sees btrouter as
 * a separate keyboard. Sharing one address across hosts made macOS
 * cling to stale pairing entries during Milestone 3; separate
 * identities also make per-slot re-pairing a local operation.
 */
#ifndef BTROUTER_HOST_SLOTS_H_
#define BTROUTER_HOST_SLOTS_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/bluetooth/addr.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_SLOT_COUNT 3

enum host_slot {
	HOST_SLOT_A = 0,
	HOST_SLOT_B = 1,
	HOST_SLOT_C = 2,
};

/*
 * Create/restore the per-slot identities. Call after settings_load()
 * so identities and bonds are already in memory.
 */
int host_slots_init(void);

/* BLE identity index to advertise with for `slot`. */
uint8_t host_slots_identity(uint8_t slot);

/* Currently selected slot; persisted across reboots. */
uint8_t host_slots_current(void);
void host_slots_set_current(uint8_t slot);

/* True when `slot` has a bonded host. */
bool host_slots_is_paired(uint8_t slot);

/* Remember/forget the bonded host address of a slot. */
void host_slots_set_addr(uint8_t slot, const bt_addr_le_t *addr);
const bt_addr_le_t *host_slots_addr(uint8_t slot);

/* True when `addr` belongs to any slot (i.e. is a host, not the
 * keyboard). */
bool host_slots_is_host_addr(const bt_addr_le_t *addr);

/*
 * Drop the bond of one slot and give it a fresh identity, leaving the
 * other slots and the keyboard bond untouched.
 */
int host_slots_reset(uint8_t slot);

#ifdef __cplusplus
}
#endif

#endif /* BTROUTER_HOST_SLOTS_H_ */
