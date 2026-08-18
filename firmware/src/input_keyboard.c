#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/settings/settings.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>

#include <bluetooth/scan.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/hogp.h>

#include "input_keyboard.h"
#include "output_keyboard.h"

LOG_MODULE_REGISTER(input, LOG_LEVEL_INF);

#define MAX_CANDIDATES     8
#define CANDIDATE_NAME_LEN 24
#define RECONNECT_DELAY_MS 1000
#define SCAN_WINDOW_MS     (CONFIG_BTROUTER_SCAN_WINDOW_SECONDS * 1000)

/* GAP appearance: Keyboard (HID subtype) */
#define APPEARANCE_HID_KEYBOARD 961

enum input_state {
	INPUT_IDLE,
	INPUT_SCAN_RECONNECT,   /* bonded keyboard exists, waiting for it */
	INPUT_SCAN_DISCOVERY,   /* no bond, collecting pairing candidates */
	INPUT_CONNECTING,
	INPUT_DISCOVERING,      /* connected, GATT discovery / subscribe  */
	INPUT_READY,            /* input reports flowing                  */
};

struct candidate {
	bt_addr_le_t addr;
	int8_t rssi;
	char name[CANDIDATE_NAME_LEN];
};

static enum input_state state = INPUT_IDLE;
static input_report_cb_t report_cb;
static struct bt_conn *kbd_conn;
static struct bt_hogp hogp;

/*
 * Address of the paired input keyboard. Persisted separately from the
 * bond list because that list also holds the output-side hosts (Macs);
 * connecting to those as a central would fight with our own peripheral
 * role for the same link.
 */
static bool have_bond;
static bt_addr_le_t bond_addr;

#define KBD_ADDR_KEY "btrouter/kbd_addr"

static int kbd_addr_set(const char *name, size_t len,
			settings_read_cb read_cb, void *cb_arg)
{
	if (len != sizeof(bond_addr)) {
		return -EINVAL;
	}
	if (read_cb(cb_arg, &bond_addr, sizeof(bond_addr)) < 0) {
		return -EIO;
	}
	have_bond = true;
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(btrouter_kbd, "btrouter/kbd_addr", NULL,
			       kbd_addr_set, NULL, NULL);

static void kbd_addr_save(const bt_addr_le_t *addr)
{
	bt_addr_le_copy(&bond_addr, addr);
	have_bond = true;

	int err = settings_save_one(KBD_ADDR_KEY, addr, sizeof(*addr));

	if (err) {
		LOG_ERR("[input] failed to persist keyboard address "
			"(err %d)", err);
	}
}

static struct candidate candidates[MAX_CANDIDATES];
static size_t candidate_count;

/* Previous boot-format report, for press/release diff logging */
static uint8_t prev_report[8];
static bool prev_valid;

static void discovery_window_expired(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(discovery_window_work, discovery_window_expired);

static void restart_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(restart_work, restart_fn);

/* ------------------------------------------------------------------ */
/* Report decoding / logging                                          */
/* ------------------------------------------------------------------ */

static const char *key_name(uint8_t usage)
{
	static const char *const named[] = {
		[0x28] = "Enter",     [0x29] = "Esc",     [0x2A] = "Backspace",
		[0x2B] = "Tab",       [0x2C] = "Space",   [0x2D] = "-",
		[0x2E] = "=",         [0x2F] = "[",       [0x30] = "]",
		[0x31] = "\\",        [0x33] = ";",       [0x34] = "'",
		[0x35] = "`",         [0x36] = ",",       [0x37] = ".",
		[0x38] = "/",         [0x39] = "CapsLock",
		[0x4F] = "Right",     [0x50] = "Left",
		[0x51] = "Down",      [0x52] = "Up",
	};
	static char buf[8];

	if (usage >= 0x04 && usage <= 0x1D) {           /* a-z */
		buf[0] = 'a' + (usage - 0x04);
		buf[1] = '\0';
		return buf;
	}
	if (usage >= 0x1E && usage <= 0x26) {           /* 1-9 */
		buf[0] = '1' + (usage - 0x1E);
		buf[1] = '\0';
		return buf;
	}
	if (usage == 0x27) {
		return "0";
	}
	if (usage >= 0x3A && usage <= 0x45) {           /* F1-F12 */
		snprintk(buf, sizeof(buf), "F%u", usage - 0x39);
		return buf;
	}
	if (usage < ARRAY_SIZE(named) && named[usage] != NULL) {
		return named[usage];
	}
	snprintk(buf, sizeof(buf), "0x%02x", usage);
	return buf;
}

static const char *const mod_names[8] = {
	"LCtrl", "LShift", "LAlt", "LGui",
	"RCtrl", "RShift", "RAlt", "RGui",
};

static bool report_has_key(const uint8_t *keys, uint8_t usage)
{
	for (int i = 0; i < 6; i++) {
		if (keys[i] == usage) {
			return true;
		}
	}
	return false;
}

/*
 * Normalize a received input report to boot format for logging.
 * Mirrors router.c's normalize(); see there for the layouts.
 */
static bool normalize_report(const uint8_t *data, size_t len,
			     uint8_t out[8])
{
	if (len == 8) {
		memcpy(out, data, 8);
		return true;
	}
	if (len == 7) {
		out[0] = data[0];
		out[1] = 0;
		memcpy(&out[2], &data[1], 6);
		return true;
	}
	return false;
}

/* Diff-log a report normalized to boot format. */
static void log_report(uint8_t report_id, const uint8_t *data, size_t len)
{
	uint8_t boot[8];

	if (!IS_ENABLED(CONFIG_BTROUTER_LOG_REPORTS)) {
		return;
	}

	LOG_HEXDUMP_INF(data, len, "[input] report raw");

	if (!normalize_report(data, len, boot)) {
		LOG_WRN("[input] report id=%u len=%u is not boot-format, "
			"decode skipped", report_id, (unsigned int)len);
		return;
	}

	const uint8_t mods = boot[0];
	const uint8_t *keys = &boot[2];
	const uint8_t prev_mods = prev_valid ? prev_report[0] : 0;
	const uint8_t *prev_keys = &prev_report[2];

	for (int b = 0; b < 8; b++) {
		bool now = mods & BIT(b);
		bool was = prev_mods & BIT(b);

		if (now && !was) {
			LOG_INF("[input] modifier pressed:  %s", mod_names[b]);
		} else if (!now && was) {
			LOG_INF("[input] modifier released: %s", mod_names[b]);
		}
	}

	for (int i = 0; i < 6; i++) {
		uint8_t k = keys[i];

		if (k != 0 &&
		    (!prev_valid || !report_has_key(prev_keys, k))) {
			LOG_INF("[input] key pressed:  %s (0x%02x)",
				key_name(k), k);
		}
	}
	if (prev_valid) {
		for (int i = 0; i < 6; i++) {
			uint8_t k = prev_keys[i];

			if (k != 0 && !report_has_key(keys, k)) {
				LOG_INF("[input] key released: %s (0x%02x)",
					key_name(k), k);
			}
		}
	}

	memcpy(prev_report, boot, sizeof(prev_report));
	prev_valid = true;
}

/* ------------------------------------------------------------------ */
/* HOGP client                                                        */
/* ------------------------------------------------------------------ */

static uint8_t hogp_notify_cb(struct bt_hogp *hogp_obj,
			      struct bt_hogp_rep_info *rep,
			      uint8_t err, const uint8_t *data)
{
	if (err) {
		LOG_WRN("[input] report notification error: %u", err);
		return BT_GATT_ITER_CONTINUE;
	}
	if (data == NULL) {
		return BT_GATT_ITER_STOP;
	}

	uint8_t id = bt_hogp_rep_id(rep);
	size_t size = bt_hogp_rep_size(rep);

	log_report(id, data, size);

	if (report_cb != NULL) {
		report_cb(id, data, size);
	}
	return BT_GATT_ITER_CONTINUE;
}

static void hogp_ready_cb(struct bt_hogp *hogp_obj)
{
	struct bt_hogp_rep_info *rep = NULL;
	int subscribed = 0;

	LOG_INF("[input] hid service discovered (reports: %u, protocol "
		"mode: %s)", (unsigned int)bt_hogp_rep_count(hogp_obj),
		bt_hogp_pm_get(hogp_obj) == BT_HIDS_PM_BOOT ?
			"boot" : "report");

	while ((rep = bt_hogp_rep_next(hogp_obj, rep)) != NULL) {
		if (bt_hogp_rep_type(rep) !=
		    BT_HIDS_REPORT_TYPE_INPUT) {
			continue;
		}
		int err = bt_hogp_rep_subscribe(hogp_obj, rep,
						hogp_notify_cb);
		if (err) {
			LOG_ERR("[input] subscribe failed on report id=%u "
				"(err %d)", bt_hogp_rep_id(rep), err);
		} else {
			subscribed++;
			LOG_INF("[input] report subscribed (id=%u size=%u)",
				bt_hogp_rep_id(rep),
				(unsigned int)bt_hogp_rep_size(rep));
		}
	}

	if (subscribed == 0) {
		LOG_ERR("[input] no input reports found, disconnecting");
		bt_conn_disconnect(bt_hogp_conn(hogp_obj),
				   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}

	prev_valid = false;
	state = INPUT_READY;
}

static void hogp_prep_error_cb(struct bt_hogp *hogp_obj, int err)
{
	LOG_ERR("[input] hogp preparation failed (err %d), disconnecting",
		err);
	bt_conn_disconnect(bt_hogp_conn(hogp_obj),
			   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void hogp_pm_update_cb(struct bt_hogp *hogp_obj)
{
	LOG_INF("[input] protocol mode changed: %s",
		bt_hogp_pm_get(hogp_obj) == BT_HIDS_PM_BOOT ?
			"boot" : "report");
}

/* ------------------------------------------------------------------ */
/* GATT discovery                                                     */
/* ------------------------------------------------------------------ */

static void discovery_completed(struct bt_gatt_dm *dm, void *context)
{
	int err;

	err = bt_hogp_handles_assign(dm, &hogp);
	bt_gatt_dm_data_release(dm);
	if (err) {
		LOG_ERR("[input] hogp handle assign failed (err %d)", err);
		bt_conn_disconnect(kbd_conn,
				   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
	/* hogp_ready_cb fires once CCC/report meta reads finish */
}

static void discovery_service_not_found(struct bt_conn *conn, void *context)
{
	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str,
			  sizeof(addr_str));
	LOG_WRN("[input] %s has no HID service: not our keyboard",
		addr_str);

	/*
	 * Not the keyboard, so stop treating it as such. Host slots
	 * record their own addresses when they pair, so nothing needs
	 * to be remembered here.
	 */
	if (have_bond &&
	    bt_addr_le_cmp(bt_conn_get_dst(conn), &bond_addr) == 0) {
		settings_delete(KBD_ADDR_KEY);
		have_bond = false;
	}

	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void discovery_error(struct bt_conn *conn, int err, void *context)
{
	LOG_ERR("[input] gatt discovery failed (err %d)", err);
	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static const struct bt_gatt_dm_cb discovery_cb = {
	.completed = discovery_completed,
	.service_not_found = discovery_service_not_found,
	.error_found = discovery_error,
};

static void start_gatt_discovery(struct bt_conn *conn)
{
	int err;

	state = INPUT_DISCOVERING;
	err = bt_gatt_dm_start(conn, BT_UUID_HIDS, &discovery_cb, NULL);
	if (err) {
		LOG_ERR("[input] failed to start discovery (err %d)", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

/* ------------------------------------------------------------------ */
/* Scanning                                                           */
/* ------------------------------------------------------------------ */

static void candidate_add(const struct bt_scan_device_info *info,
			  const char *name)
{
	const bt_addr_le_t *addr = info->recv_info->addr;

	for (size_t i = 0; i < candidate_count; i++) {
		if (bt_addr_le_cmp(&candidates[i].addr, addr) == 0) {
			candidates[i].rssi = info->recv_info->rssi;
			if (name[0] != '\0') {
				strncpy(candidates[i].name, name,
					CANDIDATE_NAME_LEN - 1);
			}
			return;
		}
	}
	if (candidate_count >= MAX_CANDIDATES) {
		return;
	}

	struct candidate *c = &candidates[candidate_count++];

	bt_addr_le_copy(&c->addr, addr);
	c->rssi = info->recv_info->rssi;
	strncpy(c->name, name, CANDIDATE_NAME_LEN - 1);
	c->name[CANDIDATE_NAME_LEN - 1] = '\0';

	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));
	LOG_INF("[input] keyboard discovered: %s \"%s\" rssi=%d",
		addr_str, c->name[0] ? c->name : "?", c->rssi);
}

static bool parse_name_ad(struct bt_data *data, void *user_data)
{
	char *name = user_data;

	if (data->type == BT_DATA_NAME_COMPLETE ||
	    data->type == BT_DATA_NAME_SHORTENED) {
		size_t len = MIN(data->data_len, CANDIDATE_NAME_LEN - 1);

		memcpy(name, data->data, len);
		name[len] = '\0';
		return false;
	}
	return true;
}

static void scan_filter_match(struct bt_scan_device_info *info,
			      struct bt_scan_filter_match *match,
			      bool connectable)
{
	if (!connectable) {
		return;
	}

	if (state != INPUT_SCAN_DISCOVERY) {
		return;
	}

	char name[CANDIDATE_NAME_LEN] = "";

	if (info->adv_data != NULL) {
		/* bt_data_parse consumes the buffer: work on a clone */
		struct net_buf_simple clone;

		net_buf_simple_clone(info->adv_data, &clone);
		bt_data_parse(&clone, parse_name_ad, name);
	}
	candidate_add(info, name);
}

static void scan_connecting_error(struct bt_scan_device_info *info)
{
	LOG_WRN("[input] connection attempt failed, rescanning");
	k_work_schedule(&restart_work, K_MSEC(RECONNECT_DELAY_MS));
}

static void scan_connecting(struct bt_scan_device_info *info,
			    struct bt_conn *conn)
{
	state = INPUT_CONNECTING;
	kbd_conn = bt_conn_ref(conn);
}

BT_SCAN_CB_INIT(scan_cb, scan_filter_match, NULL,
		scan_connecting_error, scan_connecting);

/*
 * Temporary diagnostics: log every nearby advertisement while we are
 * scanning, so reconnect problems (wrong address type, no advertising
 * at all, directed advertising) are visible on the console.
 */
static void diag_scan_recv(const struct bt_le_scan_recv_info *info,
			   struct net_buf_simple *buf)
{
	static bt_addr_le_t seen[24];
	static size_t seen_count;

	if (state != INPUT_SCAN_RECONNECT &&
	    state != INPUT_SCAN_DISCOVERY) {
		return;
	}
	if (info->rssi < -70) {	/* only devices that are actually close */
		return;
	}

	/* log each address only on first sighting */
	for (size_t i = 0; i < seen_count; i++) {
		if (bt_addr_le_cmp(&seen[i], info->addr) == 0) {
			return;
		}
	}
	if (seen_count < ARRAY_SIZE(seen)) {
		bt_addr_le_copy(&seen[seen_count++], info->addr);
	}

	char addr_str[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(info->addr, addr_str, sizeof(addr_str));
	LOG_INF("[diag] new adv %s type=%u props=0x%02x rssi=%d len=%u",
		addr_str, info->adv_type, info->adv_props, info->rssi,
		buf->len);
	if (info->rssi >= -50 && buf->len > 0) {
		LOG_HEXDUMP_INF(buf->data, buf->len, "[diag] ad data");
	}
}

static struct bt_le_scan_cb diag_scan_cb = {
	.recv = diag_scan_recv,
};

/*
 * Reconnection uses the controller's filter accept list with a
 * persistent auto-connect initiator instead of scan-then-connect.
 * Bonded keyboards send only short reconnect advertising bursts; by the
 * time a scan callback has stopped scanning and started an initiator,
 * the burst is over and the connection times out (0x3e). The armed
 * initiator answers the first advertising packet immediately.
 */
static int start_reconnect(void)
{
	char addr_str[BT_ADDR_LE_STR_LEN];
	int err;

	bt_le_filter_accept_list_clear();
	err = bt_le_filter_accept_list_add(&bond_addr);
	if (err) {
		LOG_ERR("[input] accept list add failed (err %d)", err);
		return err;
	}

	err = bt_conn_le_create_auto(BT_CONN_LE_CREATE_CONN_AUTO,
				     BT_LE_CONN_PARAM_DEFAULT);
	if (err && err != -EALREADY) {
		LOG_ERR("[input] auto-connect arm failed (err %d)", err);
		return err;
	}

	state = INPUT_SCAN_RECONNECT;
	bt_addr_le_to_str(&bond_addr, addr_str, sizeof(addr_str));
	LOG_INF("[input] auto-connect armed for keyboard %s", addr_str);
	return 0;
}

static int start_discovery_scan(void)
{
	static const struct bt_uuid_16 hids_uuid = BT_UUID_INIT_16(
		BT_UUID_HIDS_VAL);
	static const uint16_t appearance = APPEARANCE_HID_KEYBOARD;
	int err;

	candidate_count = 0;

	bt_scan_filter_remove_all();
	err = bt_scan_filter_add(BT_SCAN_FILTER_TYPE_UUID, &hids_uuid);
	if (err) {
		return err;
	}
	err = bt_scan_filter_add(BT_SCAN_FILTER_TYPE_APPEARANCE,
				 &appearance);
	if (err) {
		return err;
	}
	/* match_all=false: either HIDS UUID or keyboard appearance */
	err = bt_scan_filter_enable(BT_SCAN_UUID_FILTER |
				    BT_SCAN_APPEARANCE_FILTER, false);
	if (err) {
		return err;
	}
	bt_scan_update_connect_if_match(false);

	/*
	 * Passive scanning: an active scan sends scan requests, which
	 * needs the same TX resources as our peripheral advertising and
	 * makes bt_le_adv_start() fail with -EACCES for the whole scan
	 * window. Names then come from the advertising data only, which
	 * is enough to list candidates.
	 */
	err = bt_scan_start(BT_SCAN_TYPE_SCAN_PASSIVE);
	if (err) {
		return err;
	}

	state = INPUT_SCAN_DISCOVERY;
	k_work_schedule(&discovery_window_work, K_MSEC(SCAN_WINDOW_MS));
	LOG_INF("[input] scanning (discovery, %u s window)",
		CONFIG_BTROUTER_SCAN_WINDOW_SECONDS);
	return 0;
}

static void discovery_window_expired(struct k_work *work)
{
	if (state != INPUT_SCAN_DISCOVERY) {
		return;
	}

	bt_scan_stop();

	if (candidate_count == 1) {
		char addr_str[BT_ADDR_LE_STR_LEN];
		int err;

		bt_addr_le_to_str(&candidates[0].addr, addr_str,
				  sizeof(addr_str));
		LOG_INF("[input] single candidate %s \"%s\", connecting",
			addr_str, candidates[0].name);

		state = INPUT_CONNECTING;
		err = bt_conn_le_create(&candidates[0].addr,
					BT_CONN_LE_CREATE_CONN,
					BT_LE_CONN_PARAM_DEFAULT,
					&kbd_conn);
		if (err) {
			LOG_ERR("[input] connect failed (err %d)", err);
			k_work_schedule(&restart_work,
					K_MSEC(RECONNECT_DELAY_MS));
		}
		return;
	}

	if (candidate_count > 1) {
		LOG_WRN("[input] %u HID keyboards visible, refusing to "
			"auto-connect:", (unsigned int)candidate_count);
		for (size_t i = 0; i < candidate_count; i++) {
			char addr_str[BT_ADDR_LE_STR_LEN];

			bt_addr_le_to_str(&candidates[i].addr, addr_str,
					  sizeof(addr_str));
			LOG_WRN("[input]   %s \"%s\" rssi=%d", addr_str,
				candidates[i].name[0] ?
					candidates[i].name : "?",
				candidates[i].rssi);
		}
		LOG_WRN("[input] leave only one keyboard in pairing mode; "
			"rescanning");
	} else {
		LOG_INF("[input] no keyboard found, rescanning");
	}

	k_work_schedule(&restart_work, K_MSEC(RECONNECT_DELAY_MS));
}

/* ------------------------------------------------------------------ */
/* Connection lifecycle                                               */
/* ------------------------------------------------------------------ */

struct bond_scan {
	bool stored_found;	/* the persisted address still has a bond */
	size_t candidates;	/* bonds that are not an output host     */
	bt_addr_le_t candidate;
};

static void bond_check_visitor(const struct bt_bond_info *info,
			       void *user_data)
{
	struct bond_scan *scan = user_data;

	if (have_bond && bt_addr_le_cmp(&info->addr, &bond_addr) == 0) {
		scan->stored_found = true;
	}
	if (!output_keyboard_is_host(&info->addr)) {
		scan->candidates++;
		bt_addr_le_copy(&scan->candidate, &info->addr);
	}
}

static void refresh_bond(void)
{
	struct bond_scan scan = { 0 };

	bt_foreach_bond(BT_ID_DEFAULT, bond_check_visitor, &scan);

	if (have_bond && scan.stored_found) {
		return;
	}
	if (have_bond) {
		LOG_WRN("[input] stored keyboard address has no bond");
		have_bond = false;
	}

	/*
	 * Recover the keyboard address from the bond list when it was
	 * never persisted (bonded by an older firmware): anything that
	 * is not a known output host is a candidate. With several
	 * candidates we try them all - a peer without a HID service is
	 * marked as a host in discovery_service_not_found(), so the
	 * ambiguity resolves itself after at most one wrong attempt.
	 */
	if (scan.candidates >= 1) {
		char addr_str[BT_ADDR_LE_STR_LEN];

		bt_addr_le_to_str(&scan.candidate, addr_str,
				  sizeof(addr_str));
		LOG_INF("[input] trying bonded peer as keyboard: %s (%u "
			"candidate%s)", addr_str,
			(unsigned int)scan.candidates,
			scan.candidates == 1 ? "" : "s");
		bt_addr_le_copy(&bond_addr, &scan.candidate);
		have_bond = true;
	}
}

/*
 * Pairing UI toward the keyboard: our console is the "display" for
 * passkey pairing. Registered per-connection (overlay) so that pairing
 * toward Macs on the peripheral side stays Just Works.
 */
/*
 * Kept so `btrouter passkey` can show it again: the line below is
 * easily lost in the surrounding log, and the pairing window is short.
 */
static unsigned int last_passkey;
static bool last_passkey_valid;

static void auth_passkey_display(struct bt_conn *conn, unsigned int passkey)
{
	last_passkey = passkey;
	last_passkey_valid = true;

	LOG_INF("[input] ======================================");
	LOG_INF("[input]   PASSKEY: %06u", passkey);
	LOG_INF("[input]   type it on the keyboard + Enter");
	LOG_INF("[input]   (shown again by: btrouter passkey)");
	LOG_INF("[input] ======================================");
}

int input_keyboard_last_passkey(unsigned int *passkey)
{
	if (!last_passkey_valid) {
		return -ENOENT;
	}
	*passkey = last_passkey;
	return 0;
}

static void auth_cancel(struct bt_conn *conn)
{
	LOG_WRN("[input] pairing cancelled by peer");
}

/*
 * Passkey Entry toward the keyboard needs a display we do not have -
 * the console only works while USB is attached. Default to claiming no
 * IO at all, which makes the pairing Just Works: physically holding
 * the buttons to enter pairing mode is what authorises it.
 */
static struct bt_conn_auth_cb kbd_auth_cb_no_io = {
	.cancel = auth_cancel,
};

/* Fallback for keyboards that insist on an authenticated pairing. */
static struct bt_conn_auth_cb kbd_auth_cb_display = {
	.passkey_display = auth_passkey_display,
	.cancel = auth_cancel,
};

static struct bt_conn_auth_cb *kbd_auth_cb = &kbd_auth_cb_no_io;

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	struct bt_conn_info info;
	char addr_str[BT_ADDR_LE_STR_LEN];

	/* peripheral-side (Mac) connections belong to output_keyboard */
	if (bt_conn_get_info(conn, &info) != 0 ||
	    info.role != BT_CONN_ROLE_CENTRAL) {
		return;
	}

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str,
			  sizeof(addr_str));

	if (conn_err) {
		LOG_WRN("[input] failed to connect to %s (err %u)",
			addr_str, conn_err);
		if (kbd_conn != NULL && conn == kbd_conn) {
			bt_conn_unref(kbd_conn);
			kbd_conn = NULL;
		}
		/* re-arm auto-connect / rescan */
		k_work_schedule(&restart_work, K_MSEC(RECONNECT_DELAY_MS));
		return;
	}

	if (kbd_conn == NULL) {
		kbd_conn = bt_conn_ref(conn);
	}
	LOG_INF("[input] connected: %s", addr_str);

	bt_conn_auth_cb_overlay(conn, kbd_auth_cb);

	int err = bt_conn_set_security(conn, BT_SECURITY_L2);

	if (err) {
		LOG_ERR("[input] failed to raise security (err %d)", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	if (conn != kbd_conn) {
		return;
	}

	LOG_INF("[input] disconnected (reason 0x%02x)", reason);

	/* never leave keys held on the host when the keyboard vanishes */
	if (report_cb != NULL) {
		report_cb(0, NULL, 0);
	}

	if (bt_hogp_assign_check(&hogp)) {
		bt_hogp_release(&hogp);
	}
	bt_conn_unref(kbd_conn);
	kbd_conn = NULL;
	prev_valid = false;
	state = INPUT_IDLE;

	k_work_schedule(&restart_work, K_MSEC(RECONNECT_DELAY_MS));
}

static void security_changed(struct bt_conn *conn, bt_security_t level,
			     enum bt_security_err err)
{
	if (conn != kbd_conn) {
		return;
	}

	if (err != BT_SECURITY_ERR_SUCCESS) {
		/*
		 * Some keyboards refuse an unauthenticated pairing. Fall
		 * back to Passkey Entry, which needs the console to read
		 * the digits from - hence the log telling the user so.
		 */
		if (err == BT_SECURITY_ERR_AUTH_REQUIREMENT &&
		    kbd_auth_cb == &kbd_auth_cb_no_io) {
			kbd_auth_cb = &kbd_auth_cb_display;
			LOG_WRN("[input] keyboard requires an authenticated "
				"pairing; retrying with passkey entry - "
				"watch this console for the 6 digits");
			bt_conn_disconnect(conn,
					   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			return;
		}

		LOG_ERR("[input] security failed (err %d); if the keyboard "
			"lost its bond, run 'btrouter unpair-input'", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
		return;
	}

	LOG_INF("[input] security established (level %d)", level);

	/* remember which peer is the keyboard (vs. the output hosts) */
	if (!have_bond ||
	    bt_addr_le_cmp(bt_conn_get_dst(conn), &bond_addr) != 0) {
		kbd_addr_save(bt_conn_get_dst(conn));
	}

	start_gatt_discovery(conn);
}

BT_CONN_CB_DEFINE(input_conn_cb) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

static void restart_fn(struct k_work *work)
{
	input_keyboard_start();
}

int input_keyboard_init(input_report_cb_t cb)
{
	struct bt_scan_init_param scan_param = {
		.connect_if_match = false,
	};
	struct bt_hogp_init_params hogp_params = {
		.ready_cb = hogp_ready_cb,
		.prep_error_cb = hogp_prep_error_cb,
		.pm_update_cb = hogp_pm_update_cb,
	};

	report_cb = cb;
	bt_scan_init(&scan_param);
	bt_scan_cb_register(&scan_cb);
	bt_le_scan_cb_register(&diag_scan_cb);
	bt_hogp_init(&hogp, &hogp_params);
	return 0;
}

int input_keyboard_start(void)
{
	k_work_cancel_delayable(&discovery_window_work);
	bt_scan_stop();
	bt_conn_create_auto_stop();

	if (kbd_conn != NULL) {
		bt_conn_disconnect(kbd_conn,
				   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		/* restart continues from disconnected() */
		return 0;
	}

	refresh_bond();

	int err = have_bond ? start_reconnect()
			    : start_discovery_scan();
	if (err) {
		LOG_ERR("[input] failed to start scanning (err %d)", err);
		k_work_schedule(&restart_work, K_SECONDS(5));
	}
	return err;
}

const char *input_keyboard_state_name(void)
{
	switch (state) {
	case INPUT_IDLE:		return "idle";
	case INPUT_SCAN_RECONNECT:	return "waiting-for-keyboard";
	case INPUT_SCAN_DISCOVERY:	return "discovering";
	case INPUT_CONNECTING:		return "connecting";
	case INPUT_DISCOVERING:		return "gatt-discovery";
	case INPUT_READY:		return "ready";
	}
	return "?";
}

bool input_keyboard_ready(void)
{
	return state == INPUT_READY;
}

int input_keyboard_unpair(void)
{
	/* a fresh pairing attempt starts from Just Works again */
	kbd_auth_cb = &kbd_auth_cb_no_io;

	if (have_bond) {
		int err = bt_unpair(BT_ID_DEFAULT, &bond_addr);

		if (err) {
			LOG_ERR("[input] bt_unpair failed (err %d)", err);
			return err;
		}
		settings_delete(KBD_ADDR_KEY);
		have_bond = false;
		LOG_INF("[input] keyboard bond removed (host bonds kept)");
	} else {
		LOG_INF("[input] no keyboard bond stored");
	}
	return input_keyboard_start();
}
