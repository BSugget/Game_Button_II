/*
 * Game Button - Phase 1 Stage 1
 * Bluetooth LE Game Button System
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/logging/log.h>

#include <string.h>
#include <zephyr/sys/byteorder.h>

LOG_MODULE_REGISTER(game_button, LOG_LEVEL_INF);

/* Game Button Service UUID: 80370000-c9a4-4eba-8199-4156c55b18f2 */
#define BT_UUID_GAME_BUTTON_SERVICE_VAL \
	BT_UUID_128_ENCODE(0x80370000, 0xc9a4, 0x4eba, 0x8199, 0x4156c55b18f2)

/* PRESS Characteristic UUID: 80370001-c9a4-4eba-8199-4156c55b18f2 */
#define BT_UUID_PRESS_CHAR_VAL \
	BT_UUID_128_ENCODE(0x80370001, 0xc9a4, 0x4eba, 0x8199, 0x4156c55b18f2)

/* TIME SYNC Characteristic UUID: 80370002-c9a4-4eba-8199-4156c55b18f2 */
#define BT_UUID_TIME_SYNC_CHAR_VAL \
	BT_UUID_128_ENCODE(0x80370002, 0xc9a4, 0x4eba, 0x8199, 0x4156c55b18f2)

#define BT_UUID_GAME_BUTTON_SERVICE \
	BT_UUID_DECLARE_128(BT_UUID_GAME_BUTTON_SERVICE_VAL)
#define BT_UUID_PRESS_CHAR \
	BT_UUID_DECLARE_128(BT_UUID_PRESS_CHAR_VAL)
#define BT_UUID_TIME_SYNC_CHAR \
	BT_UUID_DECLARE_128(BT_UUID_TIME_SYNC_CHAR_VAL)

/* Press notification payload structure */
struct press_notification {
	uint8_t button_id;
	uint16_t seq;
	uint32_t uptime_ms;
} __packed;

struct time_sync_req {
	uint16_t seq;
	uint32_t t1_ref_ms;
} __packed;

struct time_sync_rsp {
	uint16_t seq;
	uint32_t t1_ref_ms;
	uint32_t t2_btn_ms;
} __packed;

#if defined(CONFIG_GAME_BUTTON_ROLE_BUTTON)
/* ========== BUTTON (PERIPHERAL) IMPLEMENTATION ========== */

/* Button node from devicetree */
#define SW0_NODE DT_ALIAS(sw0)
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET_OR(SW0_NODE, gpios, {0});
static struct gpio_callback button_cb_data;

/* Press sequence counter */
static uint16_t press_seq = 0;

static bool notify_enabled = false;
static bool sync_notify_enabled = false;
static struct bt_conn *current_conn = NULL;

static void press_ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	notify_enabled = (value == BT_GATT_CCC_NOTIFY);
	printk("PRESS notifications %s\n", notify_enabled ? "enabled" : "disabled");
}

static void sync_ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	sync_notify_enabled = (value == BT_GATT_CCC_NOTIFY);
	printk("TIME_SYNC notifications %s\n", sync_notify_enabled ? "enabled" : "disabled");
}

static ssize_t time_sync_write(struct bt_conn *conn,
			      const struct bt_gatt_attr *attr,
			      const void *buf, uint16_t len,
			      uint16_t offset, uint8_t flags);

/* GATT Service Declaration */
BT_GATT_SERVICE_DEFINE(game_button_svc,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_GAME_BUTTON_SERVICE),
	BT_GATT_CHARACTERISTIC(BT_UUID_PRESS_CHAR,
			       BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_NONE,
			       NULL, NULL, NULL),
	BT_GATT_CCC(press_ccc_cfg_changed,
		    BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
	BT_GATT_CHARACTERISTIC(BT_UUID_TIME_SYNC_CHAR,
			       BT_GATT_CHRC_WRITE_WITHOUT_RESP | BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_WRITE,
			       NULL, time_sync_write, NULL),
	BT_GATT_CCC(sync_ccc_cfg_changed,
		    BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
);

static ssize_t time_sync_write(struct bt_conn *conn,
			      const struct bt_gatt_attr *attr,
			      const void *buf, uint16_t len,
			      uint16_t offset, uint8_t flags)
{
	ARG_UNUSED(attr);
	ARG_UNUSED(offset);
	ARG_UNUSED(flags);

	if (len != sizeof(struct time_sync_req)) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}

	if (!sync_notify_enabled) {
		/* Referee hasn't enabled notifications yet; ignore. */
		return len;
	}

	const struct time_sync_req *req = buf;
	uint16_t seq = sys_le16_to_cpu(req->seq);
	uint32_t t1_ref_ms = sys_le32_to_cpu(req->t1_ref_ms);
	struct time_sync_rsp rsp = {
		.seq = sys_cpu_to_le16(seq),
		.t1_ref_ms = sys_cpu_to_le32(t1_ref_ms),
		.t2_btn_ms = sys_cpu_to_le32(k_uptime_get_32()),
	};

	int err = bt_gatt_notify(conn, attr, &rsp, sizeof(rsp));
	if (err) {
		printk("TIME_SYNC notify failed (err %d)\n", err);
	}

	return len;
}

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_GAME_BUTTON_SERVICE_VAL),
};

static int start_button_advertising(void)
{
	struct bt_le_adv_param adv_param = BT_LE_ADV_PARAM_INIT(
		BT_LE_ADV_OPT_CONN,
		BT_GAP_ADV_FAST_INT_MIN_2,
		BT_GAP_ADV_FAST_INT_MAX_2,
		NULL);

	const char *name = bt_get_name();
	struct bt_data sd[] = {
		BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name)),
	};

	return bt_le_adv_start(&adv_param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
}

static void adv_restart_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(adv_restart_work, adv_restart_work_handler);

static void adv_restart_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	/* Best-effort stop first; ignore errors. */
	(void)bt_le_adv_stop();

	int err = start_button_advertising();
	if (err == -ENOMEM) {
		/* Stack may still be freeing resources after disconnect; retry shortly. */
		k_work_schedule(&adv_restart_work, K_MSEC(250));
		return;
	}
	if (err && err != -EALREADY) {
		printk("Advertising restart failed (err %d)\n", err);
		return;
	}

	printk("Advertising restarted\n");
}

static void connected(struct bt_conn *conn, uint8_t err)
{
	if (err) {
		printk("Connection failed (err 0x%02x)\n", err);
	} else {
		printk("Connected\n");
		current_conn = bt_conn_ref(conn);
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	printk("Disconnected (reason 0x%02x)\n", reason);
	if (current_conn) {
		bt_conn_unref(current_conn);
		current_conn = NULL;
	}

	/* Resume advertising so the Referee can find us again (deferred + retry). */
	k_work_schedule(&adv_restart_work, K_NO_WAIT);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
};

static void send_press_notification(void)
{
	if (!notify_enabled || !current_conn) {
		printk("Cannot send notification (enabled=%d, conn=%p)\n", 
		       notify_enabled, current_conn);
		return;
	}

	struct press_notification payload = {
		.button_id = CONFIG_GAME_BUTTON_ID,
		.seq = press_seq++,
		.uptime_ms = k_uptime_get_32(),
	};

	int err = bt_gatt_notify_uuid(current_conn, BT_UUID_PRESS_CHAR,
				     game_button_svc.attrs, &payload, sizeof(payload));
	if (err) {
		printk("Notify failed (err %d)\n", err);
	} else {
		printk("PRESS sent: id=%d seq=%d uptime=%u\n", 
		       payload.button_id, payload.seq, payload.uptime_ms);
	}
}

static void button_pressed(const struct device *dev, struct gpio_callback *cb,
			    uint32_t pins)
{
	printk("Button pressed!\n");
	send_press_notification();
}

static int setup_button_peripheral(void)
{
	int err = 0;

	printk("Checking button GPIO...\n");
	
	if (!gpio_is_ready_dt(&button)) {
		printk("Error: button device %s is not ready\n", button.port->name);
		return -ENODEV;
	}

	printk("Configuring button pin %d...\n", button.pin);
	
	err = gpio_pin_configure_dt(&button, GPIO_INPUT);
	if (err) {
		printk("Error configuring button pin %d\n", err);
		return err;
	}

	err = gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_TO_ACTIVE);
	if (err) {
		printk("Error configuring button interrupt %d\n", err);
		return err;
	}

	gpio_init_callback(&button_cb_data, button_pressed, BIT(button.pin));
	gpio_add_callback(button.port, &button_cb_data);

	printk("Button configured on pin %d\n", button.pin);

	/* Start advertising */
	printk("Starting BLE advertising...\n");

	err = start_button_advertising();
	if (err) {
		printk("Advertising failed to start (err %d)\n", err);
		return err;
	}

	printk("Advertising started as Button ID %d\n", CONFIG_GAME_BUTTON_ID);
	printk("Device should now be visible to scanners\n");
	return 0;
}

#elif defined(CONFIG_GAME_BUTTON_ROLE_REFEREE)
/* ========== REFEREE (CENTRAL) IMPLEMENTATION ========== */

static atomic_t scan_reports;

#ifndef CONFIG_GAME_BUTTON_MAX_BUTTONS
#define CONFIG_GAME_BUTTON_MAX_BUTTONS 2
#endif

enum desc_target_kind {
	DESC_TARGET_NONE = 0,
	DESC_TARGET_PRESS,
	DESC_TARGET_SYNC,
};

struct button_peer {
	bool in_use;
	bool connecting;
	struct bt_conn *conn;
	bt_addr_le_t addr;

	struct bt_gatt_subscribe_params press_subscribe_params;
	struct bt_gatt_subscribe_params sync_subscribe_params;
	struct bt_gatt_discover_params discover_svc_params;
	struct bt_gatt_discover_params discover_chrc_params;
	struct bt_gatt_discover_params discover_desc_params;

	uint16_t svc_start_handle;
	uint16_t svc_end_handle;
	uint16_t press_chrc_handle;
	uint16_t press_value_handle;
	uint16_t sync_chrc_handle;
	uint16_t sync_value_handle;

	uint16_t sync_seq;
	uint32_t last_sync_tx_ms;
	uint32_t sync_rsp_count;
	bool sync_ready;
	uint32_t best_rtt_ms;
	int64_t offset_ms;

	enum desc_target_kind desc_target_kind;
};

static void send_time_sync(struct button_peer *peer);

struct contest_state {
	bool active;
	bool tie;
	uint32_t start_rx_ms;
	int64_t best_est_ref_ms;
	uint32_t best_rx_ms;
	uint8_t best_button_id;
	uint8_t tie_button_id;
};

static struct contest_state contest;
static uint32_t contest_lockout_until_ms;
static void contest_finalize_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(contest_finalize_work, contest_finalize_work_handler);

static void contest_finalize_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	if (!contest.active) {
		return;
	}

	if (CONFIG_GAME_BUTTON_LOCKOUT_MS > 0) {
		contest_lockout_until_ms = k_uptime_get_32() + (uint32_t)CONFIG_GAME_BUTTON_LOCKOUT_MS;
	}

	if (contest.tie && contest.tie_button_id != 0U &&
	    contest.tie_button_id != contest.best_button_id) {
		const char *label_a = "UNKNOWN";
		const char *label_b = "UNKNOWN";
		if (contest.best_button_id == 1) {
			label_a = CONFIG_GAME_BUTTON_ID1_LABEL;
		} else if (contest.best_button_id == 2) {
			label_a = CONFIG_GAME_BUTTON_ID2_LABEL;
		}
		if (contest.tie_button_id == 1) {
			label_b = CONFIG_GAME_BUTTON_ID1_LABEL;
		} else if (contest.tie_button_id == 2) {
			label_b = CONFIG_GAME_BUTTON_ID2_LABEL;
		}

		printk("TIE: id=%d (%s) and id=%d (%s) ~est_ref_ms=%lld\n",
		       contest.best_button_id, label_a,
		       contest.tie_button_id, label_b,
		       (long long)contest.best_est_ref_ms);
	} else {
		const char *label = "UNKNOWN";
		if (contest.best_button_id == 1) {
			label = CONFIG_GAME_BUTTON_ID1_LABEL;
		} else if (contest.best_button_id == 2) {
			label = CONFIG_GAME_BUTTON_ID2_LABEL;
		}

		printk("WINNER: id=%d (%s) est_ref_ms=%lld rx_ms=%u\n",
		       contest.best_button_id, label,
		       (long long)contest.best_est_ref_ms, contest.best_rx_ms);
	}

	memset(&contest, 0, sizeof(contest));
}

static void consider_press_for_contest(uint8_t button_id, int64_t est_ref_ms, uint32_t rx_ms)
{
	if (CONFIG_GAME_BUTTON_LOCKOUT_MS > 0 && contest_lockout_until_ms != 0U) {
		/* Ignore presses during lockout to prevent late presses starting new contests. */
		if ((int32_t)(rx_ms - contest_lockout_until_ms) < 0) {
			return;
		}
	}

	if (!contest.active) {
		contest.active = true;
		contest.tie = false;
		contest.start_rx_ms = rx_ms;
		contest.best_button_id = button_id;
		contest.best_est_ref_ms = est_ref_ms;
		contest.best_rx_ms = rx_ms;
		contest.tie_button_id = 0U;
		k_work_schedule(&contest_finalize_work, K_MSEC(CONFIG_GAME_BUTTON_DECISION_WINDOW_MS));
		return;
	}

	if ((rx_ms - contest.start_rx_ms) > CONFIG_GAME_BUTTON_DECISION_WINDOW_MS) {
		return;
	}

	int64_t delta = est_ref_ms - contest.best_est_ref_ms;
	int64_t abs_delta = (delta < 0) ? -delta : delta;

	/* If close enough, treat as tie rather than flipping winner on noise/jitter. */
	if (CONFIG_GAME_BUTTON_TIE_THRESHOLD_MS > 0 &&
	    abs_delta <= (int64_t)CONFIG_GAME_BUTTON_TIE_THRESHOLD_MS &&
	    button_id != contest.best_button_id) {
		contest.tie = true;
		contest.tie_button_id = button_id;
		return;
	}

	/* Otherwise, prefer the earliest estimated referee-time. */
	if (est_ref_ms < contest.best_est_ref_ms) {
		contest.best_button_id = button_id;
		contest.best_est_ref_ms = est_ref_ms;
		contest.best_rx_ms = rx_ms;
		contest.tie = false;
		contest.tie_button_id = 0U;
	}
}

static struct button_peer peers[CONFIG_GAME_BUTTON_MAX_BUTTONS];
static bool scanning;

/* Service UUID bytes as they appear in advertising data (little-endian). */
static const uint8_t game_button_service_uuid[] = { BT_UUID_GAME_BUTTON_SERVICE_VAL };

static uint8_t notify_cb(struct bt_conn *conn,
			 struct bt_gatt_subscribe_params *params,
			 const void *data, uint16_t length)
{
	struct button_peer *peer = NULL;
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (!peers[i].in_use) {
			continue;
		}
		if (&peers[i].press_subscribe_params == params ||
		    &peers[i].sync_subscribe_params == params) {
			peer = &peers[i];
			break;
		}
	}

	if (!data) {
		struct bt_conn_info info;
		int info_err = bt_conn_get_info(conn, &info);
		if (info_err == 0) {
			printk("[UNSUBSCRIBED] value_handle=%u ccc_handle=%u state=%u\n",
			       params->value_handle, params->ccc_handle, info.state);
		} else {
			printk("[UNSUBSCRIBED] value_handle=%u ccc_handle=%u\n",
			       params->value_handle, params->ccc_handle);
		}
		params->value_handle = 0U;
		return BT_GATT_ITER_STOP;
	}

	char addr_str[BT_ADDR_LE_STR_LEN] = {0};
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));

	if (params == &peer->press_subscribe_params) {
		if (length != sizeof(struct press_notification)) {
			printk("Invalid PRESS notification length: %d\n", length);
			return BT_GATT_ITER_CONTINUE;
		}

		const struct press_notification *press = data;
		const char *label = "UNKNOWN";
		if (press->button_id == 1) {
			label = CONFIG_GAME_BUTTON_ID1_LABEL;
		} else if (press->button_id == 2) {
			label = CONFIG_GAME_BUTTON_ID2_LABEL;
		}

		uint32_t t_rx = k_uptime_get_32();
		int64_t t_est = -1;
		if (peer->sync_ready) {
			t_est = (int64_t)press->uptime_ms + peer->offset_ms;
		}

		/* Use time-sync estimate when available, else fall back to RX time. */
		int64_t contest_key = (t_est >= 0) ? t_est : (int64_t)t_rx;
		consider_press_for_contest(press->button_id, contest_key, t_rx);

		if (t_est >= 0) {
			printk(">>> PRESS from %s: id=%d (%s) seq=%d btn_ms=%u est_ref_ms=%lld rx_ms=%u\n",
			       addr_str, press->button_id, label, press->seq,
			       press->uptime_ms, (long long)t_est, t_rx);
		} else {
			printk(">>> PRESS from %s: id=%d (%s) seq=%d btn_ms=%u rx_ms=%u (unsynced)\n",
			       addr_str, press->button_id, label, press->seq,
			       press->uptime_ms, t_rx);
		}

		return BT_GATT_ITER_CONTINUE;
	}

	/* TIME_SYNC response */
	if (length != sizeof(struct time_sync_rsp)) {
		printk("Invalid TIME_SYNC notification length: %d\n", length);
		return BT_GATT_ITER_CONTINUE;
	}

	const struct time_sync_rsp *rsp = data;
	uint32_t t1 = sys_le32_to_cpu(rsp->t1_ref_ms);
	uint32_t t2 = sys_le32_to_cpu(rsp->t2_btn_ms);
	uint32_t t3 = k_uptime_get_32();
	uint32_t rtt = t3 - t1;
	int64_t offset = (int64_t)t1 + (int64_t)(rtt / 2U) - (int64_t)t2;
	peer->sync_rsp_count++;

	if (!peer->sync_ready || rtt < peer->best_rtt_ms) {
		peer->best_rtt_ms = rtt;
		peer->offset_ms = offset;
		peer->sync_ready = true;
		printk("TIME_SYNC %s: rtt=%u ms offset=%lld ms (best)\n",
		       addr_str, rtt, (long long)offset);
	} else if ((peer->sync_rsp_count % 20U) == 0U) {
		/* Still syncing; just no new best RTT sample. */
		printk("TIME_SYNC %s: rtt=%u ms offset=%lld ms (best_rtt=%u)\n",
		       addr_str, rtt, (long long)offset, peer->best_rtt_ms);
	}

	return BT_GATT_ITER_CONTINUE;
}

static void time_sync_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(time_sync_work, time_sync_work_handler);

static void time_sync_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	uint32_t now = k_uptime_get_32();

	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		struct button_peer *peer = &peers[i];
		if (!peer->in_use || peer->connecting || !peer->conn) {
			continue;
		}
		if (peer->sync_value_handle == 0U || peer->sync_subscribe_params.ccc_handle == 0U) {
			continue;
		}
		if ((now - peer->last_sync_tx_ms) >= CONFIG_GAME_BUTTON_TIME_SYNC_PERIOD_MS) {
			send_time_sync(peer);
			peer->last_sync_tx_ms = now;
		}
	}

	k_work_schedule(&time_sync_work, K_MSEC(200));
}

static void send_time_sync(struct button_peer *peer)
{
	if (!peer || !peer->conn || peer->sync_value_handle == 0U) {
		return;
	}

	struct time_sync_req req = {
		.seq = sys_cpu_to_le16(++peer->sync_seq),
		.t1_ref_ms = sys_cpu_to_le32(k_uptime_get_32()),
	};

	int err = bt_gatt_write_without_response(peer->conn, peer->sync_value_handle,
					       &req, sizeof(req), false);
	if (err) {
		char addr_str[BT_ADDR_LE_STR_LEN] = {0};
		bt_addr_le_to_str(bt_conn_get_dst(peer->conn), addr_str, sizeof(addr_str));
		printk("TIME_SYNC write failed to %s (err %d)\n", addr_str, err);
	}
}

static void device_found(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
			 struct net_buf_simple *ad);

static struct button_peer *peer_for_conn(struct bt_conn *conn)
{
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (peers[i].in_use && peers[i].conn == conn) {
			return &peers[i];
		}
	}
	return NULL;
}

static struct button_peer *peer_for_addr(const bt_addr_le_t *addr)
{
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (peers[i].in_use && bt_addr_le_cmp(&peers[i].addr, addr) == 0) {
			return &peers[i];
		}
	}
	return NULL;
}

static struct button_peer *peer_for_discover_params(struct bt_gatt_discover_params *params)
{
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (!peers[i].in_use) {
			continue;
		}
		if (params == &peers[i].discover_svc_params ||
		    params == &peers[i].discover_chrc_params ||
		    params == &peers[i].discover_desc_params) {
			return &peers[i];
		}
	}
	return NULL;
}

static size_t connected_peer_count(void)
{
	size_t count = 0;
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (peers[i].in_use && peers[i].conn && !peers[i].connecting) {
			count++;
		}
	}
	return count;
}

static bool has_free_peer_slot(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (!peers[i].in_use) {
			return true;
		}
	}
	return false;
}

static struct button_peer *alloc_peer_slot(const bt_addr_le_t *addr)
{
	for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
		if (!peers[i].in_use) {
			memset(&peers[i], 0, sizeof(peers[i]));
			peers[i].in_use = true;
			peers[i].connecting = true;
			peers[i].addr = *addr;
			peers[i].press_subscribe_params.notify = notify_cb;
			peers[i].press_subscribe_params.value = BT_GATT_CCC_NOTIFY;
			peers[i].sync_subscribe_params.notify = notify_cb;
			peers[i].sync_subscribe_params.value = BT_GATT_CCC_NOTIFY;
			peers[i].best_rtt_ms = UINT32_MAX;
			return &peers[i];
		}
	}
	return NULL;
}

static void free_peer_slot(struct button_peer *peer)
{
	if (!peer) {
		return;
	}
	if (peer->conn) {
		bt_conn_unref(peer->conn);
		peer->conn = NULL;
	}
	memset(peer, 0, sizeof(*peer));
}

static int start_referee_scan(void)
{
	struct bt_le_scan_param scan_param = {
		.type = BT_LE_SCAN_TYPE_ACTIVE,
		.options = BT_LE_SCAN_OPT_NONE,
		.interval = BT_GAP_SCAN_FAST_INTERVAL,
		.window = BT_GAP_SCAN_FAST_WINDOW,
	};

	int err = bt_le_scan_start(&scan_param, device_found);
	if (err == -EALREADY) {
		scanning = true;
		return 0;
	}
	if (err) {
		printk("Scan start failed (err %d)\n", err);
		scanning = false;
		return err;
	}
	scanning = true;
	return 0;
}

static void maybe_scan_for_more(void)
{
	if (scanning) {
		return;
	}
	if (!has_free_peer_slot()) {
		return;
	}
	if (connected_peer_count() >= CONFIG_GAME_BUTTON_MAX_BUTTONS) {
		return;
	}

	(void)start_referee_scan();
}

static uint8_t discover_func(struct bt_conn *conn,
			     const struct bt_gatt_attr *attr,
			     struct bt_gatt_discover_params *params)
{
	struct button_peer *peer = peer_for_discover_params(params);
	if (!peer) {
		printk("Discovery callback for unknown peer\n");
		return BT_GATT_ITER_STOP;
	}

	if (!attr) {
		printk("Discovery complete (type=%u)\n", params->type);
		if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
			if (peer->press_value_handle == 0U) {
				printk("PRESS characteristic not found; disconnecting\n");
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			}
			if (peer->sync_value_handle == 0U) {
				printk("TIME_SYNC characteristic not found; continuing without time sync\n");
			}
		}
		if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC &&
		    peer->press_value_handle != 0U) {
			/* Start CCC discovery for PRESS first, then TIME_SYNC. */
			peer->desc_target_kind = DESC_TARGET_PRESS;
			peer->discover_desc_params.uuid = NULL;
			peer->discover_desc_params.func = discover_func;
			peer->discover_desc_params.start_handle = peer->press_value_handle + 1;
			peer->discover_desc_params.end_handle =
				(peer->sync_chrc_handle != 0U) ? (peer->sync_chrc_handle - 1)
							     : peer->svc_end_handle;
			peer->discover_desc_params.type = BT_GATT_DISCOVER_DESCRIPTOR;
			int derr = bt_gatt_discover(conn, &peer->discover_desc_params);
			if (derr) {
				printk("Descriptor discovery (PRESS) start failed (err %d)\n", derr);
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			}
		}
		if (params->type == BT_GATT_DISCOVER_DESCRIPTOR) {
			if (peer->desc_target_kind == DESC_TARGET_PRESS &&
			    peer->press_subscribe_params.ccc_handle == 0U) {
				printk("PRESS CCC descriptor not found; disconnecting\n");
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			}
			if (peer->desc_target_kind == DESC_TARGET_SYNC &&
			    peer->sync_subscribe_params.ccc_handle == 0U) {
				printk("TIME_SYNC CCC descriptor not found; disconnecting\n");
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			}
		}
		(void)memset(params, 0, sizeof(*params));
		return BT_GATT_ITER_STOP;
	}

	printk("Attribute handle %u (type=%u)\n", attr->handle, params->type);

	if (params->type == BT_GATT_DISCOVER_PRIMARY) {
		/* We filtered by our service UUID, so this should be our service. */
		const struct bt_gatt_service_val *svc = attr->user_data;
		if (!svc) {
			printk("Service discovery: missing service user_data\n");
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			return BT_GATT_ITER_STOP;
		}

		peer->svc_start_handle = attr->handle;
		peer->svc_end_handle = svc->end_handle;
		peer->press_chrc_handle = 0U;
		peer->press_value_handle = 0U;
		peer->sync_chrc_handle = 0U;
		peer->sync_value_handle = 0U;
		peer->press_subscribe_params.ccc_handle = 0U;
		peer->press_subscribe_params.value_handle = 0U;
		peer->sync_subscribe_params.ccc_handle = 0U;
		peer->sync_subscribe_params.value_handle = 0U;
		peer->desc_target_kind = DESC_TARGET_NONE;

		peer->discover_chrc_params.uuid = NULL; /* discover all characteristics; filter by UUID */
		peer->discover_chrc_params.func = discover_func;
		peer->discover_chrc_params.start_handle = peer->svc_start_handle + 1;
		peer->discover_chrc_params.end_handle = peer->svc_end_handle;
		peer->discover_chrc_params.type = BT_GATT_DISCOVER_CHARACTERISTIC;

		int discover_err = bt_gatt_discover(conn, &peer->discover_chrc_params);
		if (discover_err) {
			printk("Characteristic discovery start failed (err %d)\n", discover_err);
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
		return BT_GATT_ITER_STOP;
	}

	if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
		const struct bt_gatt_chrc *chrc = attr->user_data;
		if (!chrc) {
			printk("Characteristic discovery: missing chrc user_data\n");
			return BT_GATT_ITER_CONTINUE;
		}

		if (bt_uuid_cmp(chrc->uuid, BT_UUID_PRESS_CHAR) == 0) {
			peer->press_chrc_handle = attr->handle;
			peer->press_value_handle = chrc->value_handle;
			printk("Found PRESS characteristic: value_handle=%u\n", peer->press_value_handle);
			return BT_GATT_ITER_CONTINUE;
		}

		if (bt_uuid_cmp(chrc->uuid, BT_UUID_TIME_SYNC_CHAR) == 0) {
			peer->sync_chrc_handle = attr->handle;
			peer->sync_value_handle = chrc->value_handle;
			printk("Found TIME_SYNC characteristic: value_handle=%u\n", peer->sync_value_handle);
			return BT_GATT_ITER_CONTINUE;
		}

		return BT_GATT_ITER_CONTINUE;
	}

	if (params->type == BT_GATT_DISCOVER_DESCRIPTOR) {
		if (bt_uuid_cmp(attr->uuid, BT_UUID_GATT_CCC) != 0) {
			return BT_GATT_ITER_CONTINUE;
		}

		if (peer->desc_target_kind == DESC_TARGET_PRESS) {
			peer->press_subscribe_params.notify = notify_cb;
			peer->press_subscribe_params.value = BT_GATT_CCC_NOTIFY;
			peer->press_subscribe_params.value_handle = peer->press_value_handle;
			peer->press_subscribe_params.ccc_handle = attr->handle;

			printk("Subscribing PRESS: value_handle=%u ccc_handle=%u\n",
			       peer->press_subscribe_params.value_handle,
			       peer->press_subscribe_params.ccc_handle);

			int sub_err = bt_gatt_subscribe(conn, &peer->press_subscribe_params);
			if (sub_err && sub_err != -EALREADY) {
				printk("Subscribe PRESS failed (err %d)\n", sub_err);
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
				return BT_GATT_ITER_STOP;
			}
			printk("Subscribed to PRESS notifications\n");

			/* Next: TIME_SYNC CCC */
			if (peer->sync_value_handle != 0U) {
				peer->desc_target_kind = DESC_TARGET_SYNC;
				peer->discover_desc_params.uuid = NULL;
				peer->discover_desc_params.func = discover_func;
				peer->discover_desc_params.start_handle = peer->sync_value_handle + 1;
				peer->discover_desc_params.end_handle = peer->svc_end_handle;
				peer->discover_desc_params.type = BT_GATT_DISCOVER_DESCRIPTOR;
				int discover_err = bt_gatt_discover(conn, &peer->discover_desc_params);
				if (discover_err) {
					printk("Descriptor discovery (TIME_SYNC) start failed (err %d)\n", discover_err);
					bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
				}
			} else {
				peer->desc_target_kind = DESC_TARGET_NONE;
			}
			return BT_GATT_ITER_STOP;
		}

		if (peer->desc_target_kind == DESC_TARGET_SYNC) {
			peer->sync_subscribe_params.notify = notify_cb;
			peer->sync_subscribe_params.value = BT_GATT_CCC_NOTIFY;
			peer->sync_subscribe_params.value_handle = peer->sync_value_handle;
			peer->sync_subscribe_params.ccc_handle = attr->handle;

			printk("Subscribing TIME_SYNC: value_handle=%u ccc_handle=%u\n",
			       peer->sync_subscribe_params.value_handle,
			       peer->sync_subscribe_params.ccc_handle);

			int sub_err = bt_gatt_subscribe(conn, &peer->sync_subscribe_params);
			if (sub_err && sub_err != -EALREADY) {
				printk("Subscribe TIME_SYNC failed (err %d)\n", sub_err);
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
				return BT_GATT_ITER_STOP;
			}
			printk("Subscribed to TIME_SYNC notifications\n");
			peer->desc_target_kind = DESC_TARGET_NONE;
			send_time_sync(peer);
			k_work_schedule(&time_sync_work, K_MSEC(200));
			return BT_GATT_ITER_STOP;
		}

		printk("Unexpected descriptor target %d\n", peer->desc_target_kind);
		return BT_GATT_ITER_STOP;
	}

	printk("Unexpected discovery type %u, stopping\n", params->type);
	return BT_GATT_ITER_STOP;
}

static void device_found(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
			 struct net_buf_simple *ad)
{
	atomic_inc(&scan_reports);
	char addr_str[BT_ADDR_LE_STR_LEN];
	int err = 0;

	bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));

	/* Check if advertisement contains our service UUID */
	bool found_service = false;
	struct net_buf_simple ad_copy = *ad;  /* Make a copy to preserve original */
	
	while (ad_copy.len > 0) {
		uint8_t len = net_buf_simple_pull_u8(&ad_copy);
		if (len == 0) {
			break;
		}

		uint8_t ad_type = net_buf_simple_pull_u8(&ad_copy);
		len--;


		if ((ad_type == BT_DATA_UUID128_ALL || ad_type == BT_DATA_UUID128_SOME) && (len >= 16)) {
			/* The field can contain 1..N 128-bit UUIDs (16 bytes each) */
			if ((len % 16U) == 0U) {
				for (uint8_t off = 0U; off < len; off += 16U) {
					if (memcmp(&ad_copy.data[off], game_button_service_uuid, 16) == 0) {
						found_service = true;
						break;
					}
				}
			}
		}

		net_buf_simple_pull(&ad_copy, len);
	}

	if (!found_service) {
		return;
	}

	printk("Found Game Button: %s (RSSI %d)\n", addr_str, rssi);

	if (peer_for_addr(addr)) {
		/* Already tracked (connecting/connected). */
		return;
	}
	if (connected_peer_count() >= CONFIG_GAME_BUTTON_MAX_BUTTONS) {
		return;
	}
	if (!has_free_peer_slot()) {
		return;
	}

	/* Stop scanning while we initiate a connection (keeps logic simple/reliable). */
	err = bt_le_scan_stop();
	if (err) {
		printk("Stop scan failed (err %d)\n", err);
		return;
	}
	scanning = false;

	struct button_peer *peer = alloc_peer_slot(addr);
	if (!peer) {
		printk("No peer slot available\n");
		maybe_scan_for_more();
		return;
	}

	struct bt_conn *conn = NULL;
	err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN,
				BT_LE_CONN_PARAM_DEFAULT, &conn);
	if (err) {
		printk("Create connection failed (err %d)\n", err);
		free_peer_slot(peer);
		/* Restart scanning */
		maybe_scan_for_more();
		return;
	}

	peer->conn = conn;
	printk("Connecting...\n");
}

static void referee_connected(struct bt_conn *conn, uint8_t err)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (err) {
		printk("Failed to connect to %s (err %d)\n", addr, err);
		struct button_peer *peer = peer_for_conn(conn);
		free_peer_slot(peer);
		/* Restart scanning */
		maybe_scan_for_more();
		return;
	}

	printk("Connected to %s\n", addr);
	struct button_peer *peer = peer_for_conn(conn);
	if (!peer) {
		printk("Connected callback for unknown peer; disconnecting\n");
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}
	peer->connecting = false;

	/* Start service discovery */
	peer->press_subscribe_params.value_handle = 0U;
	peer->press_subscribe_params.ccc_handle = 0U;
	peer->sync_subscribe_params.value_handle = 0U;
	peer->sync_subscribe_params.ccc_handle = 0U;
	peer->press_chrc_handle = 0U;
	peer->press_value_handle = 0U;
	peer->sync_chrc_handle = 0U;
	peer->sync_value_handle = 0U;
	peer->svc_start_handle = 0U;
	peer->svc_end_handle = 0U;
	peer->sync_ready = false;
	peer->best_rtt_ms = UINT32_MAX;
	peer->offset_ms = 0;
	peer->sync_seq = 0;
	peer->last_sync_tx_ms = 0;
	peer->sync_rsp_count = 0;

	peer->discover_svc_params.uuid = BT_UUID_GAME_BUTTON_SERVICE;
	peer->discover_svc_params.func = discover_func;
	peer->discover_svc_params.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
	peer->discover_svc_params.end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE;
	peer->discover_svc_params.type = BT_GATT_DISCOVER_PRIMARY;

	err = bt_gatt_discover(conn, &peer->discover_svc_params);
	if (err) {
		printk("Discover failed (err %d)\n", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}

	printk("Starting service discovery...\n");
	maybe_scan_for_more();
}

static void referee_disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	printk("Disconnected from %s (reason 0x%02x)\n", addr, reason);
	struct button_peer *peer = peer_for_conn(conn);
	free_peer_slot(peer);

	/* Restart scanning for buttons */
	printk("Restarting scan...\n");
	maybe_scan_for_more();
}

BT_CONN_CB_DEFINE(referee_callbacks) = {
	.connected = referee_connected,
	.disconnected = referee_disconnected,
};

static int setup_referee_central(void)
{
	printk("Setting up Referee central...\n");
	printk("About to start BLE scanning...\n");
	
	printk("Max buttons to connect: %d\n", CONFIG_GAME_BUTTON_MAX_BUTTONS);

	/* Start scanning */
	int err = start_referee_scan();
	if (err) {
		printk("ERROR: Scanning failed to start (err %d)\n", err);
		return err;
	}

	printk("Referee scanning for Game Buttons...\n");
	printk("Scan started successfully, waiting for advertisements...\n");
	return 0;
}

#endif

int main(void)
{
	int err = 0;

#if defined(CONFIG_UART_CONSOLE) && defined(DT_CHOSEN_zephyr_console)
	const struct device *const dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
	uint32_t dtr = 0;

	/* Wait for console connection (USB CDC ACM) - only for UART console */
	printk("Waiting for console connection...\n");
	while (!dtr) {
		uart_line_ctrl_get(dev, UART_LINE_CTRL_DTR, &dtr);
		k_sleep(K_MSEC(100));
	}
#else
	/* RTT console - no need to wait */
	k_sleep(K_MSEC(500));  /* Give RTT time to initialize */
#endif

	printk("\n=== Game Button - Phase 1 Stage 1 ===\n");

#if defined(CONFIG_GAME_BUTTON_ROLE_REFEREE)
	printk("Role: REFEREE (Central)\n");
#elif defined(CONFIG_GAME_BUTTON_ROLE_BUTTON)
	if (strlen(CONFIG_GAME_BUTTON_LABEL) > 0) {
		printk("Role: BUTTON (Peripheral) - ID %d (%s)\n",
		       CONFIG_GAME_BUTTON_ID, CONFIG_GAME_BUTTON_LABEL);
	} else {
		printk("Role: BUTTON (Peripheral) - ID %d\n", CONFIG_GAME_BUTTON_ID);
	}
#else
	#error "No role defined! Use conf/referee.conf or conf/button.conf"
#endif

	printk("Initializing Bluetooth...\n");
	
	/* Enable Bluetooth */
	err = bt_enable(NULL);
	if (err) {
		printk("Bluetooth init failed (err %d)\n", err);
		return 0;
	}

	printk("Bluetooth initialized successfully\n");
	printk("Bluetooth device name: %s\n", bt_get_name());

#if defined(CONFIG_GAME_BUTTON_ROLE_BUTTON)
	printk("Setting up Button peripheral...\n");
	err = setup_button_peripheral();
	if (err) {
		printk("Button setup failed (err %d)\n", err);
		return 0;
	}
	printk("Button peripheral setup complete\n");
#elif defined(CONFIG_GAME_BUTTON_ROLE_REFEREE)
	printk("Setting up Referee central...\n");
	err = setup_referee_central();
	if (err) {
		printk("Referee setup failed (err %d)\n", err);
		return 0;
	}
	printk("Referee central setup complete\n");
#endif

	printk("System ready\n\n");

	/* Main loop */
	while (1) {
		k_sleep(K_SECONDS(10));
		LOG_DBG("[main] uptime=%u s", (uint32_t)(k_uptime_get_32() / 1000U));
#if defined(CONFIG_GAME_BUTTON_ROLE_REFEREE)
		static atomic_val_t last_reports;
		atomic_val_t now = atomic_get(&scan_reports);
		LOG_DBG("[scan] total=%ld (+%ld/s)", (long)now, (long)(now - last_reports));
		last_reports = now;
#endif
	}

	return 0;
}
