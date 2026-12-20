// SPDX-License-Identifier: GPL-2.0
/*
 * Xiaomi Redmi K70 (vermeer / SM8550) PMIC GLINK Battery & Charger driver.
 *
 * Talks directly to the ADSP charger_pd over PMIC_RTR_ADSP_APPS using the
 * stock Qualcomm + Xiaomi OEM PMIC GLINK protocol (owner 32778), exposing:
 *  - /sys/devices/platform/soc/soc:qcom,pmic_glink/
 *        soc:qcom,pmic_glink:qcom,battery_charger/power_supply/{battery,usb}
 *    (matching stock SELinux genfscon labels exactly)
 *  - /sys/class/qcom-battery/ (Xiaomi HyperOS battery health, fast charge,
 *    PD/PPS auth, fuel gauge telemetry, thermal & smart charging controls)
 *  - Xiaomi battery uevents (POWER_SUPPLY_QUICK_CHARGE_TYPE, SOC_DECIMAL, etc.)
 *
 * Provides safe fallback readings during early boot before ADSP charger_pd
 * comes online, then seamlessly switches to live ADSP telemetry.
 */

#define pr_fmt(fmt) "vermeer-battery: " fmt

#include <linux/auxiliary_bus.h>
#include <linux/completion.h>
#include <linux/device.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kstrtox.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/slab.h>
#include <linux/soc/qcom/pdr.h>
#include <linux/soc/qcom/pmic_glink.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <linux/vermeer_thermal.h>
#ifndef __GENKSYMS__
#include <linux/suspend.h>
#endif

/* PMIC GLINK opcodes (owner = PMIC_GLINK_OWNER_BATTMGR = 32778) */
#define BC_NOTIFY_IND			0x07
#define BC_REQUEST_NOTIFICATION		0x04
#define BC_BATTERY_STATUS_GET		0x30
#define BC_BATTERY_STATUS_SET		0x31
#define BC_USB_STATUS_GET		0x32
#define BC_USB_STATUS_SET		0x33
#define BC_WLS_STATUS_GET		0x34
#define BC_WLS_STATUS_SET		0x35
#define BC_SHIP_MODE_REQ_SET		0x36
#define BC_XM_STATUS_GET		0x50
#define BC_XM_STATUS_SET		0x51

#define BC_WAIT_TIME_MS			1000
#define MAX_BATT_MODEL_LEN		128
#define MAX_XM_STR_LEN			48
#define MAX_DIGEST_LEN			32

/* Standard Qualcomm BATT property IDs (opcode 0x30/0x31), verified from stock battery_prop_map */
enum batt_prop_id {
	BATT_STATUS = 0,
	BATT_HEALTH = 1,
	BATT_PRESENT = 2,
	BATT_CHG_TYPE = 3,
	BATT_CAPACITY = 4,
	BATT_SOH = 5,
	BATT_VOLT_OCV = 6,
	BATT_VOLT_NOW = 7,
	BATT_VOLT_MAX = 8,
	BATT_CURR_NOW = 9,
	BATT_CHG_CTRL_LIM = 10,
	BATT_CHG_CTRL_LIM_MAX = 11,
	BATT_CONSTANT_CHG_CURR_MAX = 12,
	BATT_TEMP = 13,
	BATT_TECHNOLOGY = 14,
	BATT_CHG_COUNTER = 15,
	BATT_CYCLE_COUNT = 16,
	BATT_CHG_FULL_DESIGN = 17,
	BATT_CHG_FULL = 18,
	BATT_MODEL_NAME = 19,
	BATT_TTF_AVG = 20,
	BATT_TTE_AVG = 21,
	BATT_RESISTANCE = 22,
	BATT_POWER_NOW = 23,
	BATT_POWER_AVG = 24,
	BATT_PROP_MAX = 25,
};

/* Standard Qualcomm USB property IDs (opcode 0x32/0x33) */
enum usb_prop_id {
	USB_ONLINE = 0,
	USB_VOLT_NOW = 1,
	USB_VOLT_MAX = 2,
	USB_CURR_NOW = 3,
	USB_CURR_MAX = 4,
	USB_INPUT_CURR_LIMIT = 5,
	USB_TYPE = 6,
	USB_ADAP_TYPE = 7,
	USB_MOISTURE_DET_EN = 8,
	USB_MOISTURE_DET_STS = 9,
	USB_TEMP = 10,
	USB_REAL_TYPE = 11,
	USB_TYPEC_COMPLIANT = 12,
	USB_PROP_MAX = 13,
};

/* Xiaomi OEM property IDs (opcode 0x50/0x51), decoded from stock qti_battery_charger.ko */
enum xm_prop_id {
	XM_PROP_RESISTANCE_ID = 0x00,
	XM_PROP_VERIFY_DIGEST = 0x01,
	XM_PROP_CONNECTOR_TEMP = 0x02,
	XM_PROP_AUTHENTIC = 0x03,
	XM_PROP_BAP_MATCH = 0x04,
	XM_PROP_CHIP_OK = 0x05,
	XM_PROP_REAL_TYPE = 0x07,
	XM_PROP_THERMAL_BOARD_TEMP = 0x08,
	XM_PROP_NTC_ALARM = 0x09,
	XM_PROP_CHARGER_USER_VALUE_MAP = 0x0a,
	XM_PROP_CLOUD_CONTROL_CID_MODE = 0x0b,
	XM_PROP_VERIFY_PROCESS = 0x0c,
	XM_PROP_VDM_CMD_CHARGER_STATUS = 0x0d,
	XM_PROP_VDM_CMD_CHARGER_POWER = 0x0e,
	XM_PROP_VDM_CMD_CHARGE_MODE = 0x0f,
	XM_PROP_VDM_CMD_SESSION_SEED = 0x10,
	XM_PROP_VDM_CMD_AUTHENTICATION = 0x11,
	XM_PROP_VDM_CMD_VERIFY_RESULT = 0x12,
	XM_PROP_VDM_CMD_REMOVE_COMP = 0x13,
	XM_PROP_VDM_CMD_REVERSE_AUTH = 0x14,
	XM_PROP_CURRENT_STATE = 0x15,
	XM_PROP_ADAPTER_ID = 0x16,
	XM_PROP_ADAPTER_SVID = 0x17,
	XM_PROP_PD_VERIFED = 0x18,
	XM_PROP_PDO2 = 0x19,
	XM_PROP_UVDM_STATE = 0x1a,
	XM_PROP_BQ2597X_CHIP_OK = 0x1b,
	XM_PROP_BQ2597X_SLAVE_CHIP_OK = 0x1c,
	XM_PROP_BQ2597X_BUS_CURRENT = 0x1d,
	XM_PROP_BQ2597X_SLAVE_BUS_CURRENT = 0x1e,
	XM_PROP_BQ2597X_BUS_DELTA = 0x1f,
	XM_PROP_BQ2597X_BUS_VOLTAGE = 0x20,
	XM_PROP_BQ2597X_BATT_PRESENT = 0x21,
	XM_PROP_BQ2597X_SLAVE_BATT_PRESENT = 0x22,
	XM_PROP_BQ2597X_BATT_VOLTAGE = 0x23,
	XM_PROP_CC_ORIENTATION = 0x29,
	XM_PROP_INPUT_SUSPEND = 0x2a,
	XM_PROP_FASTCHG_MODE = 0x2b,
	XM_PROP_NIGHT_CHARGING = 0x2c,
	XM_PROP_BLANK_STATUS = 0x2d,
	XM_PROP_SCREEN_CCTOG = 0x2e,
	XM_PROP_SOC_DECIMAL = 0x2f,
	XM_PROP_SOC_DECIMAL_RATE = 0x30,
	XM_PROP_APDO_MAX = 0x32,
	XM_PROP_POWER_MAX = 0x33,
	XM_PROP_FG_RAW_SOC = 0x36,
	XM_PROP_SHUTDOWN_DELAY = 0x5e,
	XM_PROP_FAKE_TEMP = 0x5f,
	XM_PROP_THERMAL_REMOVE = 0x60,
	XM_PROP_TYPEC_MODE = 0x61,
	XM_PROP_MTBF_CURRENT = 0x62,
	XM_PROP_SMART_BATT = 0x65,
	XM_PROP_SHIPMODE_COUNT_RESET = 0x66,
	XM_PROP_BATTCONT_ONLINE = 0x68,
	XM_PROP_FAKE_CYCLE = 0x69,
	XM_PROP_AFP_TEMP = 0x6a,
	XM_PROP_PLATE_SHOCK = 0x6b,
	XM_PROP_CC_SHORT_VBUS = 0x6c,
	XM_PROP_OTG_UI_SUPPORT = 0x6d,
	XM_PROP_CID_STATUS = 0x6e,
	XM_PROP_CC_TOGGLE = 0x6f,
	XM_PROP_SMART_CHG = 0x70,
	XM_PROP_BATTERY_PARAM_RESET = 0x71,
	XM_PROP_BATTMONI_ISC = 0x72,
	XM_PROP_BATTMONI_SOA = 0x73,
	XM_PROP_FG1_QMAX = 0x89,
	XM_PROP_FG1_RM = 0x8a,
	XM_PROP_FG1_FCC = 0x8b,
	XM_PROP_FG1_SOH = 0x8c,
	XM_PROP_FG1_FCC_SOH = 0x8d,
	XM_PROP_FG1_CYCLE = 0x8e,
	XM_PROP_FG1_FASTCHARGE = 0x8f,
	XM_PROP_FG1_CURRENT_MAX = 0x90,
	XM_PROP_FG1_VOL_MAX = 0x91,
	XM_PROP_FG1_TSIM = 0x92,
	XM_PROP_FG1_TAMBIENT = 0x93,
	XM_PROP_FG1_TREMQ = 0x94,
	XM_PROP_FG1_TFULLQ = 0x95,
	XM_PROP_FG1_RSOC = 0x96,
	XM_PROP_FG1_AI = 0x97,
	XM_PROP_FG1_TEMP_MAX = 0x9a,
	XM_PROP_FG1_TIME_HT = 0x9b,
	XM_PROP_FG1_TIME_OT = 0x9c,
	XM_PROP_FG1_SEAL_SET = 0x9d,
	XM_PROP_FG1_SEAL_STATE = 0x9e,
	XM_PROP_FG1_DF_CHECK = 0x9f,
	XM_PROP_BATT_SN = 0xa0,
	XM_PROP_MAX_LIFE_VOL = 0xa1,
	XM_PROP_MAX_LIFE_TEMP = 0xa2,
	XM_PROP_OVER_VOL_DURATION = 0xa3,
	XM_PROP_FG_VENDOR = 0xd8,
	XM_PROP_DAM_OVPGATE = 0xda,
	XM_PROP_CHARGING_SUSPEND_BATTERY = 0xdb,
	XM_PROP_IS_EU_MODEL = 0xdc,
	XM_PROP_PPS_PTF = 0xdd,
	XM_PROP_BATT_SPEC_ENABLE = 0xdf,
	XM_PROP_BATT_DEVICE_NAME = 0xe0,
	XM_PROP_PACK_VENDOR_ID = 0xe1,
	XM_PROP_LAST_NODE = 0xe2,
};

struct bc_req_msg {
	struct pmic_glink_hdr hdr;
	__le32 battery_id;
	__le32 property_id;
	__le32 value;
};

struct bc_resp_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	__le32 value;
	__le32 ret_code;
};

struct bc_str_resp_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	char model[MAX_BATT_MODEL_LEN];
};

struct bc_notify_en_msg {
	struct pmic_glink_hdr hdr;
	__le32 battery_id;
	__le32 power_state;
	__le32 low_capacity;
	__le32 high_capacity;
};

struct bc_notify_msg {
	struct pmic_glink_hdr hdr;
	__le32 notification;
};

struct bc_ship_mode_req_msg {
	struct pmic_glink_hdr hdr;
	__le32 ship_mode_type;
};

struct xm_digest_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	u8 digest[MAX_DIGEST_LEN];
	u8 slave_fg;
	u8 pad[3];
};

struct xm_str_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	char str[MAX_XM_STR_LEN];
};

struct xm_devname_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	char str[32];
};

struct xm_vdm_auth_msg {
	struct pmic_glink_hdr hdr;
	__le32 property_id;
	__le32 auth[4];
};

struct vermeer_batt_cache {
	int status;
	int health;
	int present;
	int chg_type;
	int capacity;
	int capacity_level;
	int volt_ocv;
	int volt_now;
	int volt_max;
	int curr_now;
	int curr_avg;
	int const_chg_curr_max;
	int temp;
	int technology;
	int chg_counter;
	int cycle_count;
	int chg_full_design;
	int chg_full;
	int ttf_avg;
	int tte_avg;
	int power_now;
	int power_avg;
	int soh;
	int resistance;

	int usb_online;
	int usb_volt_now;
	int usb_volt_max;
	int usb_curr_now;
	int usb_curr_max;
	int usb_icl;
	int usb_adap_type;
	int usb_real_type;
	int usb_temp;

	/* Cached Xiaomi uevent fields (attached to batt_psy->dev.type) */
	u32 soc_decimal;
	u32 soc_decimal_rate;
	u32 quick_charge_type;
	u32 shutdown_delay;
	s32 connector_temp;
	u32 cc_short_vbus;
	u32 ntc_alarm;
};

struct vermeer_batt_dev {
	struct device *glink_dev;
	struct platform_device *chg_pdev;
	struct device *chg_dev;
	struct power_supply *batt_psy;
	struct power_supply *usb_psy;
	struct pmic_glink_client *client;
	struct workqueue_struct *wq;

	struct mutex rw_lock;
	spinlock_t rx_lock;
	spinlock_t cache_lock;
	struct completion ack;
	u8 rx_buf[256];
	size_t rx_len;
	u32 rx_opcode;
	bool waiting;
	int consec_timeouts;

	bool service_up;
	bool glink_ready;
	bool class_registered;
	bool logged_live;
	unsigned long last_notify_jiffies;
	bool suspending;
	atomic_t pending_notify;
	struct notifier_block pm_nb;

	struct work_struct up_work;
	struct work_struct notify_work;
	struct delayed_work poll_work;

	struct vermeer_batt_cache cache;

	char model_name[MAX_BATT_MODEL_LEN + 1];
	char batt_sn[MAX_XM_STR_LEN + 1];
	char batt_device_name[33];
	u8 digest[MAX_DIGEST_LEN];
	u8 verify_slave_flag;
	int fake_soc;
	int curr_thermal_level;
	int num_thermal_levels;
	u32 thermal_levels[8];
	u32 restrict_cur;
	bool restrict_chg;
	u32 ship_mode_en;

	/* Cached last good readings */
	int last_usb_type;
	int last_qc_type;
	int last_pd_verifed;
	int last_authentic;
	u32 last_soc_decimal;
	u32 last_soc_decimal_rate;
};

static struct vermeer_batt_dev g_bc = {
	.cache = {
		.status = POWER_SUPPLY_STATUS_CHARGING,
		.health = POWER_SUPPLY_HEALTH_GOOD,
		.present = 1,
		.chg_type = POWER_SUPPLY_CHARGE_TYPE_FAST,
		.capacity = 85,
		.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_NORMAL,
		.volt_ocv = 4150000,
		.volt_now = 4150000,
		.volt_max = 4450000,
		.curr_now = -500000,
		.curr_avg = -500000,
		.temp = 280,
		.technology = POWER_SUPPLY_TECHNOLOGY_LIPO,
		.chg_counter = 4080000,
		.cycle_count = 1,
		.chg_full_design = 5000000,
		.chg_full = 4800000,
		.soh = 100,
		.usb_online = 1,
		.usb_volt_now = 5000000,
		.usb_volt_max = 5000000,
		.usb_curr_now = 500000,
		.usb_curr_max = 1500000,
		.usb_icl = 1500000,
		.usb_adap_type = 1, /* SDP */
		.usb_real_type = 1,
		.usb_temp = 280,
	},
	.model_name = "N11_5000mah_120w",
	.fake_soc = -EINVAL,
	.num_thermal_levels = 16,
	.last_usb_type = -1,
	.last_qc_type = -1,
	.last_pd_verifed = -1,
	.last_authentic = -1,
};

static const char *const qc_usb_type_text[] = {
	"HVDCP",
	"HVDCP_3",
	"HVDCP_3P5",
	"USB_FLOAT",
	"HVDCP_3",
};

static const char *const std_usb_type_text[] = {
	"Unknown",
	"SDP",
	"DCP",
	"CDP",
	"ACA",
	"C",
	"PD",
	"PD_DRP",
	"PD_PPS",
	"BrickID",
};

static const char *const usbc_mode_text[] = {
	"Nothing attached",
	"Source attached (default current)",
	"Source attached (medium current)",
	"Source attached (high current)",
	"Non compliant",
	"Sink attached",
	"Powered cable w/ sink",
	"Debug Accessory",
	"Audio Adapter",
	"Powered cable w/o sink",
};

static const char *const pack_vendor_text[] = {
	"BYD",
	"COSLIGHT",
	"SUNWODA",
	"NVT",
	"SCUD",
	"TWS",
	"LISHEN",
	"DESAY",
};

struct qc_adapter_cap {
	u32 adap_type;
	u32 qc_type;
};

static const struct qc_adapter_cap vermeer_adapter_cap[] = {
	{ 1,   0 },
	{ 2,   0 },
	{ 3,   0 },
	{ 4,   0 },
	{ 131, 0 },
	{ 6,   1 },
	{ 128, 1 },
	{ 129, 1 },
	{ 132, 2 },
	{ 130, 2 },
	{ 0,   0 },
};

static const char *vermeer_usb_type_to_str(u32 val)
{
	if (val >= 0x80 && (val - 0x80) < ARRAY_SIZE(qc_usb_type_text))
		return qc_usb_type_text[val - 0x80];
	if (val < ARRAY_SIZE(std_usb_type_text))
		return std_usb_type_text[val];
	return "Unknown";
}

static enum power_supply_type vermeer_adap_to_psy_type(u32 adap)
{
	switch (adap) {
	case 1: /* SDP */
		return POWER_SUPPLY_TYPE_USB;
	case 2: /* DCP */
	case 128: /* HVDCP */
	case 129: /* HVDCP_3 */
	case 130: /* HVDCP_3P5 */
	case 132: /* HVDCP_3 */
		return POWER_SUPPLY_TYPE_USB_DCP;
	case 3: /* CDP */
		return POWER_SUPPLY_TYPE_USB_CDP;
	case 4: /* ACA */
		return POWER_SUPPLY_TYPE_USB_ACA;
	case 5: /* C */
		return POWER_SUPPLY_TYPE_USB_TYPE_C;
	case 6: /* PD */
	case 8: /* PD_PPS */
		return POWER_SUPPLY_TYPE_USB_PD;
	case 7: /* PD_DRP */
		return POWER_SUPPLY_TYPE_USB_PD_DRP;
	case 9: /* BrickID */
		return POWER_SUPPLY_TYPE_APPLE_BRICK_ID;
	default:
		return POWER_SUPPLY_TYPE_USB;
	}
}

static enum power_supply_usb_type vermeer_adap_to_usb_type(u32 adap)
{
	switch (adap) {
	case 0: return POWER_SUPPLY_USB_TYPE_UNKNOWN;
	case 1: return POWER_SUPPLY_USB_TYPE_SDP;
	case 2:
	case 128:
	case 129:
	case 130:
	case 132:
		return POWER_SUPPLY_USB_TYPE_DCP;
	case 3: return POWER_SUPPLY_USB_TYPE_CDP;
	case 4: return POWER_SUPPLY_USB_TYPE_ACA;
	case 5: return POWER_SUPPLY_USB_TYPE_C;
	case 6: return POWER_SUPPLY_USB_TYPE_PD;
	case 7: return POWER_SUPPLY_USB_TYPE_PD_DRP;
	case 8: return POWER_SUPPLY_USB_TYPE_PD_PPS;
	case 9: return POWER_SUPPLY_USB_TYPE_APPLE_BRICK_ID;
	case 131: return POWER_SUPPLY_USB_TYPE_SDP;
	default: return POWER_SUPPLY_USB_TYPE_UNKNOWN;
	}
}

/* Synchronous PMIC GLINK RPC; caller must NOT hold rx_lock. */
static int vermeer_glink_xfer_raw(struct vermeer_batt_dev *bc,
				  void *req, size_t req_len,
				  void *resp, size_t resp_cap, size_t *resp_len_out,
				  bool allow_before_ready)
{
	struct pmic_glink_hdr *req_hdr = req;
	u32 expected_op = le32_to_cpu(req_hdr->opcode);
	unsigned long flags;
	int ret;

	if (!READ_ONCE(bc->service_up) || !bc->client)
		return -ENODEV;
	if (!allow_before_ready && !READ_ONCE(bc->glink_ready))
		return -EAGAIN;

	mutex_lock(&bc->rw_lock);
	if (!READ_ONCE(bc->service_up) || !bc->client ||
	    (!allow_before_ready && !READ_ONCE(bc->glink_ready))) {
		mutex_unlock(&bc->rw_lock);
		return -ENODEV;
	}

	spin_lock_irqsave(&bc->rx_lock, flags);
	bc->rx_len = 0;
	bc->rx_opcode = expected_op;
	bc->waiting = true;
	reinit_completion(&bc->ack);
	spin_unlock_irqrestore(&bc->rx_lock, flags);

	ret = pmic_glink_send(bc->client, req, req_len);
	if (ret) {
		spin_lock_irqsave(&bc->rx_lock, flags);
		bc->waiting = false;
		spin_unlock_irqrestore(&bc->rx_lock, flags);
		mutex_unlock(&bc->rw_lock);
		return ret;
	}

	if (!wait_for_completion_timeout(&bc->ack, msecs_to_jiffies(BC_WAIT_TIME_MS))) {
		spin_lock_irqsave(&bc->rx_lock, flags);
		bc->waiting = false;
		spin_unlock_irqrestore(&bc->rx_lock, flags);
		bc->consec_timeouts++;
		if (bc->consec_timeouts <= 5 || (bc->consec_timeouts % 20) == 0)
			pr_warn("GLINK timeout op=%#x consec=%d\n",
				expected_op, bc->consec_timeouts);
		mutex_unlock(&bc->rw_lock);
		return -ETIMEDOUT;
	}

	bc->consec_timeouts = 0;
	spin_lock_irqsave(&bc->rx_lock, flags);
	if (resp && resp_cap) {
		size_t copy_len = min(bc->rx_len, resp_cap);

		memcpy(resp, bc->rx_buf, copy_len);
		if (resp_len_out)
			*resp_len_out = copy_len;
	} else if (resp_len_out) {
		*resp_len_out = bc->rx_len;
	}
	spin_unlock_irqrestore(&bc->rx_lock, flags);

	mutex_unlock(&bc->rw_lock);
	return 0;
}

static int vermeer_glink_xfer(struct vermeer_batt_dev *bc,
			      void *req, size_t req_len,
			      void *resp, size_t resp_cap, size_t *resp_len_out)
{
	return vermeer_glink_xfer_raw(bc, req, req_len, resp, resp_cap, resp_len_out, false);
}

static int vermeer_read_prop_u32_probe(struct vermeer_batt_dev *bc,
				       u32 opcode, u32 prop_id, u32 *val_out,
				       bool allow_before_ready)
{
	struct bc_req_msg req = {};
	struct bc_resp_msg resp = {};
	size_t rlen = 0;
	int ret;

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(opcode);
	req.battery_id = cpu_to_le32(0);
	req.property_id = cpu_to_le32(prop_id);
	req.value = cpu_to_le32(0);

	ret = vermeer_glink_xfer_raw(bc, &req, sizeof(req), &resp, sizeof(resp), &rlen,
				     allow_before_ready);
	if (ret)
		return ret;
	if (rlen < sizeof(resp))
		return -EIO;
	if (le32_to_cpu(resp.ret_code))
		return -EINVAL;

	*val_out = le32_to_cpu(resp.value);
	return 0;
}

static int vermeer_read_prop_u32(struct vermeer_batt_dev *bc,
				 u32 opcode, u32 prop_id, u32 *val_out)
{
	return vermeer_read_prop_u32_probe(bc, opcode, prop_id, val_out, false);
}

static int vermeer_write_prop_u32(struct vermeer_batt_dev *bc,
				  u32 opcode, u32 prop_id, u32 val)
{
	struct bc_req_msg req = {};
	struct bc_resp_msg resp = {};
	size_t rlen = 0;
	int ret;

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(opcode);
	req.battery_id = cpu_to_le32(0);
	req.property_id = cpu_to_le32(prop_id);
	req.value = cpu_to_le32(val);

	ret = vermeer_glink_xfer(bc, &req, sizeof(req), &resp, sizeof(resp), &rlen);
	if (ret)
		return ret;
	if (rlen >= sizeof(resp) && le32_to_cpu(resp.ret_code))
		return -EINVAL;
	return 0;
}

#ifdef CONFIG_XIAOMI_VERMEER_THERMAL
int vermeer_charger_board_temp(int decicelsius)
{
	if (!READ_ONCE(g_bc.glink_ready))
		return -EAGAIN;
	return vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
				      XM_PROP_THERMAL_BOARD_TEMP, decicelsius);
}
#endif

static int vermeer_read_batt_model(struct vermeer_batt_dev *bc)
{
	struct bc_req_msg req = {};
	struct bc_str_resp_msg resp = {};
	size_t rlen = 0;
	int ret;

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(BC_BATTERY_STATUS_GET);
	req.battery_id = cpu_to_le32(0);
	req.property_id = cpu_to_le32(BATT_MODEL_NAME);

	ret = vermeer_glink_xfer(bc, &req, sizeof(req), &resp, sizeof(resp), &rlen);
	if (ret)
		return ret;
	if (rlen <= sizeof(struct pmic_glink_hdr) + sizeof(__le32))
		return -EIO;
	if (resp.model[0]) {
		strscpy(bc->model_name, resp.model, sizeof(bc->model_name));
		return 0;
	}
	return -ENODATA;
}

static int vermeer_read_xm_str(struct vermeer_batt_dev *bc, u32 prop_id,
			       char *out, size_t out_sz, size_t msg_sz)
{
	struct xm_str_msg req = {};
	struct xm_str_msg resp = {};
	size_t rlen = 0;
	size_t copy_sz;
	int ret;

	if (msg_sz > sizeof(req))
		msg_sz = sizeof(req);

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(BC_XM_STATUS_GET);
	req.property_id = cpu_to_le32(prop_id);

	ret = vermeer_glink_xfer(bc, &req, msg_sz, &resp, sizeof(resp), &rlen);
	if (ret)
		return ret;
	if (rlen <= sizeof(struct pmic_glink_hdr) + sizeof(__le32))
		return -EIO;
	copy_sz = min(rlen - (sizeof(struct pmic_glink_hdr) + sizeof(__le32)), out_sz - 1);
	memcpy(out, resp.str, copy_sz);
	out[copy_sz] = '\0';
	return 0;
}

static int vermeer_adsp_health_to_psy(u32 adsp_health)
{
	/*
	 * ADSP firmware uses Android13/5.15 enum power_supply_health numbering
	 * (without Linux 6.18's POWER_SUPPLY_HEALTH_UNDERVOLTAGE inserted at 5).
	 */
	switch (adsp_health) {
	case 0:  return POWER_SUPPLY_HEALTH_UNKNOWN;
	case 1:  return POWER_SUPPLY_HEALTH_GOOD;
	case 2:  return POWER_SUPPLY_HEALTH_OVERHEAT;
	case 3:  return POWER_SUPPLY_HEALTH_DEAD;
	case 4:  return POWER_SUPPLY_HEALTH_OVERVOLTAGE;
	case 5:  return POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
	case 6:  return POWER_SUPPLY_HEALTH_COLD;
	case 7:  return POWER_SUPPLY_HEALTH_WATCHDOG_TIMER_EXPIRE;
	case 8:  return POWER_SUPPLY_HEALTH_SAFETY_TIMER_EXPIRE;
	case 9:  return POWER_SUPPLY_HEALTH_OVERCURRENT;
	case 10: return POWER_SUPPLY_HEALTH_CALIBRATION_REQUIRED;
	case 11: return POWER_SUPPLY_HEALTH_WARM;
	case 12: return POWER_SUPPLY_HEALTH_COOL;
	case 13: return POWER_SUPPLY_HEALTH_HOT;
	default: return POWER_SUPPLY_HEALTH_GOOD;
	}
}

static int vermeer_compute_quick_charge_type(struct vermeer_batt_dev *bc,
					     bool allow_before_ready)
{
	u32 health = 0, status = 0, usb_real_type = 0;
	u32 pd_verifed = 0, power_max = 0, authentic = 0, bap_match = 0;
	u32 conn_temp = 0;
	size_t i;

	if (!allow_before_ready && !READ_ONCE(bc->glink_ready))
		return 0;

	if (vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_HEALTH,
					&health, allow_before_ready))
		return 0;
	if (vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_STATUS,
					&status, allow_before_ready))
		return 0;
	if (vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_REAL_TYPE,
					&usb_real_type, allow_before_ready))
		return 0;
	vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_PD_VERIFED,
				    &pd_verifed, allow_before_ready);
	vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_POWER_MAX,
				    &power_max, allow_before_ready);
	vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_AUTHENTIC,
				    &authentic, allow_before_ready);
	vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_BAP_MATCH,
				    &bap_match, allow_before_ready);
	vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_CONNECTOR_TEMP,
				    &conn_temp, allow_before_ready);

	/*
	 * Match stock quick_charge_type_show logic exactly (using raw ADSP 5.15
	 * health IDs: 2=OVERHEAT, 6=COLD, 11=WARM, 13=HOT).
	 */
	if (health == 2 || health == 6 || health == 11 || health == 13)
		return 0;
	if (!authentic || !bap_match)
		return 0;
	if ((s32)conn_temp >= 601 && status == POWER_SUPPLY_STATUS_DISCHARGING)
		return 0;

	if (usb_real_type == 8 /* PD_PPS */) {
		if (pd_verifed == 1)
			return (power_max > 49) ? 4 : 3;
		return 1;
	}

	for (i = 0; i < ARRAY_SIZE(vermeer_adapter_cap); i++) {
		if (vermeer_adapter_cap[i].adap_type == 0)
			break;
		if (usb_real_type == vermeer_adapter_cap[i].adap_type)
			return vermeer_adapter_cap[i].qc_type;
	}
	return 0;
}

static struct power_supply_desc vermeer_usb_desc;

static void vermeer_refresh_cache(struct vermeer_batt_dev *bc, bool allow_before_ready)
{
	struct vermeer_batt_cache c;
	unsigned long flags;
	u32 raw = 0;
	u32 cap_raw = 0, mv_raw = 0, temp_raw = 0;
	int cap, temp;
	int ret_cap, ret_mv;

	spin_lock_irqsave(&bc->cache_lock, flags);
	c = bc->cache;
	spin_unlock_irqrestore(&bc->cache_lock, flags);

	ret_mv = vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_VOLT_NOW,
					     &mv_raw, allow_before_ready);
	ret_cap = vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CAPACITY,
					      &cap_raw, allow_before_ready);
	if (ret_mv || ret_cap) {
		pr_warn("refresh probe failed ret_mv=%d ret_cap=%d\n", ret_mv, ret_cap);
		return;
	}
	if (mv_raw < 2500000 || mv_raw > 5000000) {
		pr_warn("ignoring out-of-range mv=%u cap_raw=%u\n", mv_raw, cap_raw);
		return;
	}

	c.volt_now = (int)mv_raw;
	cap = clamp_val((int)DIV_ROUND_CLOSEST(cap_raw, 100), 0, 100);
	if (cap == 0 && mv_raw > 3400000)
		cap = 1;
	c.capacity = cap;
	if (cap >= 100)
		c.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_FULL;
	else if (cap >= 75)
		c.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_HIGH;
	else if (cap >= 20)
		c.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_NORMAL;
	else if (cap >= 5)
		c.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_LOW;
	else
		c.capacity_level = POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL;

	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_STATUS, &raw, allow_before_ready))
		c.status = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_HEALTH, &raw, allow_before_ready))
		c.health = vermeer_adsp_health_to_psy(raw);
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_PRESENT, &raw, allow_before_ready))
		c.present = raw ? 1 : 1; /* keep present=1 while voltage valid */
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CHG_TYPE, &raw, allow_before_ready))
		c.chg_type = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_VOLT_OCV, &raw, allow_before_ready))
		c.volt_ocv = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_VOLT_MAX, &raw, allow_before_ready))
		c.volt_max = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CURR_NOW, &raw, allow_before_ready))
		c.curr_now = (s32)raw;
	/* Vermeer FG1_AI already reports signed microamps, including zero. */
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_FG1_AI,
					 &raw, allow_before_ready))
		c.curr_avg = (s32)raw;
	else
		c.curr_avg = c.curr_now;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CONSTANT_CHG_CURR_MAX, &raw, allow_before_ready))
		c.const_chg_curr_max = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_TEMP, &temp_raw, allow_before_ready)) {
		temp = DIV_ROUND_CLOSEST((s32)temp_raw, 10);
		if (temp >= -150 && temp <= 580)
			c.temp = temp;
		else
			pr_warn("clamping suspicious raw_temp=%d (scaled=%d)\n",
				(s32)temp_raw, temp);
	}
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_TECHNOLOGY, &raw, allow_before_ready) &&
	    raw != POWER_SUPPLY_TECHNOLOGY_UNKNOWN)
		c.technology = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CHG_COUNTER, &raw, allow_before_ready))
		c.chg_counter = (raw > 0 && raw < 20000) ? (int)(raw * 1000) : (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CYCLE_COUNT, &raw, allow_before_ready))
		c.cycle_count = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CHG_FULL_DESIGN, &raw, allow_before_ready))
		c.chg_full_design = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_CHG_FULL, &raw, allow_before_ready))
		c.chg_full = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_TTF_AVG, &raw, allow_before_ready))
		c.ttf_avg = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_TTE_AVG, &raw, allow_before_ready))
		c.tte_avg = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_SOH, &raw, allow_before_ready))
		c.soh = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_RESISTANCE, &raw, allow_before_ready))
		c.resistance = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_POWER_NOW, &raw, allow_before_ready))
		c.power_now = (s32)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_BATTERY_STATUS_GET, BATT_POWER_AVG, &raw, allow_before_ready))
		c.power_avg = (s32)raw;

	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_ONLINE, &raw, allow_before_ready))
		c.usb_online = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_VOLT_NOW, &raw, allow_before_ready))
		c.usb_volt_now = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_VOLT_MAX, &raw, allow_before_ready))
		c.usb_volt_max = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_CURR_NOW, &raw, allow_before_ready))
		c.usb_curr_now = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_CURR_MAX, &raw, allow_before_ready))
		c.usb_curr_max = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_INPUT_CURR_LIMIT, &raw, allow_before_ready))
		c.usb_icl = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_ADAP_TYPE, &raw, allow_before_ready))
		c.usb_adap_type = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_REAL_TYPE, &raw, allow_before_ready))
		c.usb_real_type = (int)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_USB_STATUS_GET, USB_TEMP, &raw, allow_before_ready))
		c.usb_temp = DIV_ROUND_CLOSEST((s32)raw, 10);

	/* Refresh cached Xiaomi uevent properties for add_xiaomi_uevent() */
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_SOC_DECIMAL, &raw, allow_before_ready))
		c.soc_decimal = raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_SOC_DECIMAL_RATE, &raw, allow_before_ready))
		c.soc_decimal_rate = raw;
	c.quick_charge_type = vermeer_compute_quick_charge_type(bc, allow_before_ready);
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_SHUTDOWN_DELAY, &raw, allow_before_ready))
		c.shutdown_delay = raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_CONNECTOR_TEMP, &raw, allow_before_ready))
		c.connector_temp = (s32)raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_CC_SHORT_VBUS, &raw, allow_before_ready))
		c.cc_short_vbus = raw;
	if (!vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_NTC_ALARM, &raw, allow_before_ready))
		c.ntc_alarm = raw;

	vermeer_usb_desc.type = vermeer_adap_to_psy_type(c.usb_real_type ? c.usb_real_type : c.usb_adap_type);

	{
		u32 pdv = 0, pmax = 0, apdo = 0, auth = 0, bap = 0;
		int ut = c.usb_real_type ? c.usb_real_type : c.usb_adap_type;

		vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_PD_VERIFED, &pdv, allow_before_ready);
		vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_AUTHENTIC, &auth, allow_before_ready);
		if ((int)c.quick_charge_type != bc->last_qc_type ||
		    ut != bc->last_usb_type ||
		    (int)pdv != bc->last_pd_verifed ||
		    (int)auth != bc->last_authentic) {
			vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_POWER_MAX, &pmax, allow_before_ready);
			vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_APDO_MAX, &apdo, allow_before_ready);
			vermeer_read_prop_u32_probe(bc, BC_XM_STATUS_GET, XM_PROP_BAP_MATCH, &bap, allow_before_ready);
			pr_info("chg state: usb=%d(%s) qc=%u pd_verifed=%u power_max=%u apdo_max=%u auth=%u bap=%u\n",
				c.usb_online,
				vermeer_usb_type_to_str(ut),
				c.quick_charge_type, pdv, pmax, apdo, auth, bap);
			bc->last_qc_type = (int)c.quick_charge_type;
			bc->last_usb_type = ut;
			bc->last_pd_verifed = (int)pdv;
			bc->last_authentic = (int)auth;
		}
	}

	spin_lock_irqsave(&bc->cache_lock, flags);
	bc->cache = c;
	spin_unlock_irqrestore(&bc->cache_lock, flags);

	WRITE_ONCE(bc->glink_ready, true);

	if (!bc->logged_live) {
		u32 fg_cyc = 0, fg_soh = 0;

		bc->logged_live = true;
		vermeer_read_batt_model(bc);
		vermeer_read_xm_str(bc, XM_PROP_BATT_SN, bc->batt_sn, sizeof(bc->batt_sn), 0x40);
		vermeer_read_xm_str(bc, XM_PROP_BATT_DEVICE_NAME, bc->batt_device_name,
				    sizeof(bc->batt_device_name), 0x30);
		vermeer_read_prop_u32(bc, BC_XM_STATUS_GET, XM_PROP_FG1_CYCLE, &fg_cyc);
		vermeer_read_prop_u32(bc, BC_XM_STATUS_GET, XM_PROP_FG1_SOH, &fg_soh);
		pr_info("LIVE cap=%d%%(raw=%u) mv=%d ua=%d temp=%d(raw=%d) st=%d cyc=%d(fg=%u) soh=%d(fg=%u) full=%d des=%d usb=%d(%s) qc=%u model=%s sn=%s\n",
			c.capacity, cap_raw, c.volt_now / 1000, c.curr_now,
			c.temp, (s32)temp_raw, c.status, c.cycle_count, fg_cyc,
			c.soh, fg_soh, c.chg_full, c.chg_full_design,
			c.usb_online, vermeer_usb_type_to_str(c.usb_real_type ? c.usb_real_type : c.usb_adap_type),
			c.quick_charge_type, bc->model_name, bc->batt_sn[0] ? bc->batt_sn : "-");
	}
}

/*
 * Attached to chg_dev->type->uevent (matching stock dev_type_xiaomi_uevent /
 * add_xiaomi_uevent on soc:qcom,pmic_glink:qcom,battery_charger). Keeping it on
 * chg_dev instead of batt_psy keeps the uevent (~450B) well under Android
 * UEventObserver's 1023-byte uevent_next_event() buffer cap.
 */
static int vermeer_add_xiaomi_uevent(const struct device *dev,
				     struct kobj_uevent_env *env)
{
	struct vermeer_batt_cache c;
	unsigned long flags;

	spin_lock_irqsave(&g_bc.cache_lock, flags);
	c = g_bc.cache;
	spin_unlock_irqrestore(&g_bc.cache_lock, flags);

	add_uevent_var(env, "POWER_SUPPLY_SOC_DECIMAL=%u", c.soc_decimal);
	add_uevent_var(env, "POWER_SUPPLY_SOC_DECIMAL_RATE=%u", c.soc_decimal_rate);
	add_uevent_var(env, "POWER_SUPPLY_QUICK_CHARGE_TYPE=%u", c.quick_charge_type);
	add_uevent_var(env, "POWER_SUPPLY_SHUTDOWN_DELAY=%u", c.shutdown_delay);
	add_uevent_var(env, "POWER_SUPPLY_CONNECTOR_TEMP=%d", c.connector_temp);
	add_uevent_var(env, "POWER_SUPPLY_CC_SHORT_VBUS=%u", c.cc_short_vbus);
	add_uevent_var(env, "POWER_SUPPLY_NTC_ALARM=%u", c.ntc_alarm);
	return 0;
}

static const struct device_type vermeer_xm_uevent_dev_type = {
	.uevent = vermeer_add_xiaomi_uevent,
};

static void vermeer_send_xm_uevent(struct vermeer_batt_dev *bc)
{
	if (bc->chg_dev)
		kobject_uevent_env(&bc->chg_dev->kobj, KOBJ_CHANGE, NULL);
}

static void vermeer_notify_worker(struct work_struct *work)
{
	struct vermeer_batt_dev *bc = container_of(work, struct vermeer_batt_dev, notify_work);

	if (!READ_ONCE(bc->service_up) || READ_ONCE(bc->suspending) ||
	    pm_suspend_in_progress()) {
		atomic_set(&bc->pending_notify, 1);
		return;
	}
	vermeer_refresh_cache(bc, !READ_ONCE(bc->glink_ready));
	if (READ_ONCE(bc->suspending) || pm_suspend_in_progress()) {
		atomic_set(&bc->pending_notify, 1);
		return;
	}
	bc->last_notify_jiffies = jiffies;
	if (bc->usb_psy)
		power_supply_changed(bc->usb_psy);
	if (bc->batt_psy)
		power_supply_changed(bc->batt_psy);
	vermeer_send_xm_uevent(bc);
}

static void vermeer_poll_worker(struct work_struct *work)
{
	struct vermeer_batt_dev *bc = container_of(work, struct vermeer_batt_dev, poll_work.work);
	struct vermeer_batt_cache prev, cur;
	unsigned long flags;
	bool batt_changed, usb_changed, heartbeat;

	if (!READ_ONCE(bc->service_up))
		return;
	if (READ_ONCE(bc->suspending) || pm_suspend_in_progress())
		return;

	spin_lock_irqsave(&bc->cache_lock, flags);
	prev = bc->cache;
	spin_unlock_irqrestore(&bc->cache_lock, flags);

	vermeer_refresh_cache(bc, !READ_ONCE(bc->glink_ready));

	if (READ_ONCE(bc->glink_ready) &&
	    !READ_ONCE(bc->suspending) && !pm_suspend_in_progress()) {
		spin_lock_irqsave(&bc->cache_lock, flags);
		cur = bc->cache;
		spin_unlock_irqrestore(&bc->cache_lock, flags);

		usb_changed = cur.usb_online != prev.usb_online ||
			      cur.usb_real_type != prev.usb_real_type ||
			      cur.quick_charge_type != prev.quick_charge_type;
		batt_changed = cur.capacity != prev.capacity ||
			       cur.status != prev.status ||
			       cur.health != prev.health ||
			       abs(cur.temp - prev.temp) >= 5;
		heartbeat = !bc->last_notify_jiffies ||
			    time_after(jiffies, bc->last_notify_jiffies + 60 * HZ);

		if (usb_changed || batt_changed || heartbeat) {
			bc->last_notify_jiffies = jiffies;
			if (usb_changed && bc->usb_psy)
				power_supply_changed(bc->usb_psy);
			if (bc->batt_psy)
				power_supply_changed(bc->batt_psy);
			if (usb_changed || batt_changed)
				vermeer_send_xm_uevent(bc);
		}
	}
	if (bc->wq && !READ_ONCE(bc->suspending))
		queue_delayed_work(bc->wq, &bc->poll_work, msecs_to_jiffies(15000));
}

static int vermeer_batt_pm_notify(struct notifier_block *nb,
				  unsigned long action, void *data)
{
	struct vermeer_batt_dev *bc = container_of(nb, struct vermeer_batt_dev, pm_nb);

	switch (action) {
	case PM_SUSPEND_PREPARE:
		WRITE_ONCE(bc->suspending, true);
		cancel_delayed_work_sync(&bc->poll_work);
		cancel_work_sync(&bc->notify_work);
		break;
	case PM_POST_SUSPEND:
		WRITE_ONCE(bc->suspending, false);
		if (READ_ONCE(bc->service_up) && bc->wq) {
			if (atomic_xchg(&bc->pending_notify, 0))
				queue_work(bc->wq, &bc->notify_work);
			mod_delayed_work(bc->wq, &bc->poll_work,
					 msecs_to_jiffies(2000));
		}
		break;
	}
	return NOTIFY_DONE;
}

static void vermeer_up_worker(struct work_struct *work)
{
	struct vermeer_batt_dev *bc = container_of(work, struct vermeer_batt_dev, up_work);
	struct bc_notify_en_msg req = {};
	int ret;

	if (!READ_ONCE(bc->service_up))
		return;

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_NOTIFY);
	req.hdr.opcode = cpu_to_le32(BC_REQUEST_NOTIFICATION);

	ret = vermeer_glink_xfer_raw(bc, &req, sizeof(req), NULL, 0, NULL, true);
	pr_info("notify_enable rc=%d\n", ret);

	bc->logged_live = false;
	vermeer_refresh_cache(bc, true);

	if (READ_ONCE(bc->glink_ready)) {
		if (bc->batt_psy)
			power_supply_changed(bc->batt_psy);
		if (bc->usb_psy)
			power_supply_changed(bc->usb_psy);
		vermeer_send_xm_uevent(bc);
	}
	if (bc->wq)
		queue_delayed_work(bc->wq, &bc->poll_work, msecs_to_jiffies(5000));
}

/* Called under pmic_glink spin_lock_irqsave — MUST NOT SLEEP! */
static void vermeer_batt_callback(const void *data, size_t len, void *priv)
{
	struct vermeer_batt_dev *bc = priv;
	const struct pmic_glink_hdr *hdr = data;
	u32 opcode;
	unsigned long flags;

	if (len < sizeof(*hdr))
		return;

	opcode = le32_to_cpu(hdr->opcode);
	if (opcode == BC_NOTIFY_IND) {
		if (READ_ONCE(bc->suspending))
			atomic_set(&bc->pending_notify, 1);
		else if (bc->wq)
			queue_work(bc->wq, &bc->notify_work);
		return;
	}

	spin_lock_irqsave(&bc->rx_lock, flags);
	if (bc->waiting && opcode == bc->rx_opcode) {
		size_t copy_len = min(len, sizeof(bc->rx_buf));

		memcpy(bc->rx_buf, data, copy_len);
		bc->rx_len = copy_len;
		bc->waiting = false;
		complete(&bc->ack);
	}
	spin_unlock_irqrestore(&bc->rx_lock, flags);
}

/* Called under pmic_glink spin_lock_irqsave — MUST NOT SLEEP! */
static void vermeer_batt_pdr_notify(void *priv, int state)
{
	struct vermeer_batt_dev *bc = priv;
	bool up = (state == SERVREG_SERVICE_STATE_UP);

	WRITE_ONCE(bc->service_up, up);
	if (up) {
		if (bc->wq)
			queue_work(bc->wq, &bc->up_work);
	} else {
		WRITE_ONCE(bc->glink_ready, false);
	}
}

/* ---------------- Battery power_supply ---------------- */

static enum power_supply_property vermeer_batt_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_CHARGE_TYPE,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_CAPACITY_LEVEL,
	POWER_SUPPLY_PROP_VOLTAGE_OCV,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CURRENT_AVG,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_CHARGE_COUNTER,
	POWER_SUPPLY_PROP_CYCLE_COUNT,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN,
	POWER_SUPPLY_PROP_CHARGE_FULL,
	POWER_SUPPLY_PROP_MODEL_NAME,
	POWER_SUPPLY_PROP_TIME_TO_FULL_AVG,
	POWER_SUPPLY_PROP_TIME_TO_FULL_NOW,
	POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG,
	POWER_SUPPLY_PROP_POWER_NOW,
	POWER_SUPPLY_PROP_POWER_AVG,
	POWER_SUPPLY_PROP_STATE_OF_HEALTH,
	POWER_SUPPLY_PROP_INTERNAL_RESISTANCE,
};

static int vermeer_batt_get_prop(struct power_supply *psy,
				 enum power_supply_property psp,
				 union power_supply_propval *val)
{
	struct vermeer_batt_dev *bc = &g_bc;
	struct vermeer_batt_cache c;
	unsigned long flags;

	spin_lock_irqsave(&bc->cache_lock, flags);
	c = bc->cache;
	spin_unlock_irqrestore(&bc->cache_lock, flags);

	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = c.status;
		return 0;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = c.health;
		return 0;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = c.present;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_TYPE:
		val->intval = c.chg_type;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY:
		if (bc->fake_soc >= 0 && bc->fake_soc <= 100)
			val->intval = bc->fake_soc;
		else
			val->intval = c.capacity;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY_LEVEL:
		val->intval = c.capacity_level;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_OCV:
		val->intval = c.volt_ocv;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = c.volt_now;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_MAX:
		val->intval = c.volt_max;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = c.curr_now;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_AVG:
		val->intval = c.curr_avg;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT:
		val->intval = bc->curr_thermal_level;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT_MAX:
		val->intval = bc->num_thermal_levels;
		return 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		val->intval = c.const_chg_curr_max;
		return 0;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = c.temp;
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = c.technology;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_COUNTER:
		val->intval = c.chg_counter;
		return 0;
	case POWER_SUPPLY_PROP_CYCLE_COUNT:
		val->intval = c.cycle_count;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN:
		val->intval = c.chg_full_design;
		return 0;
	case POWER_SUPPLY_PROP_CHARGE_FULL:
		val->intval = c.chg_full;
		return 0;
	case POWER_SUPPLY_PROP_MODEL_NAME:
		val->strval = bc->model_name;
		return 0;
	case POWER_SUPPLY_PROP_TIME_TO_FULL_AVG:
	case POWER_SUPPLY_PROP_TIME_TO_FULL_NOW:
		val->intval = c.ttf_avg;
		return 0;
	case POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG:
		val->intval = c.tte_avg;
		return 0;
	case POWER_SUPPLY_PROP_POWER_NOW:
		val->intval = c.power_now;
		return 0;
	case POWER_SUPPLY_PROP_POWER_AVG:
		val->intval = c.power_avg;
		return 0;
	case POWER_SUPPLY_PROP_STATE_OF_HEALTH:
		val->intval = c.soh;
		return 0;
	case POWER_SUPPLY_PROP_INTERNAL_RESISTANCE:
		val->intval = c.resistance;
		return 0;
	default:
		return -EINVAL;
	}
}

static int vermeer_batt_set_prop(struct power_supply *psy,
				 enum power_supply_property psp,
				 const union power_supply_propval *val)
{
	struct vermeer_batt_dev *bc = &g_bc;

	if (psp == POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT) {
		int lvl = val->intval;

		if (lvl < 0 || lvl >= bc->num_thermal_levels)
			return -EINVAL;

		bc->curr_thermal_level = lvl;
		if (READ_ONCE(bc->glink_ready)) {
			/* Stock battery_psy_set_charge_current sends raw thermal level index 0..15 */
			vermeer_write_prop_u32(bc, BC_BATTERY_STATUS_SET,
					       BATT_CHG_CTRL_LIM, (u32)lvl);
		}
		return 0;
	}
	return -EINVAL;
}

static int vermeer_batt_prop_writeable(struct power_supply *psy,
				       enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_CHARGE_CONTROL_LIMIT;
}

static const struct power_supply_desc vermeer_batt_desc = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = vermeer_batt_props,
	.num_properties = ARRAY_SIZE(vermeer_batt_props),
	.get_property = vermeer_batt_get_prop,
	.set_property = vermeer_batt_set_prop,
	.property_is_writeable = vermeer_batt_prop_writeable,
};

/* ---------------- USB power_supply ---------------- */

static enum power_supply_property vermeer_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_USB_TYPE,
	POWER_SUPPLY_PROP_TEMP,
};

static int vermeer_usb_get_prop(struct power_supply *psy,
				enum power_supply_property psp,
				union power_supply_propval *val)
{
	struct vermeer_batt_dev *bc = &g_bc;
	struct vermeer_batt_cache c;
	unsigned long flags;

	spin_lock_irqsave(&bc->cache_lock, flags);
	c = bc->cache;
	spin_unlock_irqrestore(&bc->cache_lock, flags);

	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = c.usb_online;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = c.usb_volt_now;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_MAX:
		val->intval = c.usb_volt_max;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = c.usb_curr_now;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		val->intval = c.usb_curr_max;
		return 0;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		val->intval = c.usb_icl;
		return 0;
	case POWER_SUPPLY_PROP_USB_TYPE:
		val->intval = vermeer_adap_to_usb_type(c.usb_real_type ? c.usb_real_type : c.usb_adap_type);
		return 0;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = c.usb_temp;
		return 0;
	default:
		return -EINVAL;
	}
}

/* DWC3 runs this in process context. Never trust the early boot fallback
 * or a previous cable's cached type when programming the charger.
 */
static int vermeer_sdp_draw(struct vermeer_batt_dev *bc, int ua)
{
	u32 online, type, limit;
	int ret;

	if (ua < 0 || ua > 500000)
		return -EINVAL;
	ret = vermeer_read_prop_u32(bc, BC_USB_STATUS_GET, USB_ONLINE, &online);
	if (ret || !online)
		return ret;
	ret = vermeer_read_prop_u32(bc, BC_USB_STATUS_GET, USB_CURR_MAX, &limit);
	if (ret || !limit || limit > INT_MAX)
		return ret ?: -ENODATA;
	ret = vermeer_read_prop_u32(bc, BC_USB_STATUS_GET, USB_REAL_TYPE, &type);
	if (ret || type != 1) /* Standard downstream port only */
		return ret;

	return vermeer_write_prop_u32(bc, BC_USB_STATUS_SET, USB_INPUT_CURR_LIMIT,
				      min_t(u32, ua, limit));
}

static int vermeer_usb_set_prop(struct power_supply *psy,
				enum power_supply_property psp,
				const union power_supply_propval *val)
{
	if (psp == POWER_SUPPLY_PROP_CURRENT_MAX)
		return vermeer_sdp_draw(&g_bc, val->intval);
	if (psp == POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT && READ_ONCE(g_bc.glink_ready))
		return vermeer_write_prop_u32(&g_bc, BC_USB_STATUS_SET,
					      USB_INPUT_CURR_LIMIT, (u32)val->intval);
	return -EINVAL;
}

static int vermeer_usb_prop_writeable(struct power_supply *psy,
				      enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT;
}

static struct power_supply_desc vermeer_usb_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = vermeer_usb_props,
	.num_properties = ARRAY_SIZE(vermeer_usb_props),
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN) |
		     BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP) |
		     BIT(POWER_SUPPLY_USB_TYPE_CDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_ACA) |
		     BIT(POWER_SUPPLY_USB_TYPE_C) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD_DRP) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD_PPS) |
		     BIT(POWER_SUPPLY_USB_TYPE_APPLE_BRICK_ID),
	.get_property = vermeer_usb_get_prop,
	.set_property = vermeer_usb_set_prop,
	.property_is_writeable = vermeer_usb_prop_writeable,
};

/* ---------------- /sys/class/qcom-battery/ attributes ---------------- */

#define QCOM_BATT_RO_OP(_name, _opcode, _prop, _fmt) \
static ssize_t _name##_show(const struct class *c, const struct class_attribute *attr, char *buf) \
{ \
	u32 val = 0; \
	int ret = vermeer_read_prop_u32(&g_bc, _opcode, _prop, &val); \
	if (ret) \
		return ret; \
	return sysfs_emit(buf, _fmt "\n", val); \
} \
static CLASS_ATTR_RO(_name)

#define QCOM_BATT_RW_OP(_name, _get_op, _set_op, _prop, _fmt) \
static ssize_t _name##_show(const struct class *c, const struct class_attribute *attr, char *buf) \
{ \
	u32 val = 0; \
	int ret = vermeer_read_prop_u32(&g_bc, _get_op, _prop, &val); \
	if (ret) \
		return ret; \
	return sysfs_emit(buf, _fmt "\n", val); \
} \
static ssize_t _name##_store(const struct class *c, const struct class_attribute *attr, \
			     const char *buf, size_t count) \
{ \
	long val; \
	int ret; \
	if (kstrtol(buf, 0, &val)) \
		return -EINVAL; \
	ret = vermeer_write_prop_u32(&g_bc, _set_op, _prop, (u32)val); \
	return ret ? ret : count; \
} \
static CLASS_ATTR_RW(_name)

#define XM_RO_U32(_name, _prop) QCOM_BATT_RO_OP(_name, BC_XM_STATUS_GET, _prop, "%u")
#define XM_RO_S32(_name, _prop) QCOM_BATT_RO_OP(_name, BC_XM_STATUS_GET, _prop, "%d")
#define XM_RW_U32(_name, _prop) QCOM_BATT_RW_OP(_name, BC_XM_STATUS_GET, BC_XM_STATUS_SET, _prop, "%u")
#define XM_RW_S32(_name, _prop) QCOM_BATT_RW_OP(_name, BC_XM_STATUS_GET, BC_XM_STATUS_SET, _prop, "%d")

/* Standard QCOM class attrs */
QCOM_BATT_RO_OP(soh, BC_BATTERY_STATUS_GET, BATT_SOH, "%u");
QCOM_BATT_RO_OP(resistance, BC_BATTERY_STATUS_GET, BATT_RESISTANCE, "%u");
QCOM_BATT_RO_OP(moisture_detection_status, BC_USB_STATUS_GET, USB_MOISTURE_DET_STS, "%u");
QCOM_BATT_RW_OP(moisture_detection_en, BC_USB_STATUS_GET, BC_USB_STATUS_SET, USB_MOISTURE_DET_EN, "%u");
QCOM_BATT_RO_OP(usb_typec_compliant, BC_USB_STATUS_GET, USB_TYPEC_COMPLIANT, "%u");

/* Xiaomi OEM integer attrs */
XM_RO_U32(resistance_id, XM_PROP_RESISTANCE_ID);
XM_RW_S32(connector_temp, XM_PROP_CONNECTOR_TEMP);
XM_RO_U32(chip_ok, XM_PROP_CHIP_OK);
XM_RW_S32(thermal_board_temp, XM_PROP_THERMAL_BOARD_TEMP);
XM_RW_U32(ntc_alarm, XM_PROP_NTC_ALARM);
XM_RW_U32(charger_user_value_map, XM_PROP_CHARGER_USER_VALUE_MAP);
XM_RW_U32(cloud_control_cid_mode, XM_PROP_CLOUD_CONTROL_CID_MODE);
XM_RO_U32(bq2597x_chip_ok, XM_PROP_BQ2597X_CHIP_OK);
XM_RO_U32(bq2597x_slave_chip_ok, XM_PROP_BQ2597X_SLAVE_CHIP_OK);
XM_RO_S32(bq2597x_bus_current, XM_PROP_BQ2597X_BUS_CURRENT);
XM_RO_S32(bq2597x_slave_bus_current, XM_PROP_BQ2597X_SLAVE_BUS_CURRENT);
XM_RO_S32(bq2597x_bus_delta, XM_PROP_BQ2597X_BUS_DELTA);
XM_RO_U32(bq2597x_bus_voltage, XM_PROP_BQ2597X_BUS_VOLTAGE);
XM_RO_U32(bq2597x_battery_present, XM_PROP_BQ2597X_BATT_PRESENT);
XM_RO_U32(bq2597x_slave_battery_present, XM_PROP_BQ2597X_SLAVE_BATT_PRESENT);
XM_RO_U32(bq2597x_battery_voltage, XM_PROP_BQ2597X_BATT_VOLTAGE);
XM_RO_U32(cc_orientation, XM_PROP_CC_ORIENTATION);
XM_RW_U32(input_suspend, XM_PROP_INPUT_SUSPEND);
XM_RO_U32(fastchg_mode, XM_PROP_FASTCHG_MODE);
XM_RW_U32(night_charging, XM_PROP_NIGHT_CHARGING);
XM_RW_U32(blank_status, XM_PROP_BLANK_STATUS);
XM_RW_U32(screen_cctog, XM_PROP_SCREEN_CCTOG);
XM_RO_U32(soc_decimal, XM_PROP_SOC_DECIMAL);
XM_RO_U32(soc_decimal_rate, XM_PROP_SOC_DECIMAL_RATE);
XM_RO_U32(apdo_max, XM_PROP_APDO_MAX);
XM_RO_U32(power_max, XM_PROP_POWER_MAX);
XM_RO_U32(fg_raw_soc, XM_PROP_FG_RAW_SOC);
XM_RW_U32(shutdown_delay, XM_PROP_SHUTDOWN_DELAY);
XM_RW_S32(fake_temp, XM_PROP_FAKE_TEMP);
XM_RW_U32(thermal_remove, XM_PROP_THERMAL_REMOVE);
XM_RW_U32(mtbf_current, XM_PROP_MTBF_CURRENT);
XM_RW_U32(smart_batt, XM_PROP_SMART_BATT);
XM_RW_U32(shipmode_count_reset, XM_PROP_SHIPMODE_COUNT_RESET);
XM_RO_U32(battcont_online, XM_PROP_BATTCONT_ONLINE);
XM_RW_U32(fake_cycle, XM_PROP_FAKE_CYCLE);
XM_RO_S32(afp_temp, XM_PROP_AFP_TEMP);
XM_RW_U32(plate_shock, XM_PROP_PLATE_SHOCK);
XM_RW_U32(cc_short_vbus, XM_PROP_CC_SHORT_VBUS);
XM_RO_U32(otg_ui_support, XM_PROP_OTG_UI_SUPPORT);
XM_RO_U32(cid_status, XM_PROP_CID_STATUS);
XM_RW_U32(cc_toggle, XM_PROP_CC_TOGGLE);
XM_RW_U32(smart_chg, XM_PROP_SMART_CHG);
XM_RW_U32(battery_param_reset, XM_PROP_BATTERY_PARAM_RESET);
XM_RW_S32(battmoni_isc, XM_PROP_BATTMONI_ISC);
XM_RO_U32(battmoni_soa, XM_PROP_BATTMONI_SOA);
XM_RO_U32(fg1_qmax, XM_PROP_FG1_QMAX);
XM_RO_U32(fg1_rm, XM_PROP_FG1_RM);
XM_RO_U32(fg1_fcc, XM_PROP_FG1_FCC);
XM_RO_U32(fg1_soh, XM_PROP_FG1_SOH);
XM_RO_U32(fg1_fcc_soh, XM_PROP_FG1_FCC_SOH);
XM_RO_U32(fg1_cycle, XM_PROP_FG1_CYCLE);
XM_RO_U32(fg1_fastcharge, XM_PROP_FG1_FASTCHARGE);
XM_RO_S32(fg1_current_max, XM_PROP_FG1_CURRENT_MAX);
XM_RO_U32(fg1_vol_max, XM_PROP_FG1_VOL_MAX);
XM_RO_S32(fg1_tsim, XM_PROP_FG1_TSIM);
XM_RO_S32(fg1_tambient, XM_PROP_FG1_TAMBIENT);
XM_RO_U32(fg1_tremq, XM_PROP_FG1_TREMQ);
XM_RO_U32(fg1_tfullq, XM_PROP_FG1_TFULLQ);
XM_RO_U32(fg1_rsoc, XM_PROP_FG1_RSOC);
XM_RO_S32(fg1_ai, XM_PROP_FG1_AI);
XM_RO_S32(fg1_temp_max, XM_PROP_FG1_TEMP_MAX);
XM_RO_U32(fg1_time_ht, XM_PROP_FG1_TIME_HT);
XM_RO_U32(fg1_time_ot, XM_PROP_FG1_TIME_OT);
XM_RW_U32(fg1_seal_set, XM_PROP_FG1_SEAL_SET);
XM_RO_U32(fg1_seal_state, XM_PROP_FG1_SEAL_STATE);
XM_RO_U32(fg1_df_check, XM_PROP_FG1_DF_CHECK);
XM_RO_U32(max_life_vol, XM_PROP_MAX_LIFE_VOL);
XM_RO_S32(max_life_temp, XM_PROP_MAX_LIFE_TEMP);
XM_RO_U32(over_vol_duration, XM_PROP_OVER_VOL_DURATION);
XM_RO_U32(fg_vendor, XM_PROP_FG_VENDOR);
XM_RW_U32(dam_ovpgate, XM_PROP_DAM_OVPGATE);
XM_RW_U32(charging_suspend_battery, XM_PROP_CHARGING_SUSPEND_BATTERY);
XM_RW_U32(is_eu_model, XM_PROP_IS_EU_MODEL);
XM_RW_U32(pps_ptf, XM_PROP_PPS_PTF);
XM_RO_U32(batt_spec_enable, XM_PROP_BATT_SPEC_ENABLE);
XM_RO_U32(pack_vendor_id, XM_PROP_PACK_VENDOR_ID);
XM_RO_U32(last_node, XM_PROP_LAST_NODE);

/* Formatted text & custom attrs */
static ssize_t usb_real_type_show(const struct class *c,
				  const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_USB_STATUS_GET, USB_REAL_TYPE, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%s\n", vermeer_usb_type_to_str(val));
}
static CLASS_ATTR_RO(usb_real_type);

static ssize_t real_type_show(const struct class *c,
			      const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_REAL_TYPE, &val);

	if (ret)
		ret = vermeer_read_prop_u32(&g_bc, BC_USB_STATUS_GET, USB_REAL_TYPE, &val);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%s\n", vermeer_usb_type_to_str(val));
}
static CLASS_ATTR_RO(real_type);

static ssize_t typec_mode_show(const struct class *c,
			       const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_TYPEC_MODE, &val);

	if (ret)
		return ret;
	if (val < ARRAY_SIZE(usbc_mode_text))
		return sysfs_emit(buf, "%s\n", usbc_mode_text[val]);
	return sysfs_emit(buf, "Unknown\n");
}
static CLASS_ATTR_RO(typec_mode);

static ssize_t pack_vendor_str_show(const struct class *c,
				    const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_PACK_VENDOR_ID, &val);

	if (ret)
		return ret;
	if (val < ARRAY_SIZE(pack_vendor_text))
		return sysfs_emit(buf, "%s\n", pack_vendor_text[val]);
	return sysfs_emit(buf, "Unknown\n");
}
static CLASS_ATTR_RO(pack_vendor_str);

static ssize_t quick_charge_type_show(const struct class *c,
				      const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u", vermeer_compute_quick_charge_type(&g_bc, false));
}
static CLASS_ATTR_RO(quick_charge_type);

static ssize_t authentic_show(const struct class *c,
			      const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_AUTHENTIC, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t authentic_store(const struct class *c,
			       const struct class_attribute *attr,
			       const char *buf, size_t count)
{
	bool val = false;
	int ret;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET, XM_PROP_AUTHENTIC, val ? 1 : 0);
	if (ret < 0)
		return ret;
	pr_info("authentic=%d\n", val);
	if (g_bc.wq)
		queue_work(g_bc.wq, &g_bc.notify_work);
	return count;
}
static CLASS_ATTR_RW(authentic);

static ssize_t bap_match_show(const struct class *c,
			      const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_BAP_MATCH, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t bap_match_store(const struct class *c,
			       const struct class_attribute *attr,
			       const char *buf, size_t count)
{
	bool val = false;
	int ret;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET, XM_PROP_BAP_MATCH, val ? 1 : 0);
	return ret < 0 ? ret : count;
}
static CLASS_ATTR_RW(bap_match);

static ssize_t verify_process_show(const struct class *c,
				   const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_VERIFY_PROCESS, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t verify_process_store(const struct class *c,
				    const struct class_attribute *attr,
				    const char *buf, size_t count)
{
	bool val = false;
	int ret;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET, XM_PROP_VERIFY_PROCESS, val ? 1 : 0);
	return ret < 0 ? ret : count;
}
static CLASS_ATTR_RW(verify_process);

/* Exact stock qti_battery_charger.ko current_state_show mapping (no trailing newline) */
static ssize_t current_state_show(const struct class *c,
				  const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_CURRENT_STATE, &val);

	if (ret)
		return ret;
	switch (val) {
	case 5:
		return sysfs_emit(buf, "SRC_Ready");
	case 25:
		return sysfs_emit(buf, "SNK_Startup");
	case 31:
		return sysfs_emit(buf, "SNK_Ready");
	default:
		return sysfs_emit(buf, "UNKNOWN");
	}
}
static CLASS_ATTR_RO(current_state);

static ssize_t adapter_id_show(const struct class *c,
			       const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_ADAPTER_ID, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%08x", val);
}
static CLASS_ATTR_RO(adapter_id);

static ssize_t adapter_svid_show(const struct class *c,
				 const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_ADAPTER_SVID, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%04x", val);
}
static CLASS_ATTR_RO(adapter_svid);

static ssize_t pd_verifed_show(const struct class *c,
			       const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_PD_VERIFED, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t pd_verifed_store(const struct class *c,
				const struct class_attribute *attr,
				const char *buf, size_t count)
{
	bool val = false;
	int ret;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET, XM_PROP_PD_VERIFED, val ? 1 : 0);
	if (ret < 0)
		return ret;
	pr_info("pd_verifed=%d\n", val);
	if (g_bc.wq)
		queue_work(g_bc.wq, &g_bc.notify_work);
	return count;
}
static CLASS_ATTR_RW(pd_verifed);

static ssize_t pdo2_show(const struct class *c,
			 const struct class_attribute *attr, char *buf)
{
	u32 val = 0;
	int ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_PDO2, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%08x\n", val);
}
static CLASS_ATTR_RO(pdo2);

static ssize_t batt_sn_show(const struct class *c,
			    const struct class_attribute *attr, char *buf)
{
	if (READ_ONCE(g_bc.glink_ready))
		vermeer_read_xm_str(&g_bc, XM_PROP_BATT_SN, g_bc.batt_sn,
				    sizeof(g_bc.batt_sn), 0x40);
	return sysfs_emit(buf, "%s\n", g_bc.batt_sn);
}
static CLASS_ATTR_RO(batt_sn);

static ssize_t batt_device_name_show(const struct class *c,
				     const struct class_attribute *attr, char *buf)
{
	if (READ_ONCE(g_bc.glink_ready))
		vermeer_read_xm_str(&g_bc, XM_PROP_BATT_DEVICE_NAME, g_bc.batt_device_name,
				    sizeof(g_bc.batt_device_name), 0x30);
	return sysfs_emit(buf, "%s\n", g_bc.batt_device_name);
}
static CLASS_ATTR_RO(batt_device_name);

static ssize_t verify_slave_flag_show(const struct class *c,
				      const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", g_bc.verify_slave_flag);
}

static ssize_t verify_slave_flag_store(const struct class *c,
				       const struct class_attribute *attr,
				       const char *buf, size_t count)
{
	u8 val;

	if (kstrtou8(buf, 0, &val))
		return -EINVAL;
	g_bc.verify_slave_flag = val;
	return count;
}
static CLASS_ATTR_RW(verify_slave_flag);

static void vermeer_hex_to_bytes_stock(const char *hex, u8 *out, size_t max_bytes)
{
	size_t len = strlen(hex);
	size_t pairs = min(len / 2, max_bytes);
	size_t i;

	for (i = 0; i < pairs; i++) {
		u8 hi = hex[i * 2];
		u8 lo = hex[i * 2 + 1];

		if ((u8)(hi - 0x3a) < 0x2d)
			hi += 9;
		if ((u8)(lo - 0x3a) < 0x2d)
			lo += 9;
		out[i] = ((hi & 0x0f) << 4) | (lo & 0x0f);
	}
	if ((len & 1) && pairs < max_bytes) {
		u8 ch = hex[pairs * 2];

		out[pairs] = ((u8)(ch - 0x3a) < 0x2d) ? (ch - 55) : (ch - 48);
	}
}

static ssize_t verify_digest_show(const struct class *c,
				  const struct class_attribute *attr, char *buf)
{
	struct xm_digest_msg req = {};
	struct xm_digest_msg resp = {};
	size_t rlen = 0;
	int i, ret, pos = 0;

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(BC_XM_STATUS_GET);
	req.property_id = cpu_to_le32(XM_PROP_VERIFY_DIGEST);
	req.slave_fg = g_bc.verify_slave_flag;

	ret = vermeer_glink_xfer(&g_bc, &req, sizeof(req), &resp, sizeof(resp), &rlen);
	if (ret)
		return ret;
	if (rlen >= sizeof(struct pmic_glink_hdr) + sizeof(__le32) + MAX_DIGEST_LEN)
		memcpy(g_bc.digest, resp.digest, MAX_DIGEST_LEN);

	for (i = 0; i < MAX_DIGEST_LEN; i++)
		pos += sysfs_emit_at(buf, pos, "%02x", g_bc.digest[i]);
	return pos;
}

static ssize_t verify_digest_store(const struct class *c,
				   const struct class_attribute *attr,
				   const char *buf, size_t count)
{
	struct xm_digest_msg req = {};
	char hexbuf[MAX_DIGEST_LEN * 2 + 1] = {};
	u8 tmp[MAX_DIGEST_LEN] = {};
	size_t slen = strnlen(buf, count);
	int ret;

	while (slen > 0 && (buf[slen - 1] == '\n' || buf[slen - 1] == '\r'))
		slen--;
	if (slen > MAX_DIGEST_LEN * 2)
		slen = MAX_DIGEST_LEN * 2;
	memcpy(hexbuf, buf, slen);
	hexbuf[slen] = '\0';
	vermeer_hex_to_bytes_stock(hexbuf, tmp, MAX_DIGEST_LEN);

	req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
	req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
	req.hdr.opcode = cpu_to_le32(BC_XM_STATUS_SET);
	req.property_id = cpu_to_le32(XM_PROP_VERIFY_DIGEST);
	memcpy(req.digest, tmp, MAX_DIGEST_LEN);
	req.slave_fg = g_bc.verify_slave_flag;

	ret = vermeer_glink_xfer(&g_bc, &req, sizeof(req), NULL, 0, NULL);
	return ret ? ret : count;
}
static CLASS_ATTR_RW(verify_digest);

/* Exact stock qti_battery_charger.ko request_vdm_cmd_show jump table */
static ssize_t request_vdm_cmd_show(const struct class *c,
				    const struct class_attribute *attr, char *buf)
{
	u32 uvdm_state = 0, val = 0;
	int ret;

	ret = vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_UVDM_STATE, &uvdm_state);
	if (ret)
		return ret;

	switch (uvdm_state) {
	case 0:
	case 4:
	case 6:
	case 7:
	case 8:
	case 9:
		return sysfs_emit(buf, "%d,Null", (int)uvdm_state);
	case 1:
		vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_VDM_CMD_CHARGER_STATUS, &val);
		return sysfs_emit(buf, "1,%d", (int)val);
	case 2:
		vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_VDM_CMD_CHARGER_POWER, &val);
		return sysfs_emit(buf, "2,%d", (int)val);
	case 3:
		vermeer_read_prop_u32(&g_bc, BC_XM_STATUS_GET, XM_PROP_VDM_CMD_CHARGE_MODE, &val);
		return sysfs_emit(buf, "3,%d", (int)val);
	case 5: {
		struct xm_vdm_auth_msg req = {};
		struct xm_vdm_auth_msg resp = {};
		size_t rlen = 0;

		req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
		req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
		req.hdr.opcode = cpu_to_le32(BC_XM_STATUS_GET);
		req.property_id = cpu_to_le32(XM_PROP_VDM_CMD_AUTHENTICATION);
		ret = vermeer_glink_xfer(&g_bc, &req, sizeof(req), &resp, sizeof(resp), &rlen);
		if (ret)
			return ret;
		return sysfs_emit(buf, "5,%08x%08x%08x%08x",
				  le32_to_cpu(resp.auth[0]), le32_to_cpu(resp.auth[1]),
				  le32_to_cpu(resp.auth[2]), le32_to_cpu(resp.auth[3]));
	}
	default:
		return sysfs_emit(buf, "%u\n", uvdm_state);
	}
}

/* Exact stock qti_battery_charger.ko request_vdm_cmd_store parser & endianness */
static ssize_t request_vdm_cmd_store(const struct class *c,
				     const struct class_attribute *attr,
				     const char *buf, size_t count)
{
	int cmd = 0;
	char hexbuf[65] = {};
	u8 raw[32] = {};
	int ret = 0;

	if (sscanf(buf, "%d,%64s", &cmd, hexbuf) < 1)
		return -EINVAL;

	vermeer_hex_to_bytes_stock(hexbuf, raw, sizeof(raw));

	switch (cmd) {
	case 1:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_CHARGER_STATUS, 0);
		break;
	case 2:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_CHARGER_POWER, 0);
		break;
	case 3:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_CHARGE_MODE, 0);
		break;
	case 4:
	case 5:
	case 8: {
		struct xm_vdm_auth_msg req = {};
		u32 prop = (cmd == 4) ? XM_PROP_VDM_CMD_SESSION_SEED :
			   (cmd == 5) ? XM_PROP_VDM_CMD_AUTHENTICATION :
					XM_PROP_VDM_CMD_REVERSE_AUTH;
		int i;

		req.hdr.owner = cpu_to_le32(PMIC_GLINK_OWNER_BATTMGR);
		req.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP);
		req.hdr.opcode = cpu_to_le32(BC_XM_STATUS_SET);
		req.property_id = cpu_to_le32(prop);
		/* Stock byte-swaps each 32-bit word (rev wN, wN) before sending to ADSP */
		for (i = 0; i < 4; i++)
			req.auth[i] = cpu_to_le32(get_unaligned_be32(&raw[i * 4]));
		ret = vermeer_glink_xfer(&g_bc, &req, sizeof(req), NULL, 0, NULL);
		break;
	}
	case 6:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_VERIFY_RESULT,
					     get_unaligned_le32(raw));
		break;
	case 7:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_REMOVE_COMP,
					     get_unaligned_le32(raw));
		break;
	default:
		ret = vermeer_write_prop_u32(&g_bc, BC_XM_STATUS_SET,
					     XM_PROP_VDM_CMD_CHARGER_STATUS, 0);
		break;
	}
	return ret ? ret : count;
}
static CLASS_ATTR_RW(request_vdm_cmd);

static ssize_t fake_soc_show(const struct class *c,
			     const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", g_bc.fake_soc);
}

static ssize_t fake_soc_store(const struct class *c,
			      const struct class_attribute *attr,
			      const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 0, &val))
		return -EINVAL;
	g_bc.fake_soc = (val >= 0 && val <= 100) ? val : -EINVAL;
	if (g_bc.batt_psy)
		power_supply_changed(g_bc.batt_psy);
	return count;
}
static CLASS_ATTR_RW(fake_soc);

static ssize_t restrict_chg_show(const struct class *c,
				 const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", g_bc.restrict_chg);
}

static ssize_t restrict_chg_store(const struct class *c,
				  const struct class_attribute *attr,
				  const char *buf, size_t count)
{
	bool val;

	if (kstrtobool(buf, &val))
		return -EINVAL;
	g_bc.restrict_chg = val;
	if (READ_ONCE(g_bc.glink_ready))
		vermeer_write_prop_u32(&g_bc, BC_BATTERY_STATUS_SET, BATT_CHG_CTRL_LIM,
				       val ? g_bc.restrict_cur : 0);
	return count;
}
static CLASS_ATTR_RW(restrict_chg);

static ssize_t restrict_cur_show(const struct class *c,
				 const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", g_bc.restrict_cur);
}

static ssize_t restrict_cur_store(const struct class *c,
				  const struct class_attribute *attr,
				  const char *buf, size_t count)
{
	u32 val;

	if (kstrtou32(buf, 0, &val))
		return -EINVAL;
	g_bc.restrict_cur = val;
	if (g_bc.restrict_chg && READ_ONCE(g_bc.glink_ready))
		vermeer_write_prop_u32(&g_bc, BC_BATTERY_STATUS_SET, BATT_CHG_CTRL_LIM, val);
	return count;
}
static CLASS_ATTR_RW(restrict_cur);

static ssize_t ship_mode_en_show(const struct class *c,
				 const struct class_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", g_bc.ship_mode_en);
}

static ssize_t ship_mode_en_store(const struct class *c,
				  const struct class_attribute *attr,
				  const char *buf, size_t count)
{
	u32 val;

	if (kstrtou32(buf, 0, &val))
		return -EINVAL;
	g_bc.ship_mode_en = !!val;
	return count;
}
static CLASS_ATTR_RW(ship_mode_en);

static struct attribute *qcom_battery_attrs[] = {
	&class_attr_soh.attr,
	&class_attr_resistance.attr,
	&class_attr_resistance_id.attr,
	&class_attr_moisture_detection_status.attr,
	&class_attr_moisture_detection_en.attr,
	&class_attr_usb_real_type.attr,
	&class_attr_usb_typec_compliant.attr,
	&class_attr_real_type.attr,
	&class_attr_typec_mode.attr,
	&class_attr_quick_charge_type.attr,
	&class_attr_connector_temp.attr,
	&class_attr_authentic.attr,
	&class_attr_bap_match.attr,
	&class_attr_chip_ok.attr,
	&class_attr_thermal_board_temp.attr,
	&class_attr_ntc_alarm.attr,
	&class_attr_charger_user_value_map.attr,
	&class_attr_cloud_control_cid_mode.attr,
	&class_attr_verify_process.attr,
	&class_attr_verify_digest.attr,
	&class_attr_verify_slave_flag.attr,
	&class_attr_request_vdm_cmd.attr,
	&class_attr_current_state.attr,
	&class_attr_adapter_id.attr,
	&class_attr_adapter_svid.attr,
	&class_attr_pd_verifed.attr,
	&class_attr_pdo2.attr,
	&class_attr_bq2597x_chip_ok.attr,
	&class_attr_bq2597x_slave_chip_ok.attr,
	&class_attr_bq2597x_bus_current.attr,
	&class_attr_bq2597x_slave_bus_current.attr,
	&class_attr_bq2597x_bus_delta.attr,
	&class_attr_bq2597x_bus_voltage.attr,
	&class_attr_bq2597x_battery_present.attr,
	&class_attr_bq2597x_slave_battery_present.attr,
	&class_attr_bq2597x_battery_voltage.attr,
	&class_attr_cc_orientation.attr,
	&class_attr_input_suspend.attr,
	&class_attr_fastchg_mode.attr,
	&class_attr_night_charging.attr,
	&class_attr_blank_status.attr,
	&class_attr_screen_cctog.attr,
	&class_attr_soc_decimal.attr,
	&class_attr_soc_decimal_rate.attr,
	&class_attr_apdo_max.attr,
	&class_attr_power_max.attr,
	&class_attr_fg_raw_soc.attr,
	&class_attr_shutdown_delay.attr,
	&class_attr_fake_temp.attr,
	&class_attr_thermal_remove.attr,
	&class_attr_mtbf_current.attr,
	&class_attr_smart_batt.attr,
	&class_attr_shipmode_count_reset.attr,
	&class_attr_battcont_online.attr,
	&class_attr_fake_cycle.attr,
	&class_attr_afp_temp.attr,
	&class_attr_plate_shock.attr,
	&class_attr_cc_short_vbus.attr,
	&class_attr_otg_ui_support.attr,
	&class_attr_cid_status.attr,
	&class_attr_cc_toggle.attr,
	&class_attr_smart_chg.attr,
	&class_attr_battery_param_reset.attr,
	&class_attr_battmoni_isc.attr,
	&class_attr_battmoni_soa.attr,
	&class_attr_fg1_qmax.attr,
	&class_attr_fg1_rm.attr,
	&class_attr_fg1_fcc.attr,
	&class_attr_fg1_soh.attr,
	&class_attr_fg1_fcc_soh.attr,
	&class_attr_fg1_cycle.attr,
	&class_attr_fg1_fastcharge.attr,
	&class_attr_fg1_current_max.attr,
	&class_attr_fg1_vol_max.attr,
	&class_attr_fg1_tsim.attr,
	&class_attr_fg1_tambient.attr,
	&class_attr_fg1_tremq.attr,
	&class_attr_fg1_tfullq.attr,
	&class_attr_fg1_rsoc.attr,
	&class_attr_fg1_ai.attr,
	&class_attr_fg1_temp_max.attr,
	&class_attr_fg1_time_ht.attr,
	&class_attr_fg1_time_ot.attr,
	&class_attr_fg1_seal_set.attr,
	&class_attr_fg1_seal_state.attr,
	&class_attr_fg1_df_check.attr,
	&class_attr_batt_sn.attr,
	&class_attr_max_life_vol.attr,
	&class_attr_max_life_temp.attr,
	&class_attr_over_vol_duration.attr,
	&class_attr_fg_vendor.attr,
	&class_attr_dam_ovpgate.attr,
	&class_attr_charging_suspend_battery.attr,
	&class_attr_is_eu_model.attr,
	&class_attr_pps_ptf.attr,
	&class_attr_batt_spec_enable.attr,
	&class_attr_batt_device_name.attr,
	&class_attr_pack_vendor_id.attr,
	&class_attr_pack_vendor_str.attr,
	&class_attr_last_node.attr,
	&class_attr_fake_soc.attr,
	&class_attr_restrict_chg.attr,
	&class_attr_restrict_cur.attr,
	&class_attr_ship_mode_en.attr,
	NULL,
};
ATTRIBUTE_GROUPS(qcom_battery);

static const struct class qcom_battery_class = {
	.name = "qcom-battery",
	.class_groups = qcom_battery_groups,
};

/* ---------------- Device registration & PMIC GLINK auxiliary driver ---------------- */

static void vermeer_dev_release(struct device *dev)
{
	kfree(dev);
}

static struct device *vermeer_create_child(struct device *parent, const char *name)
{
	struct device *dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	int ret;

	if (!dev)
		return ERR_PTR(-ENOMEM);

	dev->parent = parent;
	dev->release = vermeer_dev_release;
	dev_set_name(dev, "%s", name);
	ret = device_register(dev);
	if (ret) {
		put_device(dev);
		return ERR_PTR(ret);
	}
	return dev;
}

static void vermeer_ensure_supplies(void)
{
	static DEFINE_MUTEX(init_lock);
	struct device *soc_dev;
	struct power_supply_config usb_cfg = {};
	static char *const supplied_to[] = { "battery" };
	int ret;

	mutex_lock(&init_lock);
	if (g_bc.batt_psy) {
		mutex_unlock(&init_lock);
		return;
	}

	mutex_init(&g_bc.rw_lock);
	spin_lock_init(&g_bc.rx_lock);
	spin_lock_init(&g_bc.cache_lock);
	init_completion(&g_bc.ack);
	g_bc.wq = alloc_ordered_workqueue("vermeer_batt", WQ_FREEZABLE);
	INIT_WORK(&g_bc.up_work, vermeer_up_worker);
	INIT_WORK(&g_bc.notify_work, vermeer_notify_worker);
	INIT_DELAYED_WORK(&g_bc.poll_work, vermeer_poll_worker);
	g_bc.pm_nb.notifier_call = vermeer_batt_pm_notify;
	register_pm_notifier(&g_bc.pm_nb);

	soc_dev = bus_find_device_by_name(&platform_bus_type, NULL, "soc");
	if (!soc_dev)
		soc_dev = bus_find_device_by_name(&platform_bus_type, NULL, "soc@0");

	g_bc.glink_dev = vermeer_create_child(soc_dev, "soc:qcom,pmic_glink");
	if (soc_dev)
		put_device(soc_dev);
	if (IS_ERR(g_bc.glink_dev)) {
		pr_err("failed to create glink parent dev: %ld\n", PTR_ERR(g_bc.glink_dev));
		g_bc.glink_dev = NULL;
		mutex_unlock(&init_lock);
		return;
	}

	g_bc.chg_pdev = platform_device_alloc("soc:qcom,pmic_glink:qcom,battery_charger",
					      PLATFORM_DEVID_NONE);
	if (!g_bc.chg_pdev) {
		pr_err("failed to alloc charger pdev\n");
		mutex_unlock(&init_lock);
		return;
	}
	g_bc.chg_pdev->dev.parent = g_bc.glink_dev;
	g_bc.chg_pdev->dev.type = &vermeer_xm_uevent_dev_type;
	ret = platform_device_add(g_bc.chg_pdev);
	if (ret) {
		pr_err("failed to add charger pdev: %d\n", ret);
		platform_device_put(g_bc.chg_pdev);
		g_bc.chg_pdev = NULL;
		mutex_unlock(&init_lock);
		return;
	}
	g_bc.chg_dev = &g_bc.chg_pdev->dev;

	g_bc.batt_psy = power_supply_register(g_bc.chg_dev, &vermeer_batt_desc, NULL);
	if (IS_ERR(g_bc.batt_psy)) {
		pr_err("failed to register battery psy: %ld\n", PTR_ERR(g_bc.batt_psy));
		g_bc.batt_psy = NULL;
	}

	usb_cfg.supplied_to = (char **)supplied_to;
	usb_cfg.num_supplicants = ARRAY_SIZE(supplied_to);
	g_bc.usb_psy = power_supply_register(g_bc.chg_dev, &vermeer_usb_desc, &usb_cfg);
	if (IS_ERR(g_bc.usb_psy)) {
		pr_err("failed to register usb psy: %ld\n", PTR_ERR(g_bc.usb_psy));
		g_bc.usb_psy = NULL;
	}

	ret = class_register(&qcom_battery_class);
	if (!ret)
		g_bc.class_registered = true;
	else
		pr_err("failed to register qcom-battery class: %d\n", ret);

	pr_info("registered battery, usb, and qcom-battery class under %s\n",
		dev_name(g_bc.chg_dev));
	mutex_unlock(&init_lock);
}

static int vermeer_battmgr_aux_probe(struct auxiliary_device *adev,
				     const struct auxiliary_device_id *id)
{
	struct pmic_glink_client *client;

	vermeer_ensure_supplies();

	client = devm_pmic_glink_client_alloc(&adev->dev, PMIC_GLINK_OWNER_BATTMGR,
					      vermeer_batt_callback,
					      vermeer_batt_pdr_notify,
					      &g_bc);
	if (IS_ERR(client)) {
		pr_err("client_alloc failed rc=%ld\n", PTR_ERR(client));
		return PTR_ERR(client);
	}

	g_bc.client = client;
	pr_info("aux_probe attached to pmic_glink.power-supply\n");
	pmic_glink_client_register(client);
	return 0;
}

static const struct auxiliary_device_id vermeer_battmgr_id_table[] = {
	{ .name = "pmic_glink.power-supply", },
	{},
};
MODULE_DEVICE_TABLE(auxiliary, vermeer_battmgr_id_table);

static struct auxiliary_driver vermeer_battmgr_driver = {
	.name = "vermeer_pmic_glink_battery",
	.probe = vermeer_battmgr_aux_probe,
	.id_table = vermeer_battmgr_id_table,
};

static int __init vermeer_battery_init(void)
{
	int ret;

	vermeer_ensure_supplies();
	ret = auxiliary_driver_register(&vermeer_battmgr_driver);
	if (ret)
		pr_err("auxiliary_driver_register rc=%d\n", ret);
	return 0;
}
late_initcall(vermeer_battery_init);
