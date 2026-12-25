/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * N11 42 02 0a, OS4.0.2.0.XNKCNXM DTBO 53/54, timings 0/1/2.
 * See MiCode/vendor_opensource_display-drivers c696b2815024,
 * mi_dsi_panel_set_doze_brightness(), mi_dsi_panel_set_nolp_locked()
 * and mi_dsi_panel_aod_to_normal_optimize_locked().
 */
#ifndef __PANEL_XIAOMI_VERMEER_N11_DOZE_H__
#define __PANEL_XIAOMI_VERMEER_N11_DOZE_H__

struct vermeer_n11;
struct n11_packet;

static int n11_tx(struct vermeer_n11 *ctx, const struct n11_packet *seq,
		  size_t count, bool lp);

enum n11_doze {
	N11_NORMAL,
	N11_DOZE_HBM,
	N11_DOZE_LBM,
	N11_DOZE_COVERED, /* Internal only: exit AOD/Idle and send Display Off. */
};

/* OS4 DFMessageThread values, distinct from Android PowerMode. */
enum n11_power {
	N11_OFF,
	N11_ON,
	N11_LP1,
	N11_LP2,
};

#define N11_AOD_MIN 0x155
#define N11_AOD_MAX 0xfff

struct n11_low_power {
	enum n11_doze requested;
	enum n11_doze applied;
	u16 ambient; /* Legacy 0..3 or a visible AOD DBV. */
	u16 applied_dbv;
	bool fod_normal;
	bool retry;
	bool restore;
	bool blanking;
};

static inline enum n11_doze n11_target(const struct n11_low_power *lp)
{
	if (lp->fod_normal || !lp->requested)
		return N11_NORMAL;
	/* FOD and NOLP have just two calibrated profiles. */
	if (lp->ambient >= N11_AOD_MIN)
		return lp->ambient >= (N11_AOD_MIN + N11_AOD_MAX) / 2 ?
			N11_DOZE_HBM : N11_DOZE_LBM;
	return lp->ambient ?: lp->requested;
}

static inline u16 n11_target_dbv(const struct n11_low_power *lp)
{
	enum n11_doze target = n11_target(lp);

	if (!target || target == N11_DOZE_COVERED)
		return 0;
	if (lp->ambient >= N11_AOD_MIN)
		return lp->ambient;
	return target == N11_DOZE_HBM ? N11_AOD_MAX : N11_AOD_MIN;
}

static inline void n11_power_request(struct n11_low_power *lp, enum n11_power mode)
{
	lp->blanking = mode == N11_OFF;
	if (mode == N11_LP2)
		lp->fod_normal = false;
	if (mode == N11_ON || mode == N11_OFF) {
		lp->requested = N11_NORMAL;
		lp->fod_normal = false;
	} else if (!lp->requested) {
		/* DFPower can arrive before the explicit doze brightness. */
		lp->requested = N11_DOZE_LBM;
	}
}

static inline u8 n11_doze_dbv(enum n11_doze level)
{
	return level == N11_DOZE_HBM ? 0xfc : 0x19;
}

struct n11_packet {
	u8 type;
	u8 len;
	u8 data[8];
};

#define N11_PKT(dt, ...) { (dt), sizeof((u8[]){ __VA_ARGS__ }), { __VA_ARGS__ } }
#define N11_PAGE(n) N11_PKT(0x39, 0xf0, 0x55, 0xaa, 0x52, 0x08, (n))

/* The seven-byte 0x51 uses the AOD register, not the normal DBV. */
static inline int n11_enter_doze(struct vermeer_n11 *ctx, u16 dbv,
				 bool from_lhbm)
{
	static const struct n11_packet enter[] = {
		N11_PAGE(2), N11_PKT(0x15, 0xcc, 0x00),
		N11_PAGE(0), N11_PKT(0x39, 0x6f, 0x01), N11_PKT(0x39, 0xbe, 0x41),
	};
	static const struct n11_packet finger_up[] = {
		N11_PAGE(2), N11_PKT(0x15, 0xcc, 0x00),
		N11_PKT(0x39, 0x51, 0x07, 0xff), N11_PKT(0x39, 0x86, 0x00),
		N11_PKT(0x39, 0x87, 0x20), N11_PAGE(0), N11_PKT(0x15, 0x6f, 0x11),
		N11_PKT(0x39, 0xb2, 0x0f, 0x2f, 0x4f, 0x0b, 0x03, 0x00, 0x00),
	};
	const struct n11_packet brightness[] = {
		N11_PKT(0x39, 0x51, 0, 0, 0, 0, dbv >> 8, dbv & 0xff),
		N11_PKT(0x39, 0x39, 0x00), N11_PKT(0x39, 0x65, 0x01),
	};
	int ret;

	if (from_lhbm)
		ret = n11_tx(ctx, finger_up, ARRAY_SIZE(finger_up), false);
	else
		ret = n11_tx(ctx, enter, ARRAY_SIZE(enter), true);
	if (ret)
		return ret;
	return n11_tx(ctx, brightness, ARRAY_SIZE(brightness), !from_lhbm);
}

static inline int n11_exit_doze(struct vermeer_n11 *ctx, enum n11_doze level,
				bool for_fod)
{
	const struct n11_packet exit[] = {
		N11_PAGE(2), N11_PKT(0x15, 0xcc, 0x00),
		N11_PKT(0x39, 0x51, 0, n11_doze_dbv(level)),
		N11_PKT(0x15, 0x65, 0), N11_PKT(0x15, 0x38, 0),
	};
	static const struct n11_packet em[] = {
		N11_PAGE(0), N11_PKT(0x15, 0x6f, 0x11),
		N11_PKT(0x39, 0xb2, 0x1f, 0x3f, 0x5f, 0x17, 0x03, 0, 0),
	};
	static const struct n11_packet normal[] = {
		N11_PAGE(0), N11_PKT(0x39, 0x6f, 0x01), N11_PKT(0x39, 0xbe, 0x45),
	};
	int ret;

	ret = n11_tx(ctx, exit, ARRAY_SIZE(exit), true);
	if (!ret && !for_fod)
		ret = n11_tx(ctx, em, ARRAY_SIZE(em), true);
	if (ret)
		return ret;
	return n11_tx(ctx, normal, ARRAY_SIZE(normal), true);
}

/*
 * Exit AOD/Idle with normal DBV=0 before blanking, then send stock DTBO 53/54
 * Display Off (LP 0x39 0x28 0x00 + 20 ms). Leaving 0x39/0x65 active and sending
 * 0x05 0x28 immediately after n11_enter_doze(0) only dims N11.
 */
static inline int n11_cover_off(struct vermeer_n11 *ctx)
{
	static const struct n11_packet exit_aod[] = {
		N11_PAGE(2), N11_PKT(0x15, 0xcc, 0x00),
		N11_PKT(0x39, 0x51, 0x00, 0x00),
		N11_PKT(0x15, 0x65, 0x00), N11_PKT(0x15, 0x38, 0x00),
		N11_PAGE(0), N11_PKT(0x15, 0x6f, 0x11),
		N11_PKT(0x39, 0xb2, 0x1f, 0x3f, 0x5f, 0x17, 0x03, 0x00, 0x00),
		N11_PAGE(0), N11_PKT(0x39, 0x6f, 0x01), N11_PKT(0x39, 0xbe, 0x45),
	};
	static const struct n11_packet disp_off[] = {
		N11_PKT(0x39, 0x28, 0x00),
	};
	int ret;

	ret = n11_tx(ctx, exit_aod, ARRAY_SIZE(exit_aod), true);
	if (ret)
		return ret;
	msleep(20);
	ret = n11_tx(ctx, disp_off, ARRAY_SIZE(disp_off), true);
	if (!ret)
		msleep(20);
	return ret;
}

static inline int n11_cover_on(struct vermeer_n11 *ctx)
{
	static const struct n11_packet disp_on[] = {
		N11_PKT(0x05, 0x29),
	};
	int ret;

	ret = n11_tx(ctx, disp_on, ARRAY_SIZE(disp_on), true);
	if (!ret)
		msleep(20);
	return ret;
}

/* HLPM white 110/1000 nit share the normal LHBM tail starting at page 7. */
static inline int n11_hlpm_prefix(struct vermeer_n11 *ctx, enum n11_doze level)
{
	const struct n11_packet hlpm[] = {
		N11_PAGE(2), N11_PKT(0x15, 0xcc, 0),
		N11_PKT(0x39, 0x51, 0, n11_doze_dbv(level)),
		N11_PAGE(1), N11_PKT(0x15, 0x65, 0), N11_PKT(0x15, 0x38, 0),
	};
	int ret;

	ret = n11_tx(ctx, hlpm, ARRAY_SIZE(hlpm), false);
	if (!ret)
		msleep(42);
	return ret;
}

#undef N11_PAGE
#undef N11_PKT
#endif
