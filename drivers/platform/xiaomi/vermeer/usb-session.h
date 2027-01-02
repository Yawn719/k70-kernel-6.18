/* SPDX-License-Identifier: GPL-2.0 */
#ifndef VERMEER_USB_SESSION_H
#define VERMEER_USB_SESSION_H

#include <linux/workqueue.h>

struct dwc3;
struct device;
struct clk_bulk_data;

struct vermeer_usb_session {
	struct dwc3 *dwc;
	bool (*configured)(struct dwc3 *dwc);
	struct wakeup_source *ws;
	struct delayed_work check;
	unsigned int irq;
};

#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_USB_DWC3_QCOM)
void vermeer_usb_order_clocks(struct clk_bulk_data *clks, int count);
bool vermeer_usb_veto(struct vermeer_usb_session *session);
int vermeer_usb_suspend(struct vermeer_usb_session *session, struct device *dev,
			 bool suspended, int irq);
int vermeer_usb_resume(struct vermeer_usb_session *session);
void vermeer_usb_init(struct vermeer_usb_session *session, struct device *dev,
		      struct dwc3 *dwc, bool (*configured)(struct dwc3 *dwc));
void vermeer_usb_stop(struct vermeer_usb_session *session);
#else
static inline void vermeer_usb_order_clocks(struct clk_bulk_data *clks, int count) {}
static inline bool vermeer_usb_veto(struct vermeer_usb_session *session) { return false; }
static inline int vermeer_usb_suspend(struct vermeer_usb_session *session, struct device *dev,
				      bool suspended, int irq) { return 0; }
static inline int vermeer_usb_resume(struct vermeer_usb_session *session) { return 0; }
static inline void vermeer_usb_init(struct vermeer_usb_session *session, struct device *dev,
				    struct dwc3 *dwc, bool (*configured)(struct dwc3 *dwc)) {}
static inline void vermeer_usb_stop(struct vermeer_usb_session *session) {}
#endif
#endif
