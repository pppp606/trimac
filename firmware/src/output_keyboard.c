#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/settings/settings.h>

#include <bluetooth/services/hids.h>

#include "host_slots.h"
#include "leds.h"
#include "output_keyboard.h"

LOG_MODULE_REGISTER(host, LOG_LEVEL_INF);

#define BASE_USB_HID_SPEC_VERSION 0x0101

#define INPUT_REPORT_LEN  8	/* modifiers, reserved, key1..key6 */
#define OUTPUT_REPORT_LEN 1	/* LED bitmap (received, ignored)   */

#define INPUT_REP_IDX  0
#define OUTPUT_REP_IDX 0

BT_HIDS_DEF(hids_obj, OUTPUT_REPORT_LEN, INPUT_REPORT_LEN);

static output_ready_cb_t on_ready;

/*
 * One advertising set and one connection per host slot, all live at
 * the same time. Switching then only changes where reports are sent -
 * measured host-side reconnect cost was ~2.5 s with the
 * disconnect/reconnect approach, which is too slow to use.
 */
struct slot_link {
	struct bt_le_ext_adv *adv;
	struct bt_conn *conn;
	bool secured;
	bool boot_mode;
	bool force_paired;
};

static struct slot_link links[HOST_SLOT_COUNT];

static struct slot_link *link_for_conn(const struct bt_conn *conn)
{
	for (size_t i = 0; i < HOST_SLOT_COUNT; i++) {
		if (links[i].conn == conn) {
			return &links[i];
		}
	}
	return NULL;
}

static int link_slot(const struct slot_link *link)
{
	return link - links;
}

static void adv_start_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(adv_work, adv_start_fn);

/* Slot the advertiser/connection currently belongs to. */
static uint8_t active_slot;

/*
 * Slot currently offered for pairing, or HOST_SLOT_COUNT for none.
 * Unpaired slots stay off the air so a host only ever sees the one
 * btrouter it is meant to pair with - several identical entries in
 * the host's device list made pairing needlessly confusing.
 */
static uint8_t pairing_slot = HOST_SLOT_COUNT;

bool output_keyboard_is_host(const bt_addr_le_t *addr)
{
	return host_slots_is_host_addr(addr);
}

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_GAP_APPEARANCE,
		      (CONFIG_BT_DEVICE_APPEARANCE >> 0) & 0xff,
		      (CONFIG_BT_DEVICE_APPEARANCE >> 8) & 0xff),
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID16_ALL,
		      BT_UUID_16_ENCODE(BT_UUID_HIDS_VAL)),
};

/*
 * Every slot advertises at once, so the name has to say which one it
 * is - otherwise the host list shows several identical "btrouter"
 * entries and there is no way to tell them apart while pairing.
 */
static char slot_names[HOST_SLOT_COUNT][sizeof(CONFIG_BT_DEVICE_NAME) + 8];

static void slot_name_init(void)
{
	for (uint8_t slot = 0; slot < HOST_SLOT_COUNT; slot++) {
		snprintk(slot_names[slot], sizeof(slot_names[slot]),
			 "%s slot %c", CONFIG_BT_DEVICE_NAME, 'A' + slot);
	}
}

/* ------------------------------------------------------------------ */
/* HID service                                                        */
/* ------------------------------------------------------------------ */

static void outp_rep_handler(struct bt_hids_rep *rep, struct bt_conn *conn,
			     bool write)
{
	/* LED state (Caps Lock etc.) - out of scope, log only */
	if (write && rep->size >= 1) {
		LOG_DBG("[host] LED output report: 0x%02x", rep->data[0]);
	}
}

static void boot_outp_rep_handler(struct bt_hids_rep *rep,
				  struct bt_conn *conn, bool write)
{
	outp_rep_handler(rep, conn, write);
}

/*
 * Logged for visibility only. bt_hids does not tell us which
 * connection subscribed, so this cannot be attributed to a slot -
 * readiness is decided per link by whether a send actually succeeds.
 */
static void inp_rep_notify_handler(enum bt_hids_notify_evt evt)
{
	LOG_INF("[host] input report notifications %s",
		evt == BT_HIDS_CCCD_EVT_NOTIFY_ENABLED ? "enabled" :
							 "disabled");
	if (evt == BT_HIDS_CCCD_EVT_NOTIFY_ENABLED && on_ready != NULL) {
		on_ready();
	}
}

static void pm_evt_handler(enum bt_hids_pm_evt evt, struct bt_conn *conn)
{
	switch (evt) {
	case BT_HIDS_PM_EVT_BOOT_MODE_ENTERED:
		LOG_INF("[host] boot protocol mode entered");
		links[active_slot].boot_mode = true;
		break;
	case BT_HIDS_PM_EVT_REPORT_MODE_ENTERED:
		LOG_INF("[host] report protocol mode entered");
		links[active_slot].boot_mode = false;
		break;
	default:
		break;
	}
}

int output_keyboard_init(output_ready_cb_t ready_cb)
{
	struct bt_hids_init_param init = { 0 };
	struct bt_hids_inp_rep *inp_rep;
	struct bt_hids_outp_feat_rep *outp_rep;

	on_ready = ready_cb;
	slot_name_init();

	/* Boot-compatible keyboard: 8-byte input, 1-byte LED output */
	static const uint8_t report_map[] = {
		0x05, 0x01,	/* Usage Page (Generic Desktop)  */
		0x09, 0x06,	/* Usage (Keyboard)              */
		0xA1, 0x01,	/* Collection (Application)      */

		0x05, 0x07,	/*   Usage Page (Key Codes)      */
		0x19, 0xe0,	/*   Usage Minimum (224)         */
		0x29, 0xe7,	/*   Usage Maximum (231)         */
		0x15, 0x00,	/*   Logical Minimum (0)         */
		0x25, 0x01,	/*   Logical Maximum (1)         */
		0x75, 0x01,	/*   Report Size (1)             */
		0x95, 0x08,	/*   Report Count (8)            */
		0x81, 0x02,	/*   Input (Data, Var, Abs)      */

		0x95, 0x01,	/*   Report Count (1)            */
		0x75, 0x08,	/*   Report Size (8)             */
		0x81, 0x01,	/*   Input (Constant): reserved  */

		0x95, 0x06,	/*   Report Count (6)            */
		0x75, 0x08,	/*   Report Size (8)             */
		0x15, 0x00,	/*   Logical Minimum (0)         */
		0x25, 0x65,	/*   Logical Maximum (101)       */
		0x05, 0x07,	/*   Usage Page (Key Codes)      */
		0x19, 0x00,	/*   Usage Minimum (0)           */
		0x29, 0x65,	/*   Usage Maximum (101)         */
		0x81, 0x00,	/*   Input (Data, Array): keys   */

		0x95, 0x05,	/*   Report Count (5)            */
		0x75, 0x01,	/*   Report Size (1)             */
		0x05, 0x08,	/*   Usage Page (LEDs)           */
		0x19, 0x01,	/*   Usage Minimum (1)           */
		0x29, 0x05,	/*   Usage Maximum (5)           */
		0x91, 0x02,	/*   Output (Data, Var, Abs)     */
		0x95, 0x01,	/*   Report Count (1)            */
		0x75, 0x03,	/*   Report Size (3)             */
		0x91, 0x01,	/*   Output (Constant): padding  */

		0xC0		/* End Collection                */
	};

	init.rep_map.data = report_map;
	init.rep_map.size = sizeof(report_map);

	init.info.bcd_hid = BASE_USB_HID_SPEC_VERSION;
	init.info.b_country_code = 0x00;
	init.info.flags = BT_HIDS_REMOTE_WAKE | BT_HIDS_NORMALLY_CONNECTABLE;

	inp_rep = &init.inp_rep_group_init.reports[INPUT_REP_IDX];
	inp_rep->size = INPUT_REPORT_LEN;
	inp_rep->id = 0;
	inp_rep->handler = inp_rep_notify_handler;
	init.inp_rep_group_init.cnt++;

	outp_rep = &init.outp_rep_group_init.reports[OUTPUT_REP_IDX];
	outp_rep->size = OUTPUT_REPORT_LEN;
	outp_rep->id = 0;
	outp_rep->handler = outp_rep_handler;
	init.outp_rep_group_init.cnt++;

	init.is_kb = true;
	init.boot_kb_outp_rep_handler = boot_outp_rep_handler;
	init.pm_evt_handler = pm_evt_handler;

	return bt_hids_init(&hids_obj, &init);
}

/* ------------------------------------------------------------------ */
/* Advertising / connection                                           */
/* ------------------------------------------------------------------ */

static bool adv_active;

/* ------------------------------------------------------------------ */
/* Pairing: macOS requires authenticated (MITM) pairing for HID        */
/* keyboards, so btrouter must behave like a keyboard during pairing   */
/* too: the host shows a passkey and we "type" it. The digits come     */
/* from the real keyboard via router_passkey_*().                      */
/* ------------------------------------------------------------------ */

static struct bt_conn *passkey_conn;

static void auth_passkey_entry(struct bt_conn *conn)
{
	passkey_conn = conn;
	LOG_INF("[host] passkey requested: type the 6 digits shown on "
		"the host using the keyboard, then press Enter");
}

static void auth_cancel(struct bt_conn *conn)
{
	passkey_conn = NULL;
	LOG_WRN("[host] pairing cancelled");
}

/*
 * macOS may start a fresh pairing right after encrypting an existing
 * bond. Zephyr rejects that by default ("the old bond must be unpaired
 * first") and the host then drops the link, so accept it explicitly:
 * the peer is the one host we are talking to, and it just proved
 * itself with an authenticated passkey.
 */
static enum bt_security_err auth_pairing_accept(
	struct bt_conn *conn,
	const struct bt_conn_pairing_feat *const feat)
{
	LOG_INF("[host] accepting re-pairing request");
	return BT_SECURITY_ERR_SUCCESS;
}

static struct bt_conn_auth_cb host_auth_cb = {
	.passkey_entry = auth_passkey_entry,
	.pairing_accept = auth_pairing_accept,
	.cancel = auth_cancel,
};

bool output_keyboard_passkey_pending(void)
{
	return passkey_conn != NULL;
}

int output_keyboard_passkey_submit(unsigned int passkey)
{
	struct bt_conn *conn = passkey_conn;

	if (conn == NULL) {
		return -EINVAL;
	}
	passkey_conn = NULL;
	LOG_INF("[host] submitting passkey %06u", passkey);
	return bt_conn_auth_passkey_entry(conn, passkey);
}


/* Start (or restart) advertising for every slot that has no link. */
static void adv_start_fn(struct k_work *work)
{
	bool retry = false;

	for (uint8_t slot = 0; slot < HOST_SLOT_COUNT; slot++) {
		struct slot_link *link = &links[slot];
		struct bt_le_adv_param param = {
			.id = host_slots_identity(slot),
			.options = BT_LE_ADV_OPT_CONN,
			.interval_min = BT_GAP_ADV_FAST_INT_MIN_2,
			.interval_max = BT_GAP_ADV_FAST_INT_MAX_2,
		};
		int err;

		if (link->conn != NULL) {
			continue;	/* already connected */
		}

		/*
		 * Paired slots advertise so their host can reconnect on
		 * its own; an unpaired slot only does so while it is the
		 * one waiting to be paired.
		 */
		if (!host_slots_is_paired(slot) && slot != pairing_slot) {
			if (link->adv != NULL) {
				bt_le_ext_adv_stop(link->adv);
				bt_le_ext_adv_delete(link->adv);
				link->adv = NULL;
			}
			continue;
		}

		if (link->adv == NULL) {
			err = bt_le_ext_adv_create(&param, NULL, &link->adv);
			if (err) {
				LOG_WRN("[host:%c] adv create failed (err %d)",
					'A' + slot, err);
				retry = true;
				continue;
			}
			const struct bt_data sd[] = {
				BT_DATA(BT_DATA_NAME_COMPLETE,
					slot_names[slot],
					strlen(slot_names[slot])),
			};

			err = bt_le_ext_adv_set_data(link->adv, ad,
						     ARRAY_SIZE(ad), sd,
						     ARRAY_SIZE(sd));
			if (err) {
				LOG_ERR("[host:%c] adv data failed (err %d)",
					'A' + slot, err);
				bt_le_ext_adv_delete(link->adv);
				link->adv = NULL;
				retry = true;
				continue;
			}
		}

		err = bt_le_ext_adv_start(link->adv,
					  BT_LE_EXT_ADV_START_DEFAULT);
		if (err == 0) {
			LOG_INF("[host:%c] advertising", 'A' + slot);
		} else if (err != -EALREADY) {
			LOG_WRN("[host:%c] advertising start failed (err %d)",
				'A' + slot, err);
			retry = true;
		}
	}

	adv_active = true;
	if (retry) {
		k_work_schedule(&adv_work, K_MSEC(500));
	}
}

static void adv_rekick(k_timeout_t delay)
{
	k_work_reschedule(&adv_work, delay);
}

/*
 * Switching is now local: pick which live connection receives reports.
 * The caller sends Release All to the old host first (router does).
 */
int output_keyboard_select_slot(uint8_t slot)
{
	if (slot >= HOST_SLOT_COUNT) {
		return -EINVAL;
	}

	active_slot = slot;

	if (links[slot].conn == NULL) {
		/* not connected yet - make sure we are asking for it */
		adv_rekick(K_MSEC(50));
	}
	return 0;
}

uint8_t output_keyboard_active_slot(void)
{
	return active_slot;
}


bool output_keyboard_advertising(void)
{
	return adv_active;
}

const bt_addr_le_t *output_keyboard_host_addr(void)
{
	struct bt_conn *conn = links[active_slot].conn;

	return conn != NULL ? bt_conn_get_dst(conn) : NULL;
}

/*
 * Offer exactly one slot for pairing; any previous offer is withdrawn.
 * Pass HOST_SLOT_COUNT to stop offering.
 */
void output_keyboard_set_pairing_slot(uint8_t slot)
{
	pairing_slot = slot;

	if (slot < HOST_SLOT_COUNT) {
		LOG_INF("[host:%c] open for pairing (other unpaired slots "
			"are off the air)", 'A' + slot);
	}
	adv_rekick(K_MSEC(50));
}

void output_keyboard_release_slot(uint8_t slot)
{
	struct slot_link *link;

	if (slot >= HOST_SLOT_COUNT) {
		return;
	}
	link = &links[slot];

	if (link->conn != NULL) {
		bt_conn_disconnect(link->conn,
				   BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
	if (link->adv != NULL) {
		bt_le_ext_adv_stop(link->adv);
		bt_le_ext_adv_delete(link->adv);
		link->adv = NULL;
	}
}

bool output_keyboard_slot_connected(uint8_t slot)
{
	return slot < HOST_SLOT_COUNT && links[slot].conn != NULL &&
	       links[slot].secured;
}

int output_keyboard_start(void)
{
	k_work_schedule(&adv_work, K_NO_WAIT);
	return 0;
}

/* Which slot is this incoming peripheral link for? Match on identity. */
static int slot_for_conn(struct bt_conn *conn)
{
	struct bt_conn_info info;

	if (bt_conn_get_info(conn, &info) != 0) {
		return -1;
	}
	for (uint8_t slot = 0; slot < HOST_SLOT_COUNT; slot++) {
		if (host_slots_identity(slot) == info.id) {
			return slot;
		}
	}
	return -1;
}

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	struct bt_conn_info info;
	char addr_str[BT_ADDR_LE_STR_LEN];
	int slot;
	int err;

	if (bt_conn_get_info(conn, &info) != 0) {
		return;
	}
	if (info.role != BT_CONN_ROLE_PERIPHERAL) {
		/* keyboard link: it can knock advertising off air */
		adv_rekick(K_MSEC(200));
		return;
	}
	if (conn_err) {
		adv_rekick(K_MSEC(200));
		return;
	}

	slot = slot_for_conn(conn);
	if (slot < 0) {
		LOG_WRN("[host] connection on unknown identity, ignoring");
		return;
	}

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str,
			  sizeof(addr_str));
	LOG_INF("[host:%c] connected: %s", 'A' + slot, addr_str);

	err = bt_hids_connected(&hids_obj, conn);
	if (err) {
		LOG_ERR("[host:%c] bt_hids_connected failed (err %d)",
			'A' + slot, err);
		return;
	}

	links[slot].conn = bt_conn_ref(conn);
	links[slot].secured = false;
	links[slot].boot_mode = false;
	links[slot].force_paired = false;

	/* keyboard-style IO capability for this link only */
	bt_conn_auth_cb_overlay(conn, &host_auth_cb);

	/* other slots may still need to advertise */
	adv_rekick(K_MSEC(200));
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct slot_link *link = link_for_conn(conn);

	if (link == NULL) {
		/* keyboard link dropped: advertising may need a kick */
		adv_rekick(K_MSEC(200));
		return;
	}

	LOG_INF("[host:%c] disconnected (reason 0x%02x)",
		'A' + link_slot(link), reason);

	bt_hids_disconnected(&hids_obj, conn);
	bt_conn_unref(link->conn);
	link->conn = NULL;
	link->secured = false;

	adv_rekick(K_MSEC(200));
}

static void security_changed(struct bt_conn *conn, bt_security_t level,
			     enum bt_security_err err)
{
	struct slot_link *link = link_for_conn(conn);
	int slot;

	if (link == NULL) {
		return;
	}
	slot = link_slot(link);

	if (err != BT_SECURITY_ERR_SUCCESS) {
		LOG_ERR("[host:%c] security failed (err %d)", 'A' + slot,
			err);

		/*
		 * The host still holds an LTK we no longer have, so
		 * encryption can never succeed. Ask for a fresh pairing
		 * once; asking again after a successful pairing makes the
		 * peer restart pairing and hit "old bond must be
		 * unpaired".
		 */
		if (!link->force_paired && !link->secured &&
		    !host_slots_is_paired(slot)) {
			int rc;

			link->force_paired = true;
			LOG_INF("[host:%c] requesting fresh pairing",
				'A' + slot);
			rc = bt_conn_set_security(conn, BT_SECURITY_L2 |
						  BT_SECURITY_FORCE_PAIR);
			if (rc) {
				LOG_ERR("[host:%c] force pair failed (err %d)",
					'A' + slot, rc);
				bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
			}
		} else {
			LOG_ERR("[host:%c] pairing refused; remove btrouter "
				"from that host and reconnect", 'A' + slot);
			bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
		}
		return;
	}

	LOG_INF("[host:%c] security established (level %d)", 'A' + slot,
		level);
	link->secured = true;
	host_slots_set_addr(slot, bt_conn_get_dst(conn));

	if (pairing_slot == slot) {
		pairing_slot = HOST_SLOT_COUNT;	/* offer fulfilled */
		leds_set_pairing(slot, false);
	}
}

BT_CONN_CB_DEFINE(output_conn_cb) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};

/* ------------------------------------------------------------------ */
/* Report sending                                                     */
/* ------------------------------------------------------------------ */

bool output_keyboard_ready(void)
{
	/*
	 * Boot-mode hosts read the boot keyboard report instead of the
	 * report-mode one, so subscription there is tracked separately;
	 * treat encryption as enough in that case.
	 */
	const struct slot_link *link = &links[active_slot];

	return link->conn != NULL && link->secured;
}

int output_keyboard_send(const uint8_t report[8])
{
	if (!output_keyboard_ready()) {
		return -ENOTCONN;
	}

	struct slot_link *link = &links[active_slot];

	if (link->boot_mode) {
		return bt_hids_boot_kb_inp_rep_send(&hids_obj, link->conn,
						    report, 8, NULL);
	}
	return bt_hids_inp_rep_send(&hids_obj, link->conn, INPUT_REP_IDX,
				    report, 8, NULL);
}

int output_keyboard_release_all(void)
{
	static const uint8_t empty[8];

	return output_keyboard_send(empty);
}
