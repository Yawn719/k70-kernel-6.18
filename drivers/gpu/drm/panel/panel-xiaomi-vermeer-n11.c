// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Redmi K70 (vermeer) N11 Novatek 42-02-0a DSC command-mode panel driver.
 * Init sequence extracted from verified stock DTBO entry 53 (120 Hz timing@1),
 * on-table SHA-256: aeadb68d7dda9be07cab8712b3f8cc0053304e82b7e985b9558f279e7d47aa75.
 */

#include <linux/backlight.h>
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/namei.h>
#include <linux/poll.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/suspend.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <linux/vermeer_diag.h>
#include <linux/vermeer_display.h>
#include <linux/vermeer_thermal.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

#include <video/mipi_display.h>

#include "panel-xiaomi-vermeer-n11-doze.h"

/*
 * DTBO 53/54, N11 off-command: 20 ms after 0x28, 100 ms after 0x10.
 * OS4 often re-enables DSI for AOD shortly after blanking the display.
 */
#define N11_SLEEP_IN_MS		100
#define N11_RESET_HOLD_US	12000
#define N11_RAIL_HOLD_MS	350

struct vermeer_n11_cmd {
	u8 data_type;
	u16 offset;
	u16 len;
	u8 wait_ms;
};

static const u8 vermeer_n11_on_payloads[] = {
	0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00, 0x6f, 0x1a, 0xb5, 0x16, 0x6f, 0x02,
	0xb5, 0x15, 0x6f, 0x23, 0xb5, 0x15, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01,
	0xd2, 0x00, 0x00, 0x00, 0x00, 0x15, 0x6f, 0x05, 0xd2, 0x01, 0x00, 0x00,
	0x6f, 0x0e, 0xd2, 0x00, 0x00, 0x10, 0x13, 0x32, 0xe4, 0x80, 0x03, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33, 0x6f, 0x0a, 0xe4, 0x80, 0x03,
	0x00, 0x10, 0x00, 0x53, 0x6f, 0x03, 0xd8, 0x00, 0x6f, 0x09, 0xd8, 0x00,
	0x6f, 0x0f, 0xd8, 0x00, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0x6f, 0x01,
	0xd2, 0x00, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00, 0x6f, 0x1a, 0xc2, 0x00,
	0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0x6f, 0x0e, 0xb4, 0x1f, 0xff, 0xaa,
	0x55, 0xa5, 0x80, 0x6f, 0x02, 0xf5, 0x10, 0xf0, 0x55, 0xaa, 0x52, 0x08,
	0x01, 0x6f, 0x01, 0xc4, 0xe3, 0xff, 0xaa, 0x55, 0xa5, 0x80, 0x6f, 0x18,
	0xf8, 0x19, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0x6f, 0x02, 0xd2, 0x2a,
	0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0x6f, 0x01, 0xc5, 0x0b, 0x0b, 0x0b,
	0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00, 0x6f, 0x20, 0xc6, 0x55, 0x55, 0x55,
	0x55, 0x55, 0x55, 0x55, 0x55, 0xff, 0xaa, 0x55, 0xa5, 0x80, 0x6f, 0x1b,
	0xf4, 0x55, 0x6f, 0x19, 0xf2, 0x00, 0xff, 0xaa, 0x55, 0xa5, 0x81, 0x6f,
	0x18, 0xfb, 0x04, 0xff, 0xaa, 0x55, 0xa5, 0x81, 0x6f, 0x07, 0xfc, 0x08,
	0x2a, 0x00, 0x00, 0x05, 0x9f, 0x2b, 0x00, 0x00, 0x0c, 0x7f, 0x90, 0x03,
	0x91, 0xab, 0xa8, 0x00, 0x20, 0xd2, 0x00, 0x02, 0x86, 0x03, 0x5e, 0x00,
	0x0a, 0x03, 0x5b, 0x02, 0x63, 0x10, 0xf0, 0x35, 0x00, 0x5a, 0x01, 0x3b,
	0x00, 0x18, 0x00, 0x10, 0x53, 0x20, 0x51, 0x00, 0x00, 0x00, 0x00, 0x0f,
	0xff, 0x9c, 0x01, 0x2c, 0x00, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00, 0x6f,
	0x11, 0xb2, 0x0f, 0x2f, 0x4f, 0x0b, 0x03, 0x00, 0x00, 0x2f, 0x00, 0x5f,
	0x00, 0x26, 0x00, 0x8b, 0x00, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00, 0x6f,
	0x03, 0xc0, 0x10, 0x6f, 0x31, 0xdf, 0x20, 0xf0, 0x55, 0xaa, 0x52, 0x08,
	0x02, 0xcc, 0x30, 0xce, 0x01, 0xcc, 0x00, 0xf0, 0x55, 0xaa, 0x52, 0x08,
	0x01, 0xc3, 0x90, 0x04, 0x20, 0x13, 0xff, 0x00, 0x04, 0x20, 0x0e, 0xff,
	0x00, 0x6f, 0x0b, 0xc3, 0x06, 0x38, 0x1d, 0x06, 0x58, 0x17, 0x6f, 0x11,
	0xc3, 0x06, 0x45, 0x1d, 0x06, 0x41, 0x16, 0x6f, 0x17, 0xc3, 0x06, 0x38,
	0x1d, 0x06, 0x58, 0x17, 0x6f, 0x1d, 0xc3, 0x06, 0x38, 0x1d, 0x06, 0x41,
	0x16, 0x6f, 0x23, 0xc3, 0x06, 0x38, 0x1d, 0x06, 0x58, 0x17, 0xf0, 0x55,
	0xaa, 0x52, 0x08, 0x07, 0xc0, 0xb1, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00,
	0x6f, 0x01, 0xbe, 0x45, 0x6f, 0x05, 0xbe, 0x88, 0xf0, 0x55, 0xaa, 0x52,
	0x08, 0x00, 0x6f, 0x1a, 0xb5, 0x16, 0x6f, 0x02, 0xb5, 0x15, 0x6f, 0x23,
	0xb5, 0x15, 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0xd2, 0x00, 0x00, 0x00,
	0x01, 0x20, 0x6f, 0x05, 0xd2, 0x01, 0x01, 0x00, 0x6f, 0x0e, 0xd2, 0x03,
	0x00, 0x10, 0x03, 0xe4, 0xe4, 0x80, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x33, 0x6f, 0x0a, 0xe4, 0x80, 0x03, 0x00, 0x10, 0x00, 0x53,
	0x6f, 0x03, 0xd8, 0x00, 0x6f, 0x09, 0xd8, 0x00, 0x6f, 0x0f, 0xd8, 0x00,
	0xf0, 0x55, 0xaa, 0x52, 0x08, 0x01, 0x6f, 0x03, 0xc7, 0x37, 0xf0, 0x55,
	0xaa, 0x52, 0x08, 0x00, 0x6f, 0x18, 0xb4, 0x00, 0x10, 0x00, 0x10, 0x00,
	0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00,
	0x10, 0x00, 0x10, 0x00, 0x10, 0x6f, 0x46, 0xb4, 0x00, 0x10, 0x00, 0x10,
	0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x00, 0x10,
	0x00, 0x10, 0x00, 0x10, 0x00, 0x10, 0x6f, 0x02, 0xe4, 0x00, 0x00,
};

static const struct vermeer_n11_cmd vermeer_n11_on_cmds[] = {
	{ 0x39, 0, 6, 0 },
	{ 0x15, 6, 2, 0 },
	{ 0x15, 8, 2, 0 },
	{ 0x15, 10, 2, 0 },
	{ 0x15, 12, 2, 0 },
	{ 0x15, 14, 2, 0 },
	{ 0x15, 16, 2, 0 },
	{ 0x39, 18, 6, 0 },
	{ 0x39, 24, 6, 0 },
	{ 0x15, 30, 2, 0 },
	{ 0x39, 32, 4, 0 },
	{ 0x15, 36, 2, 0 },
	{ 0x39, 38, 6, 0 },
	{ 0x39, 44, 11, 0 },
	{ 0x15, 55, 2, 0 },
	{ 0x39, 57, 7, 0 },
	{ 0x15, 64, 2, 0 },
	{ 0x15, 66, 2, 0 },
	{ 0x15, 68, 2, 0 },
	{ 0x15, 70, 2, 0 },
	{ 0x15, 72, 2, 0 },
	{ 0x15, 74, 2, 0 },
	{ 0x39, 76, 6, 0 },
	{ 0x15, 82, 2, 0 },
	{ 0x15, 84, 2, 0 },
	{ 0x39, 86, 6, 0 },
	{ 0x15, 92, 2, 0 },
	{ 0x15, 94, 2, 0 },
	{ 0x39, 96, 6, 0 },
	{ 0x15, 102, 2, 0 },
	{ 0x15, 104, 2, 0 },
	{ 0x39, 106, 5, 0 },
	{ 0x15, 111, 2, 0 },
	{ 0x15, 113, 2, 0 },
	{ 0x39, 115, 6, 0 },
	{ 0x15, 121, 2, 0 },
	{ 0x15, 123, 2, 0 },
	{ 0x39, 125, 5, 0 },
	{ 0x15, 130, 2, 0 },
	{ 0x15, 132, 2, 0 },
	{ 0x39, 134, 6, 0 },
	{ 0x15, 140, 2, 0 },
	{ 0x15, 142, 2, 0 },
	{ 0x39, 144, 6, 0 },
	{ 0x15, 150, 2, 0 },
	{ 0x39, 152, 4, 0 },
	{ 0x39, 156, 6, 0 },
	{ 0x15, 162, 2, 0 },
	{ 0x39, 164, 9, 0 },
	{ 0x39, 173, 5, 0 },
	{ 0x15, 178, 2, 0 },
	{ 0x15, 180, 2, 0 },
	{ 0x15, 182, 2, 0 },
	{ 0x15, 184, 2, 0 },
	{ 0x39, 186, 5, 0 },
	{ 0x15, 191, 2, 0 },
	{ 0x15, 193, 2, 0 },
	{ 0x39, 195, 5, 0 },
	{ 0x15, 200, 2, 0 },
	{ 0x15, 202, 2, 0 },
	{ 0x39, 204, 5, 0 },
	{ 0x39, 209, 5, 0 },
	{ 0x15, 214, 2, 0 },
	{ 0x39, 216, 19, 0 },
	{ 0x15, 235, 2, 0 },
	{ 0x15, 237, 2, 0 },
	{ 0x39, 239, 5, 0 },
	{ 0x15, 244, 2, 0 },
	{ 0x39, 246, 7, 0 },
	{ 0x15, 253, 2, 0 },
	{ 0x15, 255, 2, 0 },
	{ 0x39, 257, 6, 0 },
	{ 0x15, 263, 2, 0 },
	{ 0x39, 265, 8, 0 },
	{ 0x15, 273, 2, 0 },
	{ 0x15, 275, 2, 0 },
	{ 0x15, 277, 2, 0 },
	{ 0x15, 279, 2, 0 },
	{ 0x39, 281, 6, 0 },
	{ 0x15, 287, 2, 0 },
	{ 0x39, 289, 2, 0 },
	{ 0x15, 291, 2, 0 },
	{ 0x15, 293, 2, 0 },
	{ 0x39, 295, 6, 0 },
	{ 0x15, 301, 2, 0 },
	{ 0x15, 303, 2, 20 },
	{ 0x15, 305, 2, 0 },
	{ 0x39, 307, 6, 0 },
	{ 0x39, 313, 12, 0 },
	{ 0x15, 325, 2, 0 },
	{ 0x39, 327, 7, 0 },
	{ 0x15, 334, 2, 0 },
	{ 0x39, 336, 7, 0 },
	{ 0x15, 343, 2, 0 },
	{ 0x39, 345, 7, 0 },
	{ 0x15, 352, 2, 0 },
	{ 0x39, 354, 7, 0 },
	{ 0x15, 361, 2, 0 },
	{ 0x39, 363, 7, 0 },
	{ 0x39, 370, 6, 0 },
	{ 0x15, 376, 2, 0 },
	{ 0x39, 378, 6, 0 },
	{ 0x15, 384, 2, 0 },
	{ 0x15, 386, 2, 0 },
	{ 0x15, 388, 2, 0 },
	{ 0x15, 390, 2, 0 },
	{ 0x39, 392, 6, 0 },
	{ 0x15, 398, 2, 0 },
	{ 0x15, 400, 2, 0 },
	{ 0x15, 402, 2, 0 },
	{ 0x15, 404, 2, 0 },
	{ 0x15, 406, 2, 0 },
	{ 0x15, 408, 2, 0 },
	{ 0x39, 410, 6, 0 },
	{ 0x39, 416, 6, 0 },
	{ 0x15, 422, 2, 0 },
	{ 0x39, 424, 4, 0 },
	{ 0x15, 428, 2, 0 },
	{ 0x39, 430, 6, 0 },
	{ 0x39, 436, 11, 0 },
	{ 0x15, 447, 2, 0 },
	{ 0x39, 449, 7, 0 },
	{ 0x15, 456, 2, 0 },
	{ 0x15, 458, 2, 0 },
	{ 0x15, 460, 2, 0 },
	{ 0x15, 462, 2, 0 },
	{ 0x15, 464, 2, 0 },
	{ 0x15, 466, 2, 0 },
	{ 0x39, 468, 6, 0 },
	{ 0x15, 474, 2, 0 },
	{ 0x15, 476, 2, 0 },
	{ 0x39, 478, 6, 0 },
	{ 0x15, 484, 2, 0 },
	{ 0x39, 486, 23, 0 },
	{ 0x15, 509, 2, 0 },
	{ 0x39, 511, 23, 0 },
	{ 0x15, 534, 2, 0 },
	{ 0x39, 536, 3, 0 },
};

struct mi_disp_event_resp {
	s32 disp_id;
	u32 type;
	u32 length;
	s32 data;
};

struct mi_disp_event_req {
	u32 flag;
	s32 disp_id;
	u32 type;
};

struct mi_disp_local_hbm_req {
	u32 flag;
	s32 disp_id;
	u32 local_hbm_value;
};

struct mi_disp_feature_req {
	u32 flag;
	s32 disp_id;
	s32 feature_id;
	s32 feature_val;
	u32 tx_len;
	u64 tx_ptr;
	u32 rx_len;
	u64 rx_ptr;
};

struct mi_disp_common_req {
	u32 flag;
	s32 disp_id;
	u32 value;
};

#define MI_DISP_EVENT_FOD		2
#define MI_DISP_EVENT_DOZE		3
#define MI_DISP_EVENT_51_BRIGHTNESS	5

#define MI_LHBM_OFF_FINGER_UP		0
#define MI_LHBM_OFF_AUTH_STOP		1
#define MI_LHBM_ON_WHITE_1000NIT	2
#define MI_LHBM_ON_WHITE_110NIT		3
#define MI_LHBM_ON_GREEN_500NIT		4

#define MI_DISP_CLIENT_QSIZE		32

/* Stock DTBO entry 53: mi,panel-3840pwm-dbv-threshold = <0x62> (98). */
#define VERMEER_N11_3840PWM_DBV_THRESH	0x62
#define VERMEER_N11_BL_MIN_LEVEL	0x19

struct mi_disp_client {
	struct list_head node;
	struct vermeer_n11 *ctx;
	spinlock_t lock;
	wait_queue_head_t wq;
	unsigned long event_mask;
	struct mi_disp_event_resp queue[MI_DISP_CLIENT_QSIZE];
	u32 head;
	u32 tail;
};

struct vermeer_n11 {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_dsc_config dsc;
	struct gpio_desc *reset_gpio;
	struct regulator *vddio;
	struct regulator *vddd_gpio;
	struct regulator *vddd_l11b;
	struct regulator *vci;
	struct mutex dsi_lock;
	bool prepared;
	bool dsi_active;
	bool bl_logged;
	bool initial_bl_ready;
	bool bl_initialized;
	bool em_32pulse;
	bool gamma_update_pending;
	struct n11_low_power lp;
	struct work_struct doze_work;
	struct delayed_work fod_ready_work;
	u32 pending_lhbm;
	bool rate_pending;
	u32 power_events;
	u32 aod_session;
	u16 aod_peak_dbv;
	u32 doze_changes;
	u32 doze_errors;
	bool lhbm_on;
	u32 lhbm_mode;
	u32 refresh_rate;
	u32 timing_switch_hz;
	ktime_t timing_switch_ts;
	u16 last_bl;
	struct delayed_work rail_off_work;
	ktime_t sleep_start;
	ktime_t reset_start;
	u32 reset_overlap_us;
	u32 prepare_us;
	bool hold_allowed;
	bool rails_held;
	bool quiescing;
	u32 deferred_off;
	u32 reused_rails;
	u32 reuse_fallbacks;
	struct delayed_work bl_work;
	struct delayed_work gamma_work;
	spinlock_t boled_lock;
	u32 boled_power;
	u32 boled_bl_dbv;
	u32 boled_r;
	u32 boled_g;
	u32 boled_b;
	/* Xiaomi mi_display /dev/mi_display/disp_feature & disp-DSI-0 sysfs */
	dev_t mi_devt;
	struct cdev mi_cdev;
	struct class *mi_class;
	struct device *mi_feat_dev;
	struct device *mi_dsi0_dev;
	spinlock_t clients_lock;
	struct list_head clients;
	u8 panel_id[3];
	char wp_info_str[64];
};

static inline struct vermeer_n11 *to_vermeer_n11(struct drm_panel *panel)
{
	return container_of(panel, struct vermeer_n11, panel);
}

static void mi_disp_client_push_locked(struct mi_disp_client *cli,
				       s32 disp_id, u32 type, s32 data)
{
	u32 next = (cli->head + 1) % MI_DISP_CLIENT_QSIZE;

	if (next == cli->tail)
		cli->tail = (cli->tail + 1) % MI_DISP_CLIENT_QSIZE;

	cli->queue[cli->head].disp_id = disp_id;
	cli->queue[cli->head].type = type;
	cli->queue[cli->head].length = sizeof(struct mi_disp_event_resp);
	cli->queue[cli->head].data = data;
	cli->head = next;
}

static void mi_disp_notify_clients(struct vermeer_n11 *ctx,
				   s32 disp_id, u32 type, s32 data)
{
	struct mi_disp_client *cli;
	unsigned long flags, cflags;

	if (type >= BITS_PER_LONG)
		return;

	spin_lock_irqsave(&ctx->clients_lock, flags);
	list_for_each_entry(cli, &ctx->clients, node) {
		spin_lock_irqsave(&cli->lock, cflags);
		if (test_bit(type, &cli->event_mask)) {
			mi_disp_client_push_locked(cli, disp_id, type, data);
			wake_up_interruptible(&cli->wq);
		}
		spin_unlock_irqrestore(&cli->lock, cflags);
	}
	spin_unlock_irqrestore(&ctx->clients_lock, flags);
}

static int vermeer_n11_dsi_write_hs(struct mipi_dsi_device *dsi,
				    u8 dtype, const u8 *buf, size_t len)
{
	struct mipi_dsi_msg msg = {
		.channel = dsi->channel,
		.type = dtype,
		.flags = 0,
		.tx_buf = buf,
		.tx_len = len,
	};
	ssize_t ret;

	ret = dsi->host->ops->transfer(dsi->host, &msg);
	return ret < 0 ? (int)ret : 0;
}

static int n11_tx(struct vermeer_n11 *ctx, const struct n11_packet *seq,
		  size_t count, bool lp)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	size_t i;

	lockdep_assert_held(&ctx->dsi_lock);
	for (i = 0; i < count; i++) {
		struct mipi_dsi_msg msg = {
			.channel = dsi->channel,
			.type = seq[i].type,
			.flags = lp ? MIPI_DSI_MSG_USE_LPM : 0,
			.tx_buf = seq[i].data,
			.tx_len = seq[i].len,
		};
		ssize_t ret = dsi->host->ops->transfer(dsi->host, &msg);

		if (ret < 0)
			return ret;
	}
	return 0;
}

/*
 * Stock DTBO entry 53 N11 auto-update-gamma & EM-cycle sequences:
 * - mi,mdss-dsi-auto-update-gamma-command (re-enables DBV gamma tracking
 *   after a refresh-rate timing switch's cc 30; ce 01 latch).
 * - mi,mdss-dsi-32pulse[-no51]-command / mi,mdss-dsi-16pulse[-no51]-command
 *   matching stock dsi_panel_send_em_cycle_setting_N11() at DBV <= 0x62.
 */
static int vermeer_n11_send_auto_gamma_locked(struct vermeer_n11 *ctx)
{
	static const u8 page2[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x02 };
	static const u8 auto_gamma[] = { 0xcc, 0x00 };
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x39, page2, sizeof(page2));
	if (!ret)
		ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x15, auto_gamma,
					       sizeof(auto_gamma));
	return ret;
}

static int vermeer_n11_flush_gamma_update_locked(struct vermeer_n11 *ctx)
{
	u32 hz = ctx->timing_switch_hz ? ctx->timing_switch_hz : 60;
	u32 target_us = (1000000U / hz) + 1000U;
	s64 elapsed_us;
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!ctx->gamma_update_pending)
		return 0;

	elapsed_us = ktime_to_us(ktime_sub(ktime_get(), ctx->timing_switch_ts));
	if (elapsed_us < (s64)target_us) {
		u32 remain_us = (u32)((s64)target_us - elapsed_us);

		usleep_range(remain_us, remain_us + 500U);
	}

	ret = vermeer_n11_send_auto_gamma_locked(ctx);
	if (!ret)
		ctx->gamma_update_pending = false;
	return ret;
}

static int vermeer_n11_send_em_cycle_no51_locked(struct vermeer_n11 *ctx,
						 bool use_32pulse)
{
	static const u8 page0[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00 };
	static const u8 off11[] = { 0x6f, 0x11 };
	static const u8 em32[] = { 0xb2, 0x1f, 0x3f, 0x5f, 0x17, 0x03, 0x00, 0x00 };
	static const u8 em16[] = { 0xb2, 0x0f, 0x2f, 0x4f, 0x0b, 0x03, 0x00, 0x00 };
	const u8 *b2 = use_32pulse ? em32 : em16;
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x39, page0, sizeof(page0));
	if (!ret)
		ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x15, off11, sizeof(off11));
	if (!ret)
		ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x39, b2, sizeof(em32));
	if (!ret)
		ctx->em_32pulse = use_32pulse;
	return ret;
}

static int vermeer_n11_send_em_cycle_switch_locked(struct vermeer_n11 *ctx,
						   bool to_32pulse)
{
	static const u8 dbv_62[] = { 0x51, 0x00, 0x62 };
	static const u8 dbv_63[] = { 0x51, 0x00, 0x63 };
	const u8 *first_51 = to_32pulse ? dbv_63 : dbv_62;
	const u8 *second_51 = to_32pulse ? dbv_62 : dbv_63;
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	ret = vermeer_n11_send_auto_gamma_locked(ctx);
	if (!ret)
		ctx->gamma_update_pending = false;
	if (!ret)
		ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x39, first_51, sizeof(dbv_62));
	if (!ret)
		ret = vermeer_n11_dsi_write_hs(ctx->dsi, 0x39, second_51, sizeof(dbv_62));
	if (!ret)
		ret = vermeer_n11_send_em_cycle_no51_locked(ctx, to_32pulse);
	return ret;
}

static int vermeer_n11_send_em_cycle_locked(struct vermeer_n11 *ctx,
					    u16 brightness)
{
	bool want_32pulse = brightness <= VERMEER_N11_3840PWM_DBV_THRESH;
	int ret = 0;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!brightness)
		return 0;

	if (!ctx->bl_initialized) {
		ret = vermeer_n11_send_em_cycle_no51_locked(ctx, want_32pulse);
		if (!ret)
			ctx->bl_initialized = true;
		return ret;
	}

	if (want_32pulse != ctx->em_32pulse)
		ret = vermeer_n11_send_em_cycle_switch_locked(ctx, want_32pulse);

	return ret;
}

/*
 * Exact stock N11 Novatek LHBM ON/OFF sequences from DTBO entry 54.
 * Command #22 (88 01 02 d0 0b 44) places the optical FOD LHBM circle at (720, 2884).
 */
static int vermeer_n11_send_lhbm_locked(struct vermeer_n11 *ctx, u32 mode, bool to_lp)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	unsigned long saved_flags;
	bool hlpm = ctx->lp.applied && !ctx->lhbm_on && mode != MI_LHBM_ON_GREEN_500NIT;
	int ret = 0;

	lockdep_assert_held(&ctx->dsi_lock);
	if (mode > MI_LHBM_ON_GREEN_500NIT)
		return -EINVAL;

	if (!ctx->dsi_active) {
		dev_dbg(&dsi->dev, "ignoring LHBM mode %u while panel is off\n", mode);
		return 0;
	}

	saved_flags = dsi->mode_flags;
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	if (mode == MI_LHBM_OFF_FINGER_UP || mode == MI_LHBM_OFF_AUTH_STOP) {
		static const u8 cmd_86[] = { 0x86, 0x00 };
		static const u8 cmd_87[] = { 0x87, 0x20 };
		static const u8 dim_off[] = { 0x53, 0x20 };
		u16 bl = ctx->last_bl;

		if (to_lp) {
			ret = n11_enter_doze(ctx, n11_target_dbv(&ctx->lp), true);
			if (!ret) {
				ctx->lhbm_on = false;
				ctx->lhbm_mode = mode;
				ctx->lp.applied = n11_target(&ctx->lp);
				ctx->lp.applied_dbv = n11_target_dbv(&ctx->lp);
				ctx->aod_peak_dbv = max(ctx->aod_peak_dbv, ctx->lp.applied_dbv);
				ctx->lp.retry = false;
				ctx->bl_initialized = false;
				ctx->doze_changes++;
			}
			goto out;
		}

		if (!ctx->lhbm_on && ctx->lp.applied)
			goto out;
		if (ctx->lp.requested && mode == MI_LHBM_OFF_FINGER_UP)
			bl = n11_doze_dbv(ctx->lp.requested);
		if (bl > 0 && bl < VERMEER_N11_BL_MIN_LEVEL)
			bl = VERMEER_N11_BL_MIN_LEVEL;

		ret = vermeer_n11_flush_gamma_update_locked(ctx);
		if (ret)
			goto out;
		/* Match stock N11 LHBM-off EM cycle restore (32pulse vs 16pulse). */
		ret = vermeer_n11_send_em_cycle_no51_locked(ctx,
				bl <= VERMEER_N11_3840PWM_DBV_THRESH);
		if (!ret)
			ctx->bl_initialized = true;
		if (!ret)
			ret = vermeer_n11_dsi_write_hs(dsi, 0x39, cmd_86, sizeof(cmd_86));
		if (!ret)
			ret = vermeer_n11_dsi_write_hs(dsi, 0x39, cmd_87, sizeof(cmd_87));
		if (!ret)
			ret = vermeer_n11_dsi_write_hs(dsi, 0x15, dim_off, sizeof(dim_off));
		if (!ret)
			ret = mipi_dsi_dcs_set_display_brightness_large(dsi, bl);
		if (ret < 0)
			goto out;
		if (ctx->lp.requested) {
			/*
			 * Finger-up keeps the AOD DBV for the unlock animation.
			 * AUTH_STOP instead hands control to normal backlight.
			 */
			ctx->lp.fod_normal = mode == MI_LHBM_OFF_FINGER_UP;
			ctx->lp.restore = ctx->lp.fod_normal;
			if (!ctx->lp.fod_normal)
				ctx->lp.requested = N11_NORMAL;
		}
		ctx->lhbm_on = false;
		ctx->lhbm_mode = mode;
	} else {
		static const u8 p01[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x02 };
		static const u8 p02[] = { 0xcc, 0x00 };
		static const u8 p03[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x07 };
		static const u8 p04[] = { 0xc0, 0xb1 };
		static const u8 p05[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00 };
		static const u8 p06[] = { 0xdf, 0x45, 0x00, 0x00 };
		static const u8 p07[] = { 0x6f, 0x13 };
		static const u8 p08[] = { 0xdf, 0x02, 0xd0, 0x0b, 0x42 };
		static const u8 p09[] = { 0x6f, 0x1b };
		static const u8 p10[] = { 0xdf, 0x02, 0x54, 0x0a, 0xc6 };
		static const u8 p11[] = { 0x6f, 0x1f };
		static const u8 p12[] = { 0xdf, 0x03, 0x4c, 0x0b, 0xbe };
		static const u8 p13[] = { 0x6f, 0x2b };
		static const u8 p14[] = { 0xdf, 0x3f, 0xff, 0x3f, 0xff, 0x3f, 0xff };
		static const u8 p15[] = { 0x6f, 0x32 };
		static const u8 p16[] = { 0xdf, 0x00, 0x00, 0x13, 0x00, 0x00, 0x00 };
		static const u8 p17[] = { 0x6f, 0x38 };
		static const u8 p18[] = { 0xdf, 0x00, 0x40 };
		static const u8 p19[] = { 0x6f, 0x88 };
		static const u8 p20[] = { 0xdf, 0x40 };
		static const u8 p21[] = { 0x6f, 0x00 };
		static const u8 p22[] = { 0x88, 0x01, 0x02, 0xd0, 0x0b, 0x44 };
		static const u8 p23[] = { 0x53, 0x20 };
		static const u8 p24[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00 };
		static const u8 p25[] = { 0x6f, 0x4c };
		u8 p26[3] = { 0xdf, 0x05, 0x1c };
		static const u8 p27[] = { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x02 };
		static const u8 rgb_1000[] = { 0xd0, 0x0b, 0x06, 0x09, 0x97, 0x0b, 0x69 };
		static const u8 rgb_110[]  = { 0xd0, 0x08, 0x00, 0x07, 0x26, 0x08, 0x7f };
		static const u8 rgb_grn[]  = { 0xd0, 0x00, 0x00, 0x08, 0xff, 0x00, 0x00 };
		static const u8 p29[] = { 0x6f, 0x01 };
		u8 p30[3] = { 0x87, 0x0d, 0xff };
		static const u8 p31[] = { 0x87, 0x21 };
		static const u8 p32[] = { 0x85, 0x00 };
		u16 cur_bl = hlpm ? n11_doze_dbv(ctx->lp.applied) :
				    (ctx->last_bl ? ctx->last_bl : 2048);
		const u8 *rgb = (mode == MI_LHBM_ON_WHITE_110NIT) ? rgb_110 :
				(mode == MI_LHBM_ON_GREEN_500NIT) ? rgb_grn : rgb_1000;
		const struct { u8 dt; const u8 *buf; size_t len; } seq[] = {
			{ 0x39, p01, sizeof(p01) }, { 0x15, p02, sizeof(p02) },
			{ 0x39, p03, sizeof(p03) }, { 0x39, p04, sizeof(p04) },
			{ 0x39, p05, sizeof(p05) }, { 0x39, p06, sizeof(p06) },
			{ 0x39, p07, sizeof(p07) }, { 0x39, p08, sizeof(p08) },
			{ 0x39, p09, sizeof(p09) }, { 0x39, p10, sizeof(p10) },
			{ 0x39, p11, sizeof(p11) }, { 0x39, p12, sizeof(p12) },
			{ 0x39, p13, sizeof(p13) }, { 0x39, p14, sizeof(p14) },
			{ 0x39, p15, sizeof(p15) }, { 0x39, p16, sizeof(p16) },
			{ 0x39, p17, sizeof(p17) }, { 0x39, p18, sizeof(p18) },
			{ 0x39, p19, sizeof(p19) }, { 0x39, p20, sizeof(p20) },
			{ 0x39, p21, sizeof(p21) }, { 0x39, p22, sizeof(p22) },
			{ 0x39, p23, sizeof(p23) }, { 0x39, p24, sizeof(p24) },
			{ 0x39, p25, sizeof(p25) }, { 0x39, p26, sizeof(p26) },
			{ 0x39, p27, sizeof(p27) }, { 0x39, rgb, 7 },
			{ 0x39, p29, sizeof(p29) }, { 0x39, p30, sizeof(p30) },
			{ 0x39, p31, sizeof(p31) }, { 0x39, p32, sizeof(p32) },
		};
		size_t i;

		/* Match stock msm_drm.ko mi_dsi_update_lhbm_cmd_DF_reg & 87reg for N11 */
		if (hlpm) {
			/* Stock aa_alpha_M11_PANEL_PA[252] and [25] with bit 12 set. */
			p30[1] = ctx->lp.applied == N11_DOZE_HBM ? 0x1e : 0x14;
			p30[2] = ctx->lp.applied == N11_DOZE_HBM ? 0x2b : 0xed;
		} else if (cur_bl >= 0x148) {
			u32 df_val = (u32)cur_bl << 2;
			p26[1] = (u8)((df_val >> 8) & 0xff);
			p26[2] = (u8)(df_val & 0xff);
			p30[1] = 0x1f;
			p30[2] = 0xff;
		}

		ret = vermeer_n11_flush_gamma_update_locked(ctx);
		if (ret)
			goto out;
		if (ctx->lp.applied && !hlpm) {
			ret = n11_exit_doze(ctx, ctx->lp.applied, true);
			if (ret)
				goto out;
		}
		if (hlpm && mode == MI_LHBM_ON_WHITE_1000NIT)
			ret = vermeer_n11_send_em_cycle_no51_locked(ctx,
						cur_bl <= VERMEER_N11_3840PWM_DBV_THRESH);
		if (!ret && hlpm) {
			if (ctx->lp.applied == N11_DOZE_COVERED) {
				static const struct n11_packet disp_on[] = {
					{ 0x05, 1, { 0x29 } },
				};

				ret = n11_tx(ctx, disp_on, ARRAY_SIZE(disp_on), false);
			}
			if (!ret)
				ret = n11_hlpm_prefix(ctx, ctx->lp.applied);
		}
		if (ret)
			goto out;
		for (i = hlpm ? 2 : 0; i < ARRAY_SIZE(seq); i++) {
			ret = vermeer_n11_dsi_write_hs(dsi, seq[i].dt,
						       seq[i].buf, seq[i].len);
			if (ret) {
				pr_emerg("K70DISP: lhbm mode=%u cmd %zu failed rc=%d\n",
					 mode, i, ret);
				break;
			}
		}
		if (!ret) {
			ctx->gamma_update_pending = false;
			ctx->lp.applied = N11_NORMAL;
			ctx->lp.applied_dbv = 0;
			ctx->lp.retry = false;
			ctx->lhbm_on = true;
			ctx->lhbm_mode = mode;
		}
	}

out:
	if (ret && (ctx->lp.requested || ctx->lp.applied)) {
		ctx->lp.retry = true;
		ctx->doze_errors++;
	}
	dsi->mode_flags = saved_flags;
	pr_emerg("K70DISP: lhbm mode=%u on=%d rc=%d\n", mode, ctx->lhbm_on, ret);
	return ret;
}

static int vermeer_n11_power_on(struct vermeer_n11 *ctx)
{
	int ret;

	/* Exact stock dsi_panel_pwr_supply_N11 order and post-on delays. */
	ret = regulator_enable(ctx->vddio);
	if (ret)
		return ret;
	usleep_range(1000, 2000);

	ret = regulator_enable(ctx->vddd_gpio);
	if (ret)
		goto err_vddio;
	usleep_range(1000, 2000);

	ret = regulator_enable(ctx->vddd_l11b);
	if (ret)
		goto err_vddd_gpio;

	ret = regulator_enable(ctx->vci);
	if (ret)
		goto err_vddd_l11b;
	usleep_range(10000, 11000);

	return 0;

err_vddd_l11b:
	regulator_disable(ctx->vddd_l11b);
err_vddd_gpio:
	regulator_disable(ctx->vddd_gpio);
err_vddio:
	regulator_disable(ctx->vddio);
	return ret;
}

static void vermeer_n11_power_off(struct vermeer_n11 *ctx)
{
	regulator_disable(ctx->vci);
	regulator_disable(ctx->vddd_l11b);
	usleep_range(3000, 4000);
	usleep_range(15000, 16000);
	regulator_disable(ctx->vddd_gpio);
	usleep_range(25000, 26000);
	regulator_disable(ctx->vddio);
}

/*
 * Once the bridge is down only the reset GPIO and regulator votes are
 * available. Never queue DSI transfers from this work. A fast prepare or
 * system suspend can bring the timer forward, but never the sleep-in limit.
 */
static bool n11_can_hold(struct vermeer_n11 *ctx)
{
	return !ctx->quiescing && system_state == SYSTEM_RUNNING &&
	       !pm_suspend_in_progress();
}

/* The host is already off. Only assert reset after Sleep In has settled. */
static void n11_assert_held_reset_locked(struct vermeer_n11 *ctx)
{
	s64 left;

	lockdep_assert_held(&ctx->dsi_lock);
	if (ctx->reset_start)
		return;

	left = N11_SLEEP_IN_MS * USEC_PER_MSEC - ktime_us_delta(ktime_get(), ctx->sleep_start);
	if (left > 0)
		usleep_range(left, left + 1000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	ctx->reset_start = ktime_get();
}

static bool n11_finish_hold_locked(struct vermeer_n11 *ctx, bool prepare)
{
	s64 elapsed;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!ctx->rails_held)
		return false;

	n11_assert_held_reset_locked(ctx);
	ctx->rails_held = false;
	elapsed = ktime_us_delta(ktime_get(), ctx->sleep_start);
	if (!prepare || !n11_can_hold(ctx) || elapsed >= N11_RAIL_HOLD_MS * USEC_PER_MSEC) {
		vermeer_n11_power_off(ctx);
		return false;
	}

	/* Credit only time actually spent in reset, never the scheduled delay. */
	elapsed = ktime_us_delta(ktime_get(), ctx->reset_start);
	ctx->reset_overlap_us = min_t(s64, elapsed, N11_RESET_HOLD_US);
	if (elapsed < N11_RESET_HOLD_US) {
		unsigned long left = N11_RESET_HOLD_US - elapsed;

		usleep_range(left, left + 1000);
	}
	return true;
}

static void n11_hold_timer_locked(struct vermeer_n11 *ctx)
{
	s64 left;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!ctx->rails_held)
		return;

	n11_assert_held_reset_locked(ctx);
	left = N11_RAIL_HOLD_MS - ktime_ms_delta(ktime_get(), ctx->sleep_start);
	if (left > 0 && n11_can_hold(ctx))
		mod_delayed_work(system_wq, &ctx->rail_off_work, msecs_to_jiffies(left));
	else
		n11_finish_hold_locked(ctx, false);
}

static void n11_unprepare_rails_locked(struct vermeer_n11 *ctx)
{
	s64 left;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!ctx->hold_allowed) {
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		vermeer_n11_power_off(ctx);
		return;
	}

	ctx->hold_allowed = false;
	ctx->rails_held = true;
	ctx->reset_start = 0;
	left = N11_RAIL_HOLD_MS - ktime_ms_delta(ktime_get(), ctx->sleep_start);
	if (left <= 0 || !n11_can_hold(ctx)) {
		n11_finish_hold_locked(ctx, false);
		return;
	}

	ctx->deferred_off++;
	left = N11_SLEEP_IN_MS - ktime_ms_delta(ktime_get(), ctx->sleep_start);
	mod_delayed_work(system_wq, &ctx->rail_off_work, msecs_to_jiffies(max_t(s64, 0, left)));
}

static void n11_rail_off_work(struct work_struct *work)
{
	struct vermeer_n11 *ctx = container_of(to_delayed_work(work),
					       struct vermeer_n11, rail_off_work);

	mutex_lock(&ctx->dsi_lock);
	n11_hold_timer_locked(ctx);
	mutex_unlock(&ctx->dsi_lock);
}

static void vermeer_n11_reset(struct vermeer_n11 *ctx)
{
	/* Stock qcom,mdss-dsi-reset-sequence = <1 11 0 1 1 11> (GPIO_ACTIVE_LOW). */
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(11000, 12000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(11000, 12000);
}

static int vermeer_n11_send_on_table(struct vermeer_n11 *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	size_t i;

	for (i = 0; i < ARRAY_SIZE(vermeer_n11_on_cmds); i++) {
		const struct vermeer_n11_cmd *cmd = &vermeer_n11_on_cmds[i];
		struct mipi_dsi_msg msg = {
			.channel = dsi->channel,
			.type = cmd->data_type,
			.flags = MIPI_DSI_MSG_USE_LPM,
			.tx_buf = &vermeer_n11_on_payloads[cmd->offset],
			.tx_len = cmd->len,
		};
		ssize_t ret;

		ret = dsi->host->ops->transfer(dsi->host, &msg);
		if (ret < 0) {
			dev_err(&dsi->dev, "K70DISP: n11 init cmd %zu failed: %zd\n", i, ret);
			return ret;
		}
		if (cmd->wait_ms)
			usleep_range(cmd->wait_ms * 1000, cmd->wait_ms * 1000 + 10);
	}

	return 0;
}

static int vermeer_n11_send_bl(struct vermeer_n11 *ctx, u16 brightness)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	unsigned long saved_flags;
	int ret_gamma = 0, ret_em = 0, ret_bl = 0;

	if (brightness > 0 && brightness < VERMEER_N11_BL_MIN_LEVEL)
		brightness = VERMEER_N11_BL_MIN_LEVEL;

	mutex_lock(&ctx->dsi_lock);
	if (!ctx->dsi_active) {
		mutex_unlock(&ctx->dsi_lock);
		return 0;
	}

	WRITE_ONCE(ctx->last_bl, brightness);
	if (ctx->lp.applied || ctx->lp.fod_normal || ctx->lp.retry || ctx->lp.blanking) {
		/* The backlight core may replay its normal DBV after enable. */
		mutex_unlock(&ctx->dsi_lock);
		return 0;
	}
	if (!ctx->lhbm_on) {
		saved_flags = dsi->mode_flags;
		dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
		ret_gamma = vermeer_n11_flush_gamma_update_locked(ctx);
		if (brightness == 0)
			ctx->bl_initialized = false;
		else
			ret_em = vermeer_n11_send_em_cycle_locked(ctx, brightness);
		ret_bl = mipi_dsi_dcs_set_display_brightness_large(dsi, brightness);
		dsi->mode_flags = saved_flags;
		if (ret_gamma < 0 || ret_em < 0 || ret_bl < 0)
			dev_err_ratelimited(&dsi->dev,
				"brightness %u: gamma rc=%d, em rc=%d, bl rc=%d\n",
				brightness, ret_gamma, ret_em, ret_bl);
	}
	mutex_unlock(&ctx->dsi_lock);

	mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_51_BRIGHTNESS, (s32)brightness);
	return ret_bl;
}

static void vermeer_n11_bl_work_fn(struct work_struct *work)
{
	struct vermeer_n11 *ctx = container_of(to_delayed_work(work),
					       struct vermeer_n11, bl_work);

	if (!READ_ONCE(ctx->initial_bl_ready)) {
		vermeer_wait_first_frame();
		WRITE_ONCE(ctx->initial_bl_ready, true);
	}
	/* Retry the backlight update without issuing diagnostic DSI reads. */
	if (ctx->panel.backlight)
		backlight_update_status(ctx->panel.backlight);
}

static void vermeer_n11_gamma_work_fn(struct work_struct *work)
{
	struct vermeer_n11 *ctx = container_of(to_delayed_work(work),
					       struct vermeer_n11, gamma_work);

	mutex_lock(&ctx->dsi_lock);
	if (ctx->dsi_active && !ctx->lhbm_on && ctx->gamma_update_pending) {
		unsigned long saved_flags = ctx->dsi->mode_flags;
		int ret;

		ctx->dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
		ret = vermeer_n11_flush_gamma_update_locked(ctx);
		ctx->dsi->mode_flags = saved_flags;
		if (ret < 0)
			dev_warn_ratelimited(&ctx->dsi->dev,
				"auto-update-gamma restore failed: %d\n", ret);
	}
	mutex_unlock(&ctx->dsi_lock);
}

/*
 * N11 Novatek DDIC refresh-rate timing switch sequences extracted from stock
 * DTBO entry 53 (timing@1 = 120 Hz, timing@2 = 90 Hz, timing@0 = 60 Hz).
 * All three timings share the same DSI link timing/clock; the DDIC switches its
 * internal scan rate through these DCS writes while the host link stays at
 * the native 120 Hz timing.
 */
struct vermeer_n11_ts_cmd {
	u8 dtype;
	u8 len;
	u8 data[6];
};

static int vermeer_n11_apply_refresh_rate(struct vermeer_n11 *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	unsigned long saved_flags = dsi->mode_flags;
	u32 hz = ctx->refresh_rate;
	const struct vermeer_n11_ts_cmd seq[] = {
		{ 0x15, 2, { 0x2f, hz == 120 ? 0x00 : hz == 90 ? 0x01 : 0x02 } },
		{ 0x15, 2, { 0x26, hz == 120 ? 0x00 : 0x02 } },
		{ 0x15, 2, { 0x8b, hz == 90 ? 0x10 : 0x00 } },
		{ 0x39, 6, { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00 } },
		{ 0x15, 2, { 0x6f, 0x03 } },
		{ 0x15, 2, { 0xc0, 0x10 } },
		{ 0x15, 2, { 0x6f, 0x31 } },
		{ 0x15, 2, { 0xdf, hz == 60 ? 0x21 : 0x20 } },
		{ 0x39, 6, { 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x02 } },
		{ 0x15, 2, { 0xcc, 0x30 } },
		{ 0x15, 2, { 0xce, 0x01 } },
	};
	size_t i;
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	for (i = 0; i < ARRAY_SIZE(seq); i++) {
		ret = vermeer_n11_dsi_write_hs(dsi, seq[i].dtype,
					       seq[i].data, seq[i].len);
		if (ret)
			break;
	}
	/*
	 * Timing switch leaves page 2 reg 0xCC = 0x30 (auto-update-gamma
	 * disabled) while 0xCE = 0x01 latches on the next VSYNC. Match stock
	 * msm_drm.ko by re-enabling 0xCC = 0x00 once >= 1 frame has elapsed,
	 * both asynchronously via gamma_work and synchronously before any 0x51
	 * brightness update.
	 */
	if (!ret || i > 9) {
		ctx->timing_switch_ts = ktime_get();
		ctx->timing_switch_hz = hz;
		ctx->gamma_update_pending = true;
		mod_delayed_work(system_wq, &ctx->gamma_work,
				 msecs_to_jiffies(DIV_ROUND_UP(1000U, hz) + 2U));
	}
	usleep_range(1500, 2500);
	dsi->mode_flags = saved_flags;
	if (!ret) {
		vermeer_panel_set_rate(hz);
		dev_info_once(&dsi->dev, "N11 first scan rate switch: %u Hz\n", hz);
	}
	return ret;
}

/*
 * All requests, including those received while the DSI host is off, are
 * serialized with backlight, gamma, local HBM and panel disable.
 */
static int n11_apply_doze_locked(struct vermeer_n11 *ctx)
{
	struct n11_low_power *lp = &ctx->lp;
	enum n11_doze target = n11_target(lp);
	u16 dbv = n11_target_dbv(lp);
	int ret = 0;

	lockdep_assert_held(&ctx->dsi_lock);
	if (!ctx->dsi_active || ctx->lhbm_on || lp->blanking)
		return 0;
	if (lp->applied == target && lp->applied_dbv == dbv && !lp->retry) {
		if (!target && !lp->fod_normal && lp->restore)
			goto restore;
		return 0;
	}

	ret = vermeer_n11_flush_gamma_update_locked(ctx);
	if (!ret) {
		static const struct n11_packet disp_off[] = {
			{ 0x05, 1, { 0x28 } },
		};
		static const struct n11_packet disp_on[] = {
			{ 0x05, 1, { 0x29 } },
		};

		/* Restore emission before changing AOD/normal registers when uncovering. */
		if (lp->applied == N11_DOZE_COVERED &&
		    target != N11_DOZE_COVERED)
			ret = n11_tx(ctx, disp_on, ARRAY_SIZE(disp_on), false);
		/* Match the N11 DTBO sequence, including 0x39 and 0x65 after DBV. */
		if (!ret) {
			if (target)
				ret = n11_enter_doze(ctx, dbv, false);
			else
				ret = n11_exit_doze(ctx, lp->applied, lp->fod_normal);
		}
		/* Zero AOD DBV alone only dims N11; send HS 0x28 + 20ms while covered. */
		if (!ret && target == N11_DOZE_COVERED &&
		    lp->applied != N11_DOZE_COVERED) {
			ret = n11_tx(ctx, disp_off, ARRAY_SIZE(disp_off), false);
			if (!ret)
				msleep(20);
		}
		if (target == N11_DOZE_COVERED || lp->applied == N11_DOZE_COVERED)
			pr_info("K70DISP: cover %u->%u dbv=%u rc=%d\n",
				lp->applied, target, dbv, ret);
	}
	if (ret) {
		lp->retry = true;
		ctx->doze_errors++;
		dev_err_ratelimited(&ctx->dsi->dev, "N11 doze %u -> %u failed: %d\n",
				    lp->applied, target, ret);
		return ret;
	}

	lp->retry = false;
	lp->applied = target;
	lp->applied_dbv = dbv;
	ctx->aod_peak_dbv = max(ctx->aod_peak_dbv, dbv);
	vermeer_thermal_screen(!target);
	ctx->doze_changes++;
	ctx->bl_initialized = false;
	lp->restore = true;
restore:
	if (!target && !lp->fod_normal) {
		lp->restore = false;
		if (ctx->rate_pending) {
			ret = vermeer_n11_apply_refresh_rate(ctx);
			ctx->rate_pending = ret != 0;
		}
		/* Avoid taking the backlight update lock under dsi_lock. */
		mod_delayed_work(system_wq, &ctx->bl_work, 0);
	}
	return ret;
}

static void n11_doze_work(struct work_struct *work)
{
	struct vermeer_n11 *ctx = container_of(work, struct vermeer_n11, doze_work);

	mutex_lock(&ctx->dsi_lock);
	n11_apply_doze_locked(ctx);
	mutex_unlock(&ctx->dsi_lock);
}

enum n11_request {
	N11_BRIGHTNESS,
	N11_FOD_NORMAL,
	N11_POWER,
};

static int n11_fod_locked(struct vermeer_n11 *ctx, u32 mode);

/* Odd generations accept samples. Invalidate outstanding writes on wake. */
static void n11_aod_session_locked(struct vermeer_n11 *ctx, bool active)
{
	if ((ctx->aod_session & 1) == active)
		return;

	ctx->aod_session++;
	if (active)
		ctx->aod_peak_dbv = ctx->lp.applied_dbv;
	ctx->lp.ambient = N11_NORMAL;
	if (ctx->mi_dsi0_dev)
		sysfs_notify(&ctx->mi_dsi0_dev->kobj, NULL, "doze_state");
}

static int n11_ambient_locked(struct vermeer_n11 *ctx, u32 session, u32 level)
{
	if (!(session & 1) || session != ctx->aod_session ||
	    !ctx->lp.requested || ctx->lp.blanking)
		return -EAGAIN;
	if ((level > N11_DOZE_COVERED && level < N11_AOD_MIN) || level > N11_AOD_MAX)
		return -EINVAL;
	ctx->lp.ambient = level;
	return n11_apply_doze_locked(ctx);
}

static int n11_request(struct vermeer_n11 *ctx, enum n11_request request,
		       u32 value, bool nonblock)
{
	struct n11_low_power *lp = &ctx->lp;
	int ret = 0;

	if ((request == N11_BRIGHTNESS && value > N11_DOZE_LBM) ||
	    (request == N11_FOD_NORMAL && value > 1) ||
	    (request == N11_POWER && value > N11_LP2))
		return -EINVAL;

	mutex_lock(&ctx->dsi_lock);
	switch (request) {
	case N11_BRIGHTNESS:
		lp->requested = value;
		/* A repeated framework preset must not discard a stable lux
		 * sample. On-change sensors may not report it again.
		 */
		if (lp->ambient < N11_DOZE_COVERED)
			lp->ambient = N11_NORMAL;
		if (!value)
			n11_aod_session_locked(ctx, false);
		if (value && !ctx->dsi_active)
			lp->blanking = false;
		if (!value)
			lp->fod_normal = false;
		break;
	case N11_FOD_NORMAL:
		if (ctx->lhbm_on || !lp->requested)
			goto unlock;
		lp->fod_normal = value;
		break;
	case N11_POWER:
		ctx->power_events++;
		n11_power_request(lp, value);
		n11_aod_session_locked(ctx, value == N11_LP1 || value == N11_LP2);
		/* DRM disable owns the actual blank and sleep-in. */
		if (value == N11_OFF) {
			ctx->pending_lhbm = 0;
			goto unlock;
		}
		break;
	}
	if (nonblock)
		schedule_work(&ctx->doze_work);
	else
		ret = n11_apply_doze_locked(ctx);
	if (!ret && request == N11_POWER && ctx->dsi_active && ctx->pending_lhbm)
		ret = n11_fod_locked(ctx, ctx->pending_lhbm);
	if (!ret && request == N11_BRIGHTNESS)
		mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_DOZE, value);
unlock:
	mutex_unlock(&ctx->dsi_lock);
	return ret;
}

static int vermeer_n11_prepare(struct drm_panel *panel)
{
	struct vermeer_n11 *ctx = to_vermeer_n11(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct drm_dsc_picture_parameter_set pps;
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = dsi };
	ktime_t start = ktime_get();
	bool reuse;
	int ret;

	cancel_delayed_work_sync(&ctx->rail_off_work);
	mutex_lock(&ctx->dsi_lock);
	ctx->reset_overlap_us = 0;
	ctx->prepare_us = 0;
	reuse = n11_finish_hold_locked(ctx, true);
power_on:
	ret = reuse ? 0 : vermeer_n11_power_on(ctx);
	if (ret < 0) {
		vermeer_ice_note("n11_pwr(rc=%d); ", ret);
		pr_err("K70DISP: n11_power_on rc=%d\n", ret);
		goto unlock;
	}

	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
		dev_info_ratelimited(&dsi->dev, "K70DISP: N11 rails ready, reset asserted=%d\n",
				     gpiod_get_value_cansleep(ctx->reset_gpio));
	vermeer_n11_reset(ctx);

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	ret = vermeer_n11_send_on_table(ctx);
	if (ret < 0)
		goto err;

	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_usleep_range(&dsi_ctx, 120000, 120010);
	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);
	mipi_dsi_usleep_range(&dsi_ctx, 20000, 20010);
	if (dsi_ctx.accum_err) {
		ret = dsi_ctx.accum_err;
		goto err;
	}

	/* Clear LPM after LP init commands, then send 128-byte PPS in HS mode like stock. */
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	drm_dsc_pps_payload_pack(&pps, &ctx->dsc);
	ret = mipi_dsi_picture_parameter_set(dsi, &pps);
	if (ret < 0) {
		pr_err("K70DISP: n11 PPS failed: %d\n", ret);
		goto err;
	}

	/* Stock N11 enables DSC via 0x90 0x03 + 0x91 + 0x0a PPS and NEVER sends 0x07. */
	usleep_range(28000, 28010);
	ctx->bl_initialized = false;
	ctx->em_32pulse = false;
	ctx->gamma_update_pending = false;
	if (reuse)
		ctx->reused_rails++;
	ctx->prepare_us = ktime_us_delta(ktime_get(), start);
	WRITE_ONCE(ctx->prepared, true);
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
		dev_info_ratelimited(&dsi->dev, "K70DISP: N11 display on and PPS sent\n");
	vermeer_ice_note("n11_prep(rc=0); ");
	ret = 0;
	goto unlock;

err:
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	vermeer_ice_note("n11_prep(rc=%d); ", ret);
	pr_err("K70DISP: n11_prep failed rc=%d\n", ret);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	vermeer_n11_power_off(ctx);
	if (reuse) {
		/* Retry once from a full power cycle, including a fresh DSI error state. */
		ctx->reuse_fallbacks++;
		ctx->reset_overlap_us = 0;
		reuse = false;
		dsi_ctx.accum_err = 0;
		goto power_on;
	}
unlock:
	mutex_unlock(&ctx->dsi_lock);
	return ret;
}

static void n11_fod_ready(struct work_struct *work)
{
	struct vermeer_n11 *ctx = container_of(to_delayed_work(work),
					       struct vermeer_n11, fod_ready_work);

	mutex_lock(&ctx->dsi_lock);
	if (ctx->dsi_active && !ctx->lp.blanking && ctx->lhbm_on &&
	    !delayed_work_pending(&ctx->fod_ready_work))
		mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_FOD,
				       ctx->lhbm_mode == MI_LHBM_ON_WHITE_110NIT ? 0xc : 0x8);
	mutex_unlock(&ctx->dsi_lock);
}

/*
 * Defer a press while the DRM host is off. A release cancels it, including
 * when the user lifted the finger before the next modeset.
 */
static int n11_fod_locked(struct vermeer_n11 *ctx, u32 mode)
{
	bool press = mode >= MI_LHBM_ON_WHITE_1000NIT;
	int ret;

	lockdep_assert_held(&ctx->dsi_lock);
	if (mode > MI_LHBM_ON_GREEN_500NIT)
		return -EINVAL;
	ctx->pending_lhbm = 0;
	if (!ctx->dsi_active || ctx->lp.blanking) {
		if (press)
			ctx->pending_lhbm = mode;
		else
			mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_FOD, 0);
		return 0;
	}
	if (press && ctx->lhbm_on && mode == ctx->lhbm_mode)
		return 0;
	if (!press && !ctx->lhbm_on) {
		mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_FOD, 0);
		return 0;
	}
	ret = vermeer_n11_send_lhbm_locked(ctx, mode, false);
	if (ret)
		return ret;
	if (press) {
		/* Give the circle two frames at 120 Hz before signalling ready. */
		mod_delayed_work(system_wq, &ctx->fod_ready_work, msecs_to_jiffies(17));
	} else {
		cancel_delayed_work(&ctx->fod_ready_work);
		mi_disp_notify_clients(ctx, 0, MI_DISP_EVENT_FOD, 0);
		if (!ctx->lp.applied && !ctx->lp.fod_normal && ctx->rate_pending) {
			ret = vermeer_n11_apply_refresh_rate(ctx);
			ctx->rate_pending = ret != 0;
		}
	}
	return ret;
}

static int vermeer_n11_enable(struct drm_panel *panel)
{
	struct vermeer_n11 *ctx = to_vermeer_n11(panel);
	int ret;

	mutex_lock(&ctx->dsi_lock);
	ctx->dsi_active = ctx->prepared;
	/* Panel init already programs the native 120 Hz timing. Re-sending the
	 * DCS timing-switch sequence while the panel is being enabled (notably
	 * during the OFF -> DOZE transition) leaves the DDIC in a state where the
	 * next wake-up stays blank. Only non-native rates need re-applying.
	 */
	if (ctx->dsi_active && READ_ONCE(ctx->refresh_rate) != 120) {
		ret = vermeer_n11_apply_refresh_rate(ctx);
		if (ret)
			dev_warn(&ctx->dsi->dev, "Cannot restore %u Hz: %d\n",
				 READ_ONCE(ctx->refresh_rate), ret);
	}
	ctx->rate_pending = false;
	ret = n11_apply_doze_locked(ctx);
	vermeer_thermal_screen(ctx->dsi_active && !ctx->lp.applied);
	if (!ret && ctx->pending_lhbm)
		ret = n11_fod_locked(ctx, ctx->pending_lhbm);
	if (ret)
		dev_warn_ratelimited(&ctx->dsi->dev, "pending display request failed: %d\n", ret);
	mutex_unlock(&ctx->dsi_lock);
	/* Allow the first command-mode transfer to replace uninitialized panel RAM. */
	schedule_delayed_work(&ctx->bl_work,
			      msecs_to_jiffies(READ_ONCE(ctx->initial_bl_ready) ? 300 : 0));
	vermeer_ice_note("n11_en(rc=0); ");
	return 0;
}

static int vermeer_n11_disable(struct drm_panel *panel)
{
	struct vermeer_n11 *ctx = to_vermeer_n11(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	int off_ret, sleep_ret;

	cancel_delayed_work_sync(&ctx->bl_work);
	cancel_delayed_work_sync(&ctx->gamma_work);
	mutex_lock(&ctx->dsi_lock);
	/*
	 * Only bridge a normal lit display to a possible short AOD transition.
	 * AOD timeout, FOD, failed transitions and shutdown use full power-off.
	 */
	ctx->hold_allowed = ctx->dsi_active && READ_ONCE(ctx->initial_bl_ready) &&
			    ctx->power_events && !ctx->lp.applied && !ctx->lp.requested &&
			    !ctx->lp.fod_normal && !ctx->lp.retry && !ctx->lhbm_on &&
			    n11_can_hold(ctx);
	ctx->dsi_active = false;
	vermeer_thermal_screen(false);
	ctx->pending_lhbm = 0;
	n11_aod_session_locked(ctx, false);
	ctx->lp = (struct n11_low_power){};
	ctx->lhbm_on = false;
	ctx->bl_initialized = false;
	ctx->em_32pulse = false;
	ctx->gamma_update_pending = false;
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	off_ret = mipi_dsi_dcs_set_display_off(dsi);
	usleep_range(20000, 20010);
	sleep_ret = mipi_dsi_dcs_enter_sleep_mode(dsi);
	if (off_ret < 0 || sleep_ret < 0)
		ctx->hold_allowed = false;
	if (ctx->hold_allowed)
		ctx->sleep_start = ktime_get();
	else
		msleep(N11_SLEEP_IN_MS);
	mutex_unlock(&ctx->dsi_lock);
	cancel_delayed_work_sync(&ctx->gamma_work);
	cancel_delayed_work_sync(&ctx->bl_work);

	cancel_delayed_work_sync(&ctx->fod_ready_work);
	if (off_ret < 0 || sleep_ret < 0)
		dev_warn(&dsi->dev, "power down: display off rc=%d, sleep rc=%d\n",
			 off_ret, sleep_ret);

	/* Unprepare resets and powers off the panel even on a DSI error. */
	return 0;
}

static int vermeer_n11_unprepare(struct drm_panel *panel)
{
	struct vermeer_n11 *ctx = to_vermeer_n11(panel);

	cancel_delayed_work_sync(&ctx->bl_work);
	cancel_delayed_work_sync(&ctx->gamma_work);
	mutex_lock(&ctx->dsi_lock);
	ctx->dsi_active = false;
	ctx->bl_initialized = false;
	ctx->em_32pulse = false;
	ctx->gamma_update_pending = false;
	WRITE_ONCE(ctx->prepared, false);
	ctx->lhbm_on = false;
	n11_unprepare_rails_locked(ctx);
	mutex_unlock(&ctx->dsi_lock);
	cancel_delayed_work_sync(&ctx->gamma_work);
	return 0;
}

static const struct drm_display_mode vermeer_n11_mode_120hz = {
	.clock = (1440 + 8 + 12 + 8) * (3200 + 16 + 14 + 6) * 120 / 1000,
	.hdisplay = 1440,
	.hsync_start = 1440 + 8,
	.hsync_end = 1440 + 8 + 12,
	.htotal = 1440 + 8 + 12 + 8,
	.vdisplay = 3200,
	.vsync_start = 3200 + 16,
	.vsync_end = 3200 + 16 + 14,
	.vtotal = 3200 + 16 + 14 + 6,
	.width_mm = 70,
	.height_mm = 155,
	.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
};

static int vermeer_n11_get_modes(struct drm_panel *panel,
				 struct drm_connector *connector)
{
	return drm_connector_helper_get_modes_fixed(connector,
						    &vermeer_n11_mode_120hz);
}

static const struct drm_panel_funcs vermeer_n11_funcs = {
	.prepare = vermeer_n11_prepare,
	.enable = vermeer_n11_enable,
	.disable = vermeer_n11_disable,
	.unprepare = vermeer_n11_unprepare,
	.get_modes = vermeer_n11_get_modes,
};

static int vermeer_n11_bl_update_status(struct backlight_device *bl)
{
	struct vermeer_n11 *ctx = bl_get_data(bl);
	u16 brightness = backlight_get_brightness(bl);
	int ret;

	if (!READ_ONCE(ctx->prepared))
		return 0;

	if (brightness && !READ_ONCE(ctx->initial_bl_ready))
		return 0;
	ret = vermeer_n11_send_bl(ctx, brightness);

	if (!ctx->bl_logged) {
		ctx->bl_logged = true;
		if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
			dev_info(&ctx->dsi->dev, "K70DISP: N11 first backlight level=%u rc=%d\n",
				 brightness, ret);
		vermeer_ice_note("n11_bl(v=%u,rc=%d); ", brightness, ret);
	}
	return ret;
}

static const struct backlight_ops vermeer_n11_bl_ops = {
	.update_status = vermeer_n11_bl_update_status,
};

static ssize_t boled_state_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct backlight_device *bl = to_backlight_device(dev);
	struct vermeer_n11 *ctx = bl_get_data(bl);
	unsigned long flags;
	u32 pwr, dbv, r, g, b;
	bool prepared = READ_ONCE(ctx->prepared);
	u32 hw_bl = prepared ? backlight_get_brightness(bl) : 0;

	spin_lock_irqsave(&ctx->boled_lock, flags);
	pwr = ctx->boled_power;
	dbv = ctx->boled_bl_dbv;
	r = ctx->boled_r;
	g = ctx->boled_g;
	b = ctx->boled_b;
	spin_unlock_irqrestore(&ctx->boled_lock, flags);

	return sysfs_emit(buf, "%u %u %u %u %u %u %u\n",
			  prepared ? 1U : 0U, hw_bl, pwr, dbv, r, g, b);
}

static ssize_t boled_state_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct backlight_device *bl = to_backlight_device(dev);
	struct vermeer_n11 *ctx = bl_get_data(bl);
	unsigned long flags;
	u32 pwr = 0, dbv = 0, r = 0, g = 0, b = 0;

	if (sscanf(buf, "%u %u %u %u %u", &pwr, &dbv, &r, &g, &b) != 5)
		return -EINVAL;

	if (r > 1000) r = 1000;
	if (g > 1000) g = 1000;
	if (b > 1000) b = 1000;

	spin_lock_irqsave(&ctx->boled_lock, flags);
	ctx->boled_power = pwr ? 1U : 0U;
	ctx->boled_bl_dbv = dbv;
	ctx->boled_r = r;
	ctx->boled_g = g;
	ctx->boled_b = b;
	spin_unlock_irqrestore(&ctx->boled_lock, flags);

	return count;
}
static DEVICE_ATTR_RW(boled_state);

static void vermeer_n11_parse_cmdline_wp(struct vermeer_n11 *ctx)
{
	const char *keys[] = { "msm_drm.oled_wp=", "oled_wp=" };
	const char *p, *end;
	size_t len;
	int i;

	if (!saved_command_line)
		return;

	for (i = 0; i < ARRAY_SIZE(keys); i++) {
		p = strstr(saved_command_line, keys[i]);
		if (!p)
			continue;
		p += strlen(keys[i]);
		end = p;
		while (*end && *end != ' ' && *end != '\t' && *end != '\n')
			end++;
		len = min_t(size_t, end - p, sizeof(ctx->wp_info_str) - 1);
		if (len > 0) {
			memcpy(ctx->wp_info_str, p, len);
			ctx->wp_info_str[len] = '\0';
			pr_emerg("K70DISP: wp_info from cmdline (%s) = '%s'\n",
				 keys[i], ctx->wp_info_str);
			return;
		}
	}
	pr_emerg("K70DISP: msm_drm.oled_wp not found in cmdline\n");
}

static ssize_t wp_info_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	u8 raw[8] = { 0 };
	int ret = 0, i, pos = 0;

	if (!ctx->wp_info_str[0] && ctx->dsi) {
		unsigned long saved_flags;

		mutex_lock(&ctx->dsi_lock);
		if (!ctx->dsi_active) {
			mutex_unlock(&ctx->dsi_lock);
			return sysfs_emit(buf, "0000000000000000\n");
		}
		saved_flags = ctx->dsi->mode_flags;
		ctx->dsi->mode_flags |= MIPI_DSI_MODE_LPM;
		ret = mipi_dsi_dcs_read(ctx->dsi, 0xA3, raw, sizeof(raw));
		ctx->dsi->mode_flags = saved_flags;
		mutex_unlock(&ctx->dsi_lock);

		if (ret > 0) {
			int n = min_t(int, ret, sizeof(raw));

			for (i = 0; i < n && pos + 2 < sizeof(ctx->wp_info_str); i++)
				pos += scnprintf(ctx->wp_info_str + pos,
						 sizeof(ctx->wp_info_str) - pos,
						 "%02x", raw[i]);
			pr_emerg("K70DISP: wp_info from DCS 0xA3 (n=%d) = '%s'\n",
				 n, ctx->wp_info_str);
		} else {
			pr_emerg("K70DISP: wp_info DCS 0xA3 read failed rc=%d\n", ret);
		}
	}

	return sysfs_emit(buf, "%s\n",
			  ctx->wp_info_str[0] ? ctx->wp_info_str : "0000000000000000");
}
static DEVICE_ATTR_RO(wp_info);

static ssize_t panel_info_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "panel_name=dsi_n11_42_02_0a_dsc_cmd\n");
}
static DEVICE_ATTR_RO(panel_info);

static ssize_t flatmode_check_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "1\n");
}
static DEVICE_ATTR_RO(flatmode_check);

static ssize_t brightness_clone_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	u32 bl = READ_ONCE(ctx->last_bl);
	u32 clone;

	/* Scale the two ranges separately to preserve the stock N11 thresholds. */
	clone = (bl & 2048U) * 4 + DIV_ROUND_CLOSEST((bl & 2047U) * 8191U, 2047U);
	return sysfs_emit(buf, "%u\n", clone);
}
static DEVICE_ATTR_RO(brightness_clone);

static ssize_t disp_param_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);

	return sysfs_emit(buf, "lhbm=%d mode=%u bl=%u rate=%u em32=%d gamma_pend=%d\n",
			  ctx->lhbm_on ? 1 : 0, ctx->lhbm_mode, ctx->last_bl,
			  READ_ONCE(ctx->refresh_rate),
			  ctx->em_32pulse ? 1 : 0,
			  ctx->gamma_update_pending ? 1 : 0);
}

static ssize_t disp_param_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	unsigned int hz = 0;
	int ret;

	if (sscanf(buf, "refresh=%u", &hz) != 1 && sscanf(buf, "%u", &hz) != 1)
		return count;
	if (hz != 60 && hz != 90 && hz != 120)
		return count;

	mutex_lock(&ctx->dsi_lock);
	WRITE_ONCE(ctx->refresh_rate, hz);
	if (ctx->dsi_active && (ctx->lp.applied || ctx->lhbm_on || ctx->lp.fod_normal)) {
		ctx->rate_pending = true;
	} else if (ctx->dsi_active) {
		ret = vermeer_n11_apply_refresh_rate(ctx);
		if (ret)
			dev_warn(dev, "Cannot switch to %u Hz: %d\n", hz, ret);
	} else {
		/* Keep DPU tearcheck in sync even when the panel is off; the
		 * encoder is disabled so this only updates the saved rate.
		 */
		vermeer_panel_set_rate(hz);
	}
	mutex_unlock(&ctx->dsi_lock);
	return count;
}
static DEVICE_ATTR_RW(disp_param);

static ssize_t doze_brightness_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(ctx->lp.requested));
}

static ssize_t doze_brightness_store(struct device *dev,
				     struct device_attribute *attr,
				     const char *buf, size_t count)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	u32 session, value;
	char extra;
	int ret;

	if (sscanf(buf, "ambient %u %u %c", &session, &value, &extra) == 2) {
		mutex_lock(&ctx->dsi_lock);
		ret = n11_ambient_locked(ctx, session, value);
		mutex_unlock(&ctx->dsi_lock);
		return ret ? ret : count;
	}
	ret = kstrtou32(buf, 0, &value);
	if (!ret)
		ret = n11_request(dev_get_drvdata(dev), N11_BRIGHTNESS, value, false);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(doze_brightness);

static ssize_t doze_state_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	ssize_t len;

	mutex_lock(&ctx->dsi_lock);
	len = sysfs_emit(buf,
			 "active=%u requested=%u applied=%u fod_normal=%u lhbm=%u "
			 "power=%u changes=%u errors=%u session=%u ambient=%u "
			 "aod_dbv=%u aod_peak_dbv=%u\n",
			 ctx->dsi_active, ctx->lp.requested, ctx->lp.applied,
			 ctx->lp.fod_normal, ctx->lhbm_on, ctx->power_events,
			 ctx->doze_changes, ctx->doze_errors, ctx->aod_session,
			 ctx->lp.ambient, ctx->lp.applied_dbv, ctx->aod_peak_dbv);
	mutex_unlock(&ctx->dsi_lock);
	return len;
}
static DEVICE_ATTR_RO(doze_state);

static ssize_t rail_state_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);
	ssize_t len;

	mutex_lock(&ctx->dsi_lock);
	len = sysfs_emit(buf,
			 "held=%u deferred=%u reused=%u fallbacks=%u reset_overlap_us=%u prepare_us=%u\n",
			 ctx->rails_held, ctx->deferred_off, ctx->reused_rails,
			 ctx->reuse_fallbacks, ctx->reset_overlap_us, ctx->prepare_us);
	mutex_unlock(&ctx->dsi_lock);
	return len;
}
static DEVICE_ATTR_RO(rail_state);

static struct attribute *mi_dsi0_attrs[] = {
	&dev_attr_rail_state.attr,
	&dev_attr_doze_brightness.attr,
	&dev_attr_doze_state.attr,
	&dev_attr_wp_info.attr,
	&dev_attr_panel_info.attr,
	&dev_attr_flatmode_check.attr,
	&dev_attr_brightness_clone.attr,
	&dev_attr_disp_param.attr,
	NULL,
};
ATTRIBUTE_GROUPS(mi_dsi0);

static int mi_disp_open(struct inode *inode, struct file *filp)
{
	struct vermeer_n11 *ctx = container_of(inode->i_cdev,
					       struct vermeer_n11, mi_cdev);
	struct mi_disp_client *cli;
	unsigned long flags;

	cli = kzalloc(sizeof(*cli), GFP_KERNEL);
	if (!cli)
		return -ENOMEM;

	cli->ctx = ctx;
	spin_lock_init(&cli->lock);
	init_waitqueue_head(&cli->wq);
	INIT_LIST_HEAD(&cli->node);

	spin_lock_irqsave(&ctx->clients_lock, flags);
	list_add_tail(&cli->node, &ctx->clients);
	spin_unlock_irqrestore(&ctx->clients_lock, flags);

	filp->private_data = cli;
	return 0;
}

static int mi_disp_release(struct inode *inode, struct file *filp)
{
	struct mi_disp_client *cli = filp->private_data;
	unsigned long flags;

	if (!cli)
		return 0;

	spin_lock_irqsave(&cli->ctx->clients_lock, flags);
	list_del(&cli->node);
	spin_unlock_irqrestore(&cli->ctx->clients_lock, flags);
	kfree(cli);
	return 0;
}

static __poll_t mi_disp_poll(struct file *filp, struct poll_table_struct *wait)
{
	struct mi_disp_client *cli = filp->private_data;
	unsigned long flags;
	__poll_t mask = 0;

	poll_wait(filp, &cli->wq, wait);
	spin_lock_irqsave(&cli->lock, flags);
	if (cli->head != cli->tail)
		mask |= EPOLLIN | EPOLLRDNORM;
	spin_unlock_irqrestore(&cli->lock, flags);
	return mask;
}

static ssize_t mi_disp_read(struct file *filp, char __user *buf,
			    size_t count, loff_t *ppos)
{
	struct mi_disp_client *cli = filp->private_data;
	struct mi_disp_event_resp ev;
	unsigned long flags;
	ssize_t copied = 0;
	int ret;

	if (count < sizeof(ev))
		return -EINVAL;

	while (1) {
		spin_lock_irqsave(&cli->lock, flags);
		if (cli->head != cli->tail) {
			ev = cli->queue[cli->tail];
			cli->tail = (cli->tail + 1) % MI_DISP_CLIENT_QSIZE;
			spin_unlock_irqrestore(&cli->lock, flags);

			if (copy_to_user(buf + copied, &ev, sizeof(ev)))
				return copied ? copied : -EFAULT;
			copied += sizeof(ev);
			if (count - copied < sizeof(ev))
				break;
			/* Return as soon as we drained queued events */
			spin_lock_irqsave(&cli->lock, flags);
			if (cli->head == cli->tail) {
				spin_unlock_irqrestore(&cli->lock, flags);
				break;
			}
			spin_unlock_irqrestore(&cli->lock, flags);
			continue;
		}
		spin_unlock_irqrestore(&cli->lock, flags);

		if (copied > 0)
			break;
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(cli->wq,
					       READ_ONCE(cli->head) != READ_ONCE(cli->tail));
		if (ret)
			return ret;
	}

	return copied;
}

/* Raw DISP_FEATURE_LOCAL_HBM uses different values from ioctl 14. */
static int n11_local_hbm(struct vermeer_n11 *ctx, u32 mode, enum n11_doze to_lp)
{
	int ret;

	mutex_lock(&ctx->dsi_lock);
	if (to_lp) {
		if (!ctx->lhbm_on) {
			mutex_unlock(&ctx->dsi_lock);
			return -EINVAL;
		}
		ctx->lp.requested = to_lp;
		ctx->lp.fod_normal = false;
	}
	ret = vermeer_n11_send_lhbm_locked(ctx, mode, to_lp != N11_NORMAL);
	if (!ret && ctx->dsi_active && !ctx->lhbm_on && !ctx->lp.applied &&
	    !ctx->lp.fod_normal && ctx->rate_pending) {
		ret = vermeer_n11_apply_refresh_rate(ctx);
		ctx->rate_pending = ret != 0;
	}
	mutex_unlock(&ctx->dsi_lock);
	return ret;
}

static int n11_lhbm_feature(struct vermeer_n11 *ctx, s32 value)
{
	switch (value) {
	case 0: /* OFF_TO_NORMAL */
	case 11: /* OFF_TO_NORMAL_BACKLIGHT_RESTORE */
		return n11_local_hbm(ctx, MI_LHBM_OFF_AUTH_STOP, N11_NORMAL);
	case 1: /* NORMAL_WHITE_1000NIT */
	case 6: /* HLPM_WHITE_1000NIT */
		return n11_local_hbm(ctx, MI_LHBM_ON_WHITE_1000NIT, N11_NORMAL);
	case 4: /* NORMAL_WHITE_110NIT */
	case 7: /* HLPM_WHITE_110NIT */
		return n11_local_hbm(ctx, MI_LHBM_ON_WHITE_110NIT, N11_NORMAL);
	case 5:
		return n11_local_hbm(ctx, MI_LHBM_ON_GREEN_500NIT, N11_NORMAL);
	case 8:
		return n11_local_hbm(ctx, MI_LHBM_OFF_FINGER_UP, N11_DOZE_HBM);
	case 9:
		return n11_local_hbm(ctx, MI_LHBM_OFF_FINGER_UP, N11_DOZE_LBM);
	case 10:
		return n11_local_hbm(ctx, MI_LHBM_OFF_FINGER_UP, N11_NORMAL);
	default:
		return -EINVAL;
	}
}

static long mi_disp_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct mi_disp_client *cli = filp->private_data;
	struct vermeer_n11 *ctx = cli->ctx;
	unsigned int nr = _IOC_NR(cmd);
	unsigned long flags;

	if (_IOC_TYPE(cmd) != 'D')
		return -ENOTTY;

	switch (nr) {
	case 0: { /* GET_VERSION */
		struct mi_disp_common_req req = { .flag = 0, .disp_id = 0, .value = 1 };

		if (_IOC_SIZE(cmd) >= sizeof(req) &&
		    copy_to_user((void __user *)arg, &req, sizeof(req)))
			return -EFAULT;
		return 0;
	}
	case 1: /* SET_FEATURE */
	case 13: { /* OS4 DFMessageThread power notification */
		struct mi_disp_feature_req req;

		if (cmd != _IOWR('D', nr, struct mi_disp_feature_req))
			return 0;
		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (req.disp_id)
			return 0;
		if (nr == 13) {
			/*
			 * The older manufacturer-info ABI uses the same number.
			 * Only accept a scalar power notification with no buffers.
			 */
			if (req.flag || req.feature_id || req.tx_len || req.rx_len ||
			    req.tx_ptr || req.rx_ptr || (u32)req.feature_val > N11_LP2)
				return 0;
			return n11_request(ctx, N11_POWER, req.feature_val, false);
		}
		if (req.feature_id == 3)
			return n11_request(ctx, N11_BRIGHTNESS, req.feature_val, req.flag & 1);
		if (req.feature_id == 9)
			return n11_lhbm_feature(ctx, req.feature_val);
		if (req.feature_id == 16)
			return n11_request(ctx, N11_FOD_NORMAL, req.feature_val, req.flag & 1);
		return 0;
	}
	case 2: { /* SET_DOZE_BRIGHTNESS */
		struct mi_disp_common_req req;

		if (cmd != _IOW('D', 2, struct mi_disp_common_req))
			return -EINVAL;
		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (req.disp_id || req.flag > 1)
			return -EINVAL;
		return n11_request(ctx, N11_BRIGHTNESS, req.value, req.flag);
	}
	case 9: /* WRITE_DSI_CMD */
	case 10: /* READ_DSI_CMD */
	case 12: /* SET_COUNT_INFO */
		return 0;
	case 3: { /* GET_DOZE_BRIGHTNESS */
		struct mi_disp_common_req req = { .value = READ_ONCE(ctx->lp.requested) };

		if (cmd != _IOR('D', 3, struct mi_disp_common_req))
			return -EINVAL;

		if (copy_to_user((void __user *)arg, &req, min_t(size_t, _IOC_SIZE(cmd), sizeof(req))))
			return -EFAULT;
		return 0;
	}
	case 6: { /* GET_FPS */
		struct mi_disp_common_req req = { .flag = 0, .disp_id = 0,
			.value = READ_ONCE(ctx->refresh_rate) };

		if (copy_to_user((void __user *)arg, &req, min_t(size_t, _IOC_SIZE(cmd), sizeof(req))))
			return -EFAULT;
		return 0;
	}
	case 7: { /* MI_DISP_IOCTL_REGISTER_EVENT (0x400c4407) */
		struct mi_disp_event_req req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (req.type < BITS_PER_LONG) {
			spin_lock_irqsave(&cli->lock, flags);
			set_bit(req.type, &cli->event_mask);
			if (req.disp_id == 0 && req.type == MI_DISP_EVENT_51_BRIGHTNESS) {
				u16 bl = ctx->last_bl ? ctx->last_bl : 2048;

				mi_disp_client_push_locked(cli, 0,
							   MI_DISP_EVENT_51_BRIGHTNESS,
							   (s32)bl);
				wake_up_interruptible(&cli->wq);
			}
			spin_unlock_irqrestore(&cli->lock, flags);
		}
		pr_emerg("K70DISP: register_event disp=%d type=%u\n", req.disp_id, req.type);
		return 0;
	}
	case 8: { /* MI_DISP_IOCTL_DEREGISTER_EVENT (0x400c4408) */
		struct mi_disp_event_req req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (req.type < BITS_PER_LONG) {
			spin_lock_irqsave(&cli->lock, flags);
			clear_bit(req.type, &cli->event_mask);
			spin_unlock_irqrestore(&cli->lock, flags);
		}
		return 0;
	}
	case 11: { /* GET_BRIGHTNESS */
		struct mi_disp_common_req req = {
			.flag = 0,
			.disp_id = 0,
			.value = ctx->last_bl ? ctx->last_bl : 2048,
		};

		if (copy_to_user((void __user *)arg, &req, min_t(size_t, _IOC_SIZE(cmd), sizeof(req))))
			return -EFAULT;
		return 0;
	}
	case 14: { /* MI_DISP_IOCTL_SET_LOCAL_HBM (0x400c440e) */
		struct mi_disp_local_hbm_req req;
		int ret;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (req.disp_id != 0)
			return 0;

		mutex_lock(&ctx->dsi_lock);
		ret = n11_fod_locked(ctx, req.local_hbm_value);
		mutex_unlock(&ctx->dsi_lock);
		return ret;
	}
	default:
		return 0;
	}
}

static const struct file_operations mi_disp_fops = {
	.owner = THIS_MODULE,
	.open = mi_disp_open,
	.release = mi_disp_release,
	.poll = mi_disp_poll,
	.read = mi_disp_read,
	.unlocked_ioctl = mi_disp_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static int vermeer_n11_mi_disp_init(struct vermeer_n11 *ctx)
{
	int ret;

	ret = alloc_chrdev_region(&ctx->mi_devt, 0, 1, "disp_feature");
	if (ret)
		return ret;

	cdev_init(&ctx->mi_cdev, &mi_disp_fops);
	ctx->mi_cdev.owner = THIS_MODULE;
	ret = cdev_add(&ctx->mi_cdev, ctx->mi_devt, 1);
	if (ret)
		goto err_unreg;

	ctx->mi_class = class_create("mi_display");
	if (IS_ERR(ctx->mi_class)) {
		ret = PTR_ERR(ctx->mi_class);
		goto err_cdev;
	}

	ctx->mi_feat_dev = device_create(ctx->mi_class, NULL, ctx->mi_devt,
					 ctx, "disp_feature");
	if (IS_ERR(ctx->mi_feat_dev)) {
		ret = PTR_ERR(ctx->mi_feat_dev);
		goto err_class;
	}

	/* Parent = mi_feat_dev so sysfs path matches SELinux rule:
	 * /sys/devices/virtual/mi_display/disp_feature/disp-DSI-0/...
	 */
	ctx->mi_dsi0_dev = device_create_with_groups(ctx->mi_class,
						     ctx->mi_feat_dev,
						     MKDEV(0, 0), ctx,
						     mi_dsi0_groups,
						     "disp-DSI-0");
	if (IS_ERR(ctx->mi_dsi0_dev)) {
		ret = PTR_ERR(ctx->mi_dsi0_dev);
		ctx->mi_dsi0_dev = NULL;
		pr_emerg("K70DISP: disp-DSI-0 sysfs create failed rc=%d\n", ret);
	}

	pr_emerg("K70DISP: mi_display disp_feature + disp-DSI-0 registered\n");
	return 0;

err_class:
	class_destroy(ctx->mi_class);
	ctx->mi_class = NULL;
err_cdev:
	cdev_del(&ctx->mi_cdev);
err_unreg:
	unregister_chrdev_region(ctx->mi_devt, 1);
	ctx->mi_devt = 0;
	return ret;
}

static void vermeer_n11_mi_disp_exit(struct vermeer_n11 *ctx)
{
	struct device *panel;

	mutex_lock(&ctx->dsi_lock);
	panel = ctx->mi_dsi0_dev;
	ctx->mi_dsi0_dev = NULL;
	mutex_unlock(&ctx->dsi_lock);
	if (panel)
		device_unregister(panel);
	if (ctx->mi_feat_dev)
		device_destroy(ctx->mi_class, ctx->mi_devt);
	if (ctx->mi_class)
		class_destroy(ctx->mi_class);
	if (ctx->mi_devt) {
		cdev_del(&ctx->mi_cdev);
		unregister_chrdev_region(ctx->mi_devt, 1);
	}
}

static struct backlight_device *
vermeer_n11_create_backlight(struct vermeer_n11 *ctx)
{
	struct device *dev = &ctx->dsi->dev;
	struct path path;
	struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 2048,
		.max_brightness = 4095,
	};

	/* Panel probe precedes late init. Match Skyward's init.recovery.qcom.rc
	 * level from the first frame, before userspace takes over brightness.
	 */
	if (!kern_path("/skyward/device.toml", LOOKUP_NO_SYMLINKS, &path)) {
		if (S_ISREG(d_inode(path.dentry)->i_mode))
			props.brightness = 200;
		path_put(&path);
	}
	ctx->last_bl = props.brightness;
	return devm_backlight_device_register(dev, dev_name(dev), dev, ctx,
					      &vermeer_n11_bl_ops, &props);
}

static int vermeer_n11_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct vermeer_n11 *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct vermeer_n11, panel,
				   &vermeer_n11_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	ctx->vddio = devm_regulator_get(dev, "vddio");
	if (IS_ERR(ctx->vddio))
		return dev_err_probe(dev, PTR_ERR(ctx->vddio), "Failed to get vddio\n");

	ctx->vddd_gpio = devm_regulator_get(dev, "vddd-gpio");
	if (IS_ERR(ctx->vddd_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->vddd_gpio), "Failed to get vddd-gpio\n");

	ctx->vddd_l11b = devm_regulator_get(dev, "vddd-l11b");
	if (IS_ERR(ctx->vddd_l11b))
		return dev_err_probe(dev, PTR_ERR(ctx->vddd_l11b), "Failed to get vddd-l11b\n");

	ctx->vci = devm_regulator_get(dev, "vci");
	if (IS_ERR(ctx->vci))
		return dev_err_probe(dev, PTR_ERR(ctx->vci), "Failed to get vci\n");

	/*
	 * Match unprepare() on the first modeset. GPIO 133 is active low:
	 * assert reset while the host takes over from ABL and the supplies
	 * settle. Only vermeer_n11_reset() should release it after power-on.
	 */
	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ctx->dsi = dsi;
	ctx->refresh_rate = 120;
	ctx->timing_switch_hz = 120;
	mutex_init(&ctx->dsi_lock);
	spin_lock_init(&ctx->boled_lock);
	spin_lock_init(&ctx->clients_lock);
	INIT_LIST_HEAD(&ctx->clients);
	INIT_DELAYED_WORK(&ctx->rail_off_work, n11_rail_off_work);
	INIT_WORK(&ctx->doze_work, n11_doze_work);
	INIT_DELAYED_WORK(&ctx->fod_ready_work, n11_fod_ready);
	INIT_DELAYED_WORK(&ctx->bl_work, vermeer_n11_bl_work_fn);
	INIT_DELAYED_WORK(&ctx->gamma_work, vermeer_n11_gamma_work_fn);
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS;

	ctx->panel.prepare_prev_first = true;
	ctx->panel.backlight = vermeer_n11_create_backlight(ctx);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to create backlight\n");
	device_create_file(&ctx->panel.backlight->dev, &dev_attr_boled_state);

	drm_panel_add(&ctx->panel);

	/* Verified from stock DTBO entry 53 + stock msm_drm.ko N11 quirk. */
	dsi->dsc = &ctx->dsc;
	dsi->dsc_slices_per_packet = 2;
	ctx->dsc.dsc_version_major = 1;
	ctx->dsc.dsc_version_minor = 2;
	ctx->dsc.slice_height = 32;
	ctx->dsc.slice_width = 720;
	ctx->dsc.slice_count = 1440 / ctx->dsc.slice_width;
	ctx->dsc.bits_per_component = 10;
	ctx->dsc.bits_per_pixel = 8 << 4;
	ctx->dsc.block_pred_enable = true;
	ctx->dsc.first_line_bpg_offset = 13;

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		vermeer_ice_note("n11_attach(rc=%d); ", ret);
		return dev_err_probe(dev, ret, "Failed to attach to DSI host\n");
	}

	vermeer_n11_parse_cmdline_wp(ctx);
	vermeer_n11_mi_disp_init(ctx);
	vermeer_ice_note("n11_probe(rc=0); ");
	return 0;
}

static void n11_quiesce(struct vermeer_n11 *ctx)
{
	mutex_lock(&ctx->dsi_lock);
	ctx->quiescing = true;
	mutex_unlock(&ctx->dsi_lock);
	/* The worker also takes dsi_lock. Do not wait for it under the lock. */
	flush_delayed_work(&ctx->rail_off_work);
}

static int n11_suspend(struct device *dev)
{
	n11_quiesce(dev_get_drvdata(dev));
	return 0;
}

static int n11_resume(struct device *dev)
{
	struct vermeer_n11 *ctx = dev_get_drvdata(dev);

	mutex_lock(&ctx->dsi_lock);
	ctx->quiescing = false;
	mutex_unlock(&ctx->dsi_lock);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(n11_pm_ops, n11_suspend, n11_resume);

static void n11_shutdown(struct mipi_dsi_device *dsi)
{
	n11_quiesce(mipi_dsi_get_drvdata(dsi));
}

static void vermeer_n11_remove(struct mipi_dsi_device *dsi)
{
	struct vermeer_n11 *ctx = mipi_dsi_get_drvdata(dsi);

	n11_quiesce(ctx);
	vermeer_n11_mi_disp_exit(ctx);
	cancel_work_sync(&ctx->doze_work);
	cancel_delayed_work_sync(&ctx->fod_ready_work);
	if (ctx->panel.backlight)
		device_remove_file(&ctx->panel.backlight->dev, &dev_attr_boled_state);
	cancel_delayed_work_sync(&ctx->bl_work);
	cancel_delayed_work_sync(&ctx->gamma_work);
	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id vermeer_n11_of_match[] = {
	{ .compatible = "xiaomi,vermeer-n11-42-02-0a" },
	{}
};
MODULE_DEVICE_TABLE(of, vermeer_n11_of_match);

static struct mipi_dsi_driver vermeer_n11_driver = {
	.probe = vermeer_n11_probe,
	.remove = vermeer_n11_remove,
	.shutdown = n11_shutdown,
	.driver = {
		.name = "panel-xiaomi-vermeer-n11",
		.pm = pm_sleep_ptr(&n11_pm_ops),
		.of_match_table = vermeer_n11_of_match,
	},
};
module_mipi_dsi_driver(vermeer_n11_driver);

MODULE_DESCRIPTION("Xiaomi Redmi K70 (vermeer) N11 Novatek DSC panel driver");
MODULE_LICENSE("GPL");
