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

LOG_MODULE_REGISTER(game_button, LOG_LEVEL_INF);

/* Game Button Service UUID: 80370000-c9a4-4eba-8199-4156c55b18f2 */
#define BT_UUID_GAME_BUTTON_SERVICE_VAL \
	BT_UUID_128_ENCODE(0x80370000, 0xc9a4, 0x4eba, 0x8199, 0x4156c55b18f2)

/* PRESS Characteristic UUID: 80370001-c9a4-4eba-8199-4156c55b18f2 */
#define BT_UUID_PRESS_CHAR_VAL \
	BT_UUID_128_ENCODE(0x80370001, 0xc9a4, 0x4eba, 0x8199, 0x4156c55b18f2)

#define BT_UUID_GAME_BUTTON_SERVICE \
	BT_UUID_DECLARE_128(BT_UUID_GAME_BUTTON_SERVICE_VAL)
#define BT_UUID_PRESS_CHAR \
	BT_UUID_DECLARE_128(BT_UUID_PRESS_CHAR_VAL)

/* Press notification payload structure */
struct press_notification {
	uint8_t button_id;
	uint16_t seq;
	uint32_t uptime_ms;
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
static struct bt_conn *current_conn = NULL;

static void press_ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	notify_enabled = (value == BT_GATT_CCC_NOTIFY);
	printk("PRESS notifications %s\n", notify_enabled ? "enabled" : "disabled");
}

/* GATT Service Declaration */
BT_GATT_SERVICE_DEFINE(game_button_svc,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_GAME_BUTTON_SERVICE),
	BT_GATT_CHARACTERISTIC(BT_UUID_PRESS_CHAR,
			       BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_NONE,
			       NULL, NULL, NULL),
	BT_GATT_CCC(press_ccc_cfg_changed,
		    BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
);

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

	return bt_le_adv_start(&adv_param, ad, ARRAY_SIZE(ad), NULL, 0);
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

	int err = bt_gatt_notify(current_conn, &game_button_svc.attrs[2], 
				 &payload, sizeof(payload));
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
	int err;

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
static struct bt_conn *referee_conn;

/* Service UUID bytes as they appear in advertising data (little-endian). */
static const uint8_t game_button_service_uuid[] = { BT_UUID_GAME_BUTTON_SERVICE_VAL };

static uint8_t notify_cb(struct bt_conn *conn,
			 struct bt_gatt_subscribe_params *params,
			 const void *data, uint16_t length)
{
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

	if (length != sizeof(struct press_notification)) {
		printk("Invalid notification length: %d\n", length);
		return BT_GATT_ITER_CONTINUE;
	}

	const struct press_notification *press = data;
	printk(">>> PRESS: id=%d seq=%d uptime_ms=%u\n",
	       press->button_id, press->seq, press->uptime_ms);

	return BT_GATT_ITER_CONTINUE;
}

static struct bt_gatt_subscribe_params subscribe_params = {
	.notify = notify_cb,
	.value = BT_GATT_CCC_NOTIFY,
};

static void device_found(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
			 struct net_buf_simple *ad);

static struct bt_gatt_discover_params discover_svc_params;
static struct bt_gatt_discover_params discover_chrc_params;
static struct bt_gatt_discover_params discover_desc_params;

static uint16_t svc_start_handle;
static uint16_t svc_end_handle;
static uint16_t press_value_handle;

static void restart_referee_scan(void)
{
	struct bt_le_scan_param scan_param = {
		.type = BT_LE_SCAN_TYPE_ACTIVE,
		.options = BT_LE_SCAN_OPT_NONE,
		.interval = BT_GAP_SCAN_FAST_INTERVAL,
		.window = BT_GAP_SCAN_FAST_WINDOW,
	};

	bt_le_scan_start(&scan_param, device_found);
}

static uint8_t discover_func(struct bt_conn *conn,
			     const struct bt_gatt_attr *attr,
			     struct bt_gatt_discover_params *params)
{
	int err;

	if (!attr) {
		printk("Discovery complete (type=%u)\n", params->type);
		if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC && press_value_handle == 0U) {
			printk("PRESS characteristic not found; disconnecting\n");
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
		if (params->type == BT_GATT_DISCOVER_DESCRIPTOR && subscribe_params.ccc_handle == 0U) {
			printk("CCC descriptor not found; disconnecting\n");
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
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

		svc_start_handle = attr->handle;
		svc_end_handle = svc->end_handle;
		press_value_handle = 0U;
		subscribe_params.ccc_handle = 0U;
		subscribe_params.value_handle = 0U;

		discover_chrc_params.uuid = NULL; /* discover all characteristics; filter by UUID */
		discover_chrc_params.func = discover_func;
		discover_chrc_params.start_handle = svc_start_handle + 1;
		discover_chrc_params.end_handle = svc_end_handle;
		discover_chrc_params.type = BT_GATT_DISCOVER_CHARACTERISTIC;

		err = bt_gatt_discover(conn, &discover_chrc_params);
		if (err) {
			printk("Characteristic discovery start failed (err %d)\n", err);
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

		if (bt_uuid_cmp(chrc->uuid, BT_UUID_PRESS_CHAR) != 0) {
			return BT_GATT_ITER_CONTINUE;
		}

		press_value_handle = chrc->value_handle;
		printk("Found PRESS characteristic: value_handle=%u\n", press_value_handle);

		/* Now find CCC descriptor explicitly. */
		discover_desc_params.uuid = BT_UUID_GATT_CCC;
		discover_desc_params.func = discover_func;
		discover_desc_params.start_handle = press_value_handle + 1;
		discover_desc_params.end_handle = svc_end_handle;
		discover_desc_params.type = BT_GATT_DISCOVER_DESCRIPTOR;

		err = bt_gatt_discover(conn, &discover_desc_params);
		if (err) {
			printk("Descriptor discovery start failed (err %d)\n", err);
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}

		return BT_GATT_ITER_STOP;
	}

	if (params->type == BT_GATT_DISCOVER_DESCRIPTOR) {
		if (bt_uuid_cmp(attr->uuid, BT_UUID_GATT_CCC) != 0) {
			return BT_GATT_ITER_CONTINUE;
		}

		subscribe_params.notify = notify_cb;
		subscribe_params.value = BT_GATT_CCC_NOTIFY;
		subscribe_params.value_handle = press_value_handle;
		subscribe_params.ccc_handle = attr->handle;

		printk("Subscribing: value_handle=%u ccc_handle=%u\n",
		       subscribe_params.value_handle, subscribe_params.ccc_handle);

		err = bt_gatt_subscribe(conn, &subscribe_params);
		if (err && err != -EALREADY) {
			printk("Subscribe failed (err %d)\n", err);
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		} else {
			printk("Subscribed to PRESS notifications\n");
		}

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
	int err;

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

	/* Stop scanning */
	err = bt_le_scan_stop();
	if (err) {
		printk("Stop scan failed (err %d)\n", err);
		return;
	}

	/* Connect to the device */
	if (referee_conn != NULL) {
		/* Already connecting/connected; ignore additional advertisements. */
		return;
	}

	struct bt_conn *conn = NULL;
	err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN,
				BT_LE_CONN_PARAM_DEFAULT, &conn);
	if (err) {
		printk("Create connection failed (err %d)\n", err);
		/* Restart scanning */
		restart_referee_scan();
		return;
	}

	referee_conn = conn;
	printk("Connecting...\n");
}

static void referee_connected(struct bt_conn *conn, uint8_t err)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (err) {
		printk("Failed to connect to %s (err %d)\n", addr, err);
		if (referee_conn) {
			bt_conn_unref(referee_conn);
			referee_conn = NULL;
		}
		/* Restart scanning */
		restart_referee_scan();
		return;
	}

	printk("Connected to %s\n", addr);

	/* Start service discovery */
	subscribe_params.value_handle = 0U;
	subscribe_params.ccc_handle = 0U;
	press_value_handle = 0U;
	svc_start_handle = 0U;
	svc_end_handle = 0U;

	discover_svc_params.uuid = BT_UUID_GAME_BUTTON_SERVICE;
	discover_svc_params.func = discover_func;
	discover_svc_params.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
	discover_svc_params.end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE;
	discover_svc_params.type = BT_GATT_DISCOVER_PRIMARY;

	err = bt_gatt_discover(conn, &discover_svc_params);
	if (err) {
		printk("Discover failed (err %d)\n", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}

	printk("Starting service discovery...\n");
}

static void referee_disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	printk("Disconnected from %s (reason 0x%02x)\n", addr, reason);
	if (referee_conn) {
		bt_conn_unref(referee_conn);
		referee_conn = NULL;
	}

	/* Restart scanning for buttons */
	printk("Restarting scan...\n");
	restart_referee_scan();
}

BT_CONN_CB_DEFINE(referee_callbacks) = {
	.connected = referee_connected,
	.disconnected = referee_disconnected,
};

static int setup_referee_central(void)
{
	int err;

	printk("Setting up Referee central...\n");
	printk("About to start BLE scanning...\n");
	
	/* Configure scan parameters */
	struct bt_le_scan_param scan_param = {
		.type = BT_LE_SCAN_TYPE_ACTIVE,
		.options = BT_LE_SCAN_OPT_NONE,
		.interval = BT_GAP_SCAN_FAST_INTERVAL,
		.window = BT_GAP_SCAN_FAST_WINDOW,
	};
	
	/* Start scanning */
	err = bt_le_scan_start(&scan_param, device_found);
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
	int err;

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
	printk("Role: BUTTON (Peripheral) - ID %d\n", CONFIG_GAME_BUTTON_ID);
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
