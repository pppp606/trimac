#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/reboot.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <hal/nrf_power.h>

#include "buttons.h"
#include "host_slots.h"
#include "input_keyboard.h"
#include "leds.h"
#include "output_keyboard.h"
#include "router.h"

LOG_MODULE_REGISTER(btrouter, LOG_LEVEL_INF);

/* Keyboard -> router. data == NULL means the keyboard link was lost. */
static void on_input_report(uint8_t report_id, const uint8_t *data,
			    size_t len)
{
	if (data == NULL) {
		router_release_all();
		return;
	}
	router_handle_input_report(report_id, data, len);
}

/* Set when a switch begins, so the switch time can be reported. */
static int64_t switch_started_ms;

static void on_host_ready(void)
{
	if (switch_started_ms != 0) {
		LOG_INF("[router] switch completed in %lld ms",
			k_uptime_get() - switch_started_ms);
		switch_started_ms = 0;
	}
	router_host_connected();
}

/*
 * Milestone 5 stops at detection: log the target slot. Actually
 * switching hosts arrives with the slot table in Milestone 6.
 */
static void on_switch_requested(uint8_t slot)
{
	uint8_t from = output_keyboard_active_slot();

	if (slot == from) {
		LOG_INF("[router] already on host %c", 'A' + slot);
		return;
	}

	LOG_INF("[router] switching %c -> %c", 'A' + from, 'A' + slot);
	switch_started_ms = k_uptime_get();

	host_slots_set_current(slot);
	leds_set_selected(slot);
	output_keyboard_select_slot(slot);

	if (output_keyboard_slot_connected(slot)) {
		/* link was already up: nothing to wait for */
		LOG_INF("[router] switch completed in %lld ms (link was "
			"already up)", k_uptime_get() - switch_started_ms);
		switch_started_ms = 0;
		router_host_connected();
	} else if (!host_slots_is_paired(slot)) {
		LOG_WRN("[host:%c] not paired yet - pair from that Mac's "
			"Bluetooth settings", 'A' + slot);
	} else {
		LOG_INF("[host:%c] link is down, waiting for the host to "
			"reconnect", 'A' + slot);
	}
}

/* Physical button, short press: same path as the keyboard shortcut. */
static void on_button_slot(uint8_t slot)
{
	router_select_slot(slot);
}

/*
 * Re-pair one slot: drop its bond and give it a fresh BLE address, so
 * a host that still holds a stale pairing entry cannot interfere.
 * Reached from a long button press or the `repair` shell command.
 */
static void repair_slot(uint8_t slot)
{
	LOG_INF("[host:%c] dropping bond and taking a new address; pair "
		"again from that Mac's Bluetooth settings", 'A' + slot);

	/* the identity cannot be reset while its adv set/link is up */
	output_keyboard_release_slot(slot);
	host_slots_reset(slot);
	router_select_slot(slot);
	/* only this slot is discoverable until it pairs */
	output_keyboard_set_pairing_slot(slot);
	leds_set_pairing(slot, true);
	output_keyboard_start();
}

/* Physical button, long press. */
static void on_button_repair(uint8_t slot)
{
	repair_slot(slot);
}

/*
 * All buttons held together: forget the input keyboard and look for a
 * new one. Pairing toward the keyboard is Just Works, so holding the
 * buttons is what authorises it - there is no display to show a
 * passkey on once USB is unplugged.
 */
static void on_button_kbd_pair(void)
{
	LOG_INF("[input] forgetting the keyboard; put the new keyboard "
		"into pairing mode now");
	input_keyboard_unpair();
}

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str,
			  sizeof(addr_str));
	LOG_INF("[bt] %s: %s", addr_str,
		bonded ? "bonded" : "paired (no bond)");
}

static void pairing_failed(struct bt_conn *conn,
			   enum bt_security_err reason)
{
	LOG_ERR("[bt] pairing failed (reason %d)", reason);
}

static struct bt_conn_auth_info_cb auth_info_cb = {
	.pairing_complete = pairing_complete,
	.pairing_failed = pairing_failed,
};

/* ------------------------------------------------------------------ */
/* Milestone 2 debug sender: press and release 'a' every 3 seconds    */
/* while a host is connected. Toggle with 'btrouter testkeys'.        */
/* ------------------------------------------------------------------ */

#define TEST_KEY_USAGE    0x04	/* 'a' */
#define TEST_KEY_INTERVAL K_SECONDS(3)
#define TEST_KEY_HOLD     K_MSEC(100)

static bool testkeys_enabled;	/* off by default from Milestone 3 on */

static void test_press_fn(struct k_work *work);
static void test_release_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(test_press_work, test_press_fn);
static K_WORK_DELAYABLE_DEFINE(test_release_work, test_release_fn);

static void test_press_fn(struct k_work *work)
{
	if (!testkeys_enabled) {
		return;
	}

	if (output_keyboard_ready()) {
		const uint8_t report[8] = { 0, 0, TEST_KEY_USAGE, 0 };
		int err = output_keyboard_send(report);

		if (err) {
			LOG_WRN("[host] test key send failed (err %d)", err);
			k_work_schedule(&test_press_work, TEST_KEY_INTERVAL);
		} else {
			LOG_INF("[host] test key 'a' pressed");
			k_work_schedule(&test_release_work, TEST_KEY_HOLD);
		}
	} else {
		k_work_schedule(&test_press_work, TEST_KEY_INTERVAL);
	}
}

static void test_release_fn(struct k_work *work)
{
	int err = output_keyboard_release_all();

	if (err) {
		LOG_WRN("[host] test key release failed (err %d)", err);
	}
	k_work_schedule(&test_press_work, TEST_KEY_INTERVAL);
}

/* ------------------------------------------------------------------ */
/* Shell commands                                                     */
/* ------------------------------------------------------------------ */

static int cmd_unpair_input(const struct shell *sh, size_t argc,
			    char **argv)
{
	shell_print(sh, "removing input keyboard bond...");
	return input_keyboard_unpair();
}

static int slot_from_arg(const struct shell *sh, const char *arg)
{
	char c = arg[0];

	if (c >= 'a' && c <= 'z') {
		c -= 'a' - 'A';
	}
	if (c < 'A' || c >= 'A' + HOST_SLOT_COUNT) {
		shell_error(sh, "slot must be A, B or C");
		return -EINVAL;
	}
	return c - 'A';
}

static int cmd_repair(const struct shell *sh, size_t argc, char **argv)
{
	int slot;

	if (argc < 2) {
		shell_error(sh, "usage: btrouter repair <A|B|C>");
		return -EINVAL;
	}
	slot = slot_from_arg(sh, argv[1]);
	if (slot < 0) {
		return slot;
	}

	shell_print(sh, "slot %c: dropping bond and taking a new "
			"address...", 'A' + slot);
	shell_print(sh, "then pair from that Mac's Bluetooth settings; "
			"remove the old 'btrouter' entry there if present.");

	repair_slot(slot);
	return 0;
}

static int cmd_restart_input(const struct shell *sh, size_t argc,
			     char **argv)
{
	shell_print(sh, "restarting input keyboard connection...");
	return input_keyboard_start();
}

/*
 * No argument: show the passkey btrouter generated for pairing with
 * the keyboard - type it on that keyboard. With an argument: submit a
 * passkey a host displayed, for when typing it is impractical.
 */
static int cmd_passkey(const struct shell *sh, size_t argc, char **argv)
{
	unsigned int passkey;

	if (argc < 2) {
		if (input_keyboard_last_passkey(&passkey) == 0) {
			shell_print(sh, "%06u", passkey);
			shell_print(sh, "(type this on the keyboard being "
					"paired, then press Enter)");
		} else {
			shell_print(sh, "no keyboard passkey yet");
		}
		return 0;
	}

	if (!output_keyboard_passkey_pending()) {
		shell_warn(sh, "no host passkey request pending");
		return -EINVAL;
	}
	return output_keyboard_passkey_submit(atoi(argv[1]));
}

static int cmd_select(const struct shell *sh, size_t argc, char **argv)
{
	char slot;

	if (argc < 2) {
		shell_error(sh, "usage: btrouter select <A|B|C>");
		return -EINVAL;
	}

	slot = argv[1][0];
	if (slot >= 'a' && slot <= 'z') {
		slot -= 'a' - 'A';
	}
	if (slot < 'A' || slot > 'C') {
		shell_error(sh, "slot must be A, B or C");
		return -EINVAL;
	}

	router_select_slot(slot - 'A');
	shell_print(sh, "selected host %c", slot);
	return 0;
}

static int cmd_keymap(const struct shell *sh, size_t argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "on") == 0) {
		router_set_keymap_enabled(true);
	} else if (argc >= 2 && strcmp(argv[1], "off") == 0) {
		router_set_keymap_enabled(false);
	}
	shell_print(sh, "keymap: %s",
		    router_keymap_enabled() ? "on" : "off");
	shell_print(sh, "  CapsLock -> LeftControl, Command <-> Option");
	return 0;
}

struct bond_dump {
	const struct shell *sh;
	uint8_t id;
};

static void bond_dump_cb(const struct bt_bond_info *info, void *user_data)
{
	struct bond_dump *dump = user_data;
	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(&info->addr, addr_str, sizeof(addr_str));
	shell_print(dump->sh, "  id %u bond: %s", dump->id, addr_str);
}

/* Cross-check the slot table against the bonds the stack actually has. */
/*
 * No argument: sweep every LED once. With arguments, hold one LED on
 * so the wiring can be traced at leisure:  btrouter leds A blue
 */
static int cmd_leds(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const pins[2][HOST_SLOT_COUNT] = {
		{ "D3", "D4", "D5" },	/* green */
		{ "D7", "D8", "D9" },	/* blue  */
	};
	int slot;
	bool blue;

	if (argc < 2) {
		shell_print(sh, "lighting each LED for 1.2 s, in order:");
		shell_print(sh, "  D3 D4 D5 (green) then D7 D8 D9 (blue)");
		leds_selftest();
		return 0;
	}

	if (strcmp(argv[1], "off") == 0) {
		leds_hold_clear();
		shell_print(sh, "back to the normal display");
		return 0;
	}

	if (strcmp(argv[1], "dump") == 0) {
		leds_dump();
		shell_print(sh, "see the log lines above");
		return 0;
	}

	if (strcmp(argv[1], "none") == 0) {
		leds_hold_none();
		shell_print(sh, "all LEDs driven low - anything still lit "
				"is not wired to us");
		return 0;
	}

	if (strcmp(argv[1], "all") == 0) {
		leds_hold_all();
		shell_print(sh, "all six LEDs on - "
				"'btrouter leds off' to stop");
		return 0;
	}

	slot = slot_from_arg(sh, argv[1]);
	if (slot < 0) {
		return slot;
	}
	blue = (argc >= 3 && strcmp(argv[2], "blue") == 0);

	leds_hold(slot, blue);
	shell_print(sh, "holding %s (%s, slot %c) on - "
			"'btrouter leds off' to stop",
		    pins[blue][slot], blue ? "blue" : "green", 'A' + slot);
	return 0;
}

static int cmd_bonds(const struct shell *sh, size_t argc, char **argv)
{
	bt_addr_le_t ids[CONFIG_BT_ID_MAX];
	size_t count = ARRAY_SIZE(ids);
	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_id_get(ids, &count);
	for (size_t i = 0; i < count; i++) {
		struct bond_dump dump = { .sh = sh, .id = i };

		bt_addr_le_to_str(&ids[i], addr_str, sizeof(addr_str));
		shell_print(sh, "identity %u: %s%s", (unsigned int)i,
			    addr_str, i == 0 ? "  (keyboard side)" : "");
		bt_foreach_bond(i, bond_dump_cb, &dump);
	}

	shell_print(sh, "slot table:");
	for (uint8_t s = 0; s < HOST_SLOT_COUNT; s++) {
		const bt_addr_le_t *a = host_slots_addr(s);

		if (a != NULL) {
			bt_addr_le_to_str(a, addr_str, sizeof(addr_str));
			shell_print(sh, "  slot %c -> %s", 'A' + s,
				    addr_str);
		} else {
			shell_print(sh, "  slot %c -> (not paired)",
				    'A' + s);
		}
	}
	return 0;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	const bt_addr_le_t *host = output_keyboard_host_addr();
	char addr_str[BT_ADDR_LE_STR_LEN];

	shell_print(sh, "input keyboard : %s",
		    input_keyboard_state_name());

	if (host != NULL) {
		bt_addr_le_to_str(host, addr_str, sizeof(addr_str));
		shell_print(sh, "output host    : connected %s%s",
			    addr_str,
			    output_keyboard_ready() ? " (ready)" :
						      " (securing)");
	} else {
		shell_print(sh, "output host    : %s",
			    output_keyboard_advertising() ?
				    "advertising" : "not advertising");
	}
	shell_print(sh, "forwarding     : %s",
		    (input_keyboard_ready() && output_keyboard_ready()) ?
			    "active" : "inactive");
	shell_print(sh, "keymap         : %s",
		    router_keymap_enabled() ? "on" : "off");
	shell_print(sh, "router state   : %s", router_state_name());
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		shell_print(sh, "  slot %c       : %-12s%s", 'A' + i,
			    output_keyboard_slot_connected(i) ? "connected" :
			    host_slots_is_paired(i) ? "paired (down)" : "-",
			    i == output_keyboard_active_slot() ?
				    "<- selected" : "");
	}
	return 0;
}

static int cmd_testkeys(const struct shell *sh, size_t argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "on") == 0) {
		testkeys_enabled = true;
		k_work_schedule(&test_press_work, K_NO_WAIT);
	} else if (argc >= 2 && strcmp(argv[1], "off") == 0) {
		testkeys_enabled = false;
	}
	shell_print(sh, "test key sender: %s",
		    testkeys_enabled ? "on" : "off");
	return 0;
}

/*
 * Reboot into the Adafruit UF2 bootloader (same as double-tapping the
 * reset button): 0x57 in GPREGRET is the bootloader's DFU_MAGIC_UF2.
 */
static int cmd_dfu(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "rebooting into UF2 bootloader...");
	nrf_power_gpregret_set(NRF_POWER, 0, 0x57);
	k_msleep(100);
	sys_reboot(SYS_REBOOT_COLD);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(btrouter_cmds,
	SHELL_CMD(status, NULL,
		  "Show input/output link state",
		  cmd_status),
	SHELL_CMD(unpair-input, NULL,
		  "Remove the input keyboard bond and rescan",
		  cmd_unpair_input),
	SHELL_CMD(leds, NULL,
		  "Sweep the status LEDs; 'leds <A|B|C> [blue]' holds one "
		  "on, 'leds off' returns to normal",
		  cmd_leds),
	SHELL_CMD(bonds, NULL,
		  "List BLE bonds per identity and the slot table",
		  cmd_bonds),
	SHELL_CMD(select, NULL,
		  "Select a host slot (A|B|C), as the buttons do",
		  cmd_select),
	SHELL_CMD(keymap, NULL,
		  "Toggle keymap translation (on|off)",
		  cmd_keymap),
	SHELL_CMD(passkey, NULL,
		  "Show the keyboard pairing passkey; with an argument, "
		  "submit a host's passkey",
		  cmd_passkey),
	SHELL_CMD(repair, NULL,
		  "Re-pair one host slot (A|B|C): drops its bond and "
		  "takes a fresh address",
		  cmd_repair),
	SHELL_CMD(restart-input, NULL,
		  "Drop and re-establish the input keyboard link",
		  cmd_restart_input),
	SHELL_CMD(testkeys, NULL,
		  "Toggle the periodic test key sender (on|off)",
		  cmd_testkeys),
	SHELL_CMD(dfu, NULL,
		  "Reboot into the UF2 bootloader for flashing",
		  cmd_dfu),
	SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(btrouter, &btrouter_cmds, "btrouter control", NULL);

/* ------------------------------------------------------------------ */

int main(void)
{
	int err;

	LOG_INF("btrouter boot (milestone 4: keymap)");

	router_init(on_switch_requested);
	leds_init();
	buttons_init(on_button_slot, on_button_repair, on_button_kbd_pair);

	err = output_keyboard_init(on_host_ready);
	if (err) {
		LOG_ERR("output_keyboard_init failed (err %d)", err);
		return err;
	}

	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("bt_enable failed (err %d)", err);
		return err;
	}

	err = settings_load();
	if (err) {
		LOG_ERR("settings_load failed (err %d)", err);
	}

	/* Our identity address must stay stable across reboots, or bonded
	 * keyboards will refuse to reconnect. Log it for verification. */
	bt_addr_le_t ids[CONFIG_BT_ID_MAX];
	size_t id_count = ARRAY_SIZE(ids);
	char id_str[BT_ADDR_LE_STR_LEN];

	bt_id_get(ids, &id_count);
	for (size_t i = 0; i < id_count; i++) {
		bt_addr_le_to_str(&ids[i], id_str, sizeof(id_str));
		LOG_INF("[bt] identity %u: %s", (unsigned int)i, id_str);
	}

	bt_conn_auth_info_cb_register(&auth_info_cb);

	host_slots_init();

	input_keyboard_init(on_input_report);
	input_keyboard_start();

	/* resume on the slot that was selected before the reboot */
	router_select_slot(host_slots_current());
	leds_set_selected(host_slots_current());

	/*
	 * With nothing paired yet there would be no way in: offer the
	 * selected slot so a first host can be paired out of the box.
	 */
	if (!host_slots_is_paired(host_slots_current())) {
		output_keyboard_set_pairing_slot(host_slots_current());
		leds_set_pairing(host_slots_current(), true);
	}

	output_keyboard_start();
	return 0;
}
