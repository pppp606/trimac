#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/bluetooth/bluetooth.h>

#include "host_slots.h"

LOG_MODULE_REGISTER(slots, LOG_LEVEL_INF);

struct slot {
	uint8_t id;		/* BLE identity index */
	bool paired;
	bt_addr_le_t addr;	/* bonded host, valid when paired */
};

static struct slot slots[HOST_SLOT_COUNT];
static uint8_t current_slot;

/*
 * Settings keys keep the project's former name so that devices
 * flashed before the rename keep their slot table and bonds.
 */
#define SLOTS_ADDR_KEY    "btrouter/slots"
#define SLOTS_CURRENT_KEY "btrouter/slot_cur"

struct slot_record {
	uint8_t paired;
	bt_addr_le_t addr;
} __packed;

static int slots_settings_set(const char *name, size_t len,
			      settings_read_cb read_cb, void *cb_arg)
{
	if (settings_name_steq(name, "slots", NULL)) {
		struct slot_record recs[HOST_SLOT_COUNT];

		if (len != sizeof(recs) ||
		    read_cb(cb_arg, recs, sizeof(recs)) < 0) {
			return -EINVAL;
		}
		for (size_t i = 0; i < HOST_SLOT_COUNT; i++) {
			slots[i].paired = recs[i].paired != 0;
			bt_addr_le_copy(&slots[i].addr, &recs[i].addr);
		}
		return 0;
	}

	if (settings_name_steq(name, "slot_cur", NULL)) {
		uint8_t val;

		if (len != sizeof(val) ||
		    read_cb(cb_arg, &val, sizeof(val)) < 0) {
			return -EINVAL;
		}
		if (val < HOST_SLOT_COUNT) {
			current_slot = val;
		}
		return 0;
	}

	return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(btrouter_slots, "btrouter", NULL,
			       slots_settings_set, NULL, NULL);

static void slots_save(void)
{
	struct slot_record recs[HOST_SLOT_COUNT];

	for (size_t i = 0; i < HOST_SLOT_COUNT; i++) {
		recs[i].paired = slots[i].paired ? 1 : 0;
		bt_addr_le_copy(&recs[i].addr, &slots[i].addr);
	}

	int err = settings_save_one(SLOTS_ADDR_KEY, recs, sizeof(recs));

	if (err) {
		LOG_ERR("failed to persist slot table (err %d)", err);
	}
}

int host_slots_init(void)
{
	bt_addr_le_t ids[CONFIG_BT_ID_MAX];
	size_t count = ARRAY_SIZE(ids);
	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_id_get(ids, &count);

	/*
	 * identity 0 stays with the central side (the keyboard);
	 * slots take 1..HOST_SLOT_COUNT.
	 */
	for (size_t i = 0; i < HOST_SLOT_COUNT; i++) {
		uint8_t want = i + 1;

		if (count <= want) {
			int err = bt_id_create(NULL, NULL);

			if (err < 0) {
				LOG_ERR("slot %c: identity create failed "
					"(err %d)", 'A' + i, err);
				return err;
			}
			slots[i].id = err;
			count = ARRAY_SIZE(ids);
			bt_id_get(ids, &count);
		} else {
			slots[i].id = want;
		}

		bt_addr_le_to_str(&ids[slots[i].id], addr_str,
				  sizeof(addr_str));
		LOG_INF("slot %c: identity %u %s%s", 'A' + i, slots[i].id,
			addr_str, slots[i].paired ? " (paired)" : "");
	}

	LOG_INF("current slot: %c", 'A' + current_slot);
	return 0;
}

uint8_t host_slots_identity(uint8_t slot)
{
	if (slot >= HOST_SLOT_COUNT) {
		return BT_ID_DEFAULT;
	}
	return slots[slot].id;
}

uint8_t host_slots_current(void)
{
	return current_slot;
}

void host_slots_set_current(uint8_t slot)
{
	if (slot >= HOST_SLOT_COUNT || slot == current_slot) {
		return;
	}
	current_slot = slot;
	settings_save_one(SLOTS_CURRENT_KEY, &current_slot,
			  sizeof(current_slot));
}

bool host_slots_is_paired(uint8_t slot)
{
	return slot < HOST_SLOT_COUNT && slots[slot].paired;
}

void host_slots_set_addr(uint8_t slot, const bt_addr_le_t *addr)
{
	char addr_str[BT_ADDR_LE_STR_LEN];

	if (slot >= HOST_SLOT_COUNT) {
		return;
	}
	if (slots[slot].paired &&
	    bt_addr_le_cmp(&slots[slot].addr, addr) == 0) {
		return;
	}

	bt_addr_le_copy(&slots[slot].addr, addr);
	slots[slot].paired = true;
	slots_save();

	bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));
	LOG_INF("slot %c: bonded to %s", 'A' + slot, addr_str);
}

const bt_addr_le_t *host_slots_addr(uint8_t slot)
{
	if (slot >= HOST_SLOT_COUNT || !slots[slot].paired) {
		return NULL;
	}
	return &slots[slot].addr;
}

bool host_slots_is_host_addr(const bt_addr_le_t *addr)
{
	for (size_t i = 0; i < HOST_SLOT_COUNT; i++) {
		if (slots[i].paired &&
		    bt_addr_le_cmp(&slots[i].addr, addr) == 0) {
			return true;
		}
	}
	return false;
}

int host_slots_reset(uint8_t slot)
{
	bt_addr_le_t ids[CONFIG_BT_ID_MAX];
	size_t count = ARRAY_SIZE(ids);
	char addr_str[BT_ADDR_LE_STR_LEN];
	int err;

	if (slot >= HOST_SLOT_COUNT) {
		return -EINVAL;
	}

	/* new address for this identity; drops its bonds too */
	err = bt_id_reset(slots[slot].id, NULL, NULL);
	if (err < 0) {
		LOG_ERR("slot %c: identity reset failed (err %d)",
			'A' + slot, err);
		return err;
	}

	slots[slot].paired = false;
	memset(&slots[slot].addr, 0, sizeof(slots[slot].addr));
	slots_save();
	/* bt_id_reset() persists the new identity itself */

	bt_id_get(ids, &count);
	bt_addr_le_to_str(&ids[slots[slot].id], addr_str,
			  sizeof(addr_str));
	LOG_INF("slot %c: reset, new identity %s", 'A' + slot, addr_str);
	return 0;
}
