/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_VERMEER_DISPLAY_H
#define _LINUX_VERMEER_DISPLAY_H

#include <linux/types.h>

struct vermeer_dsi_link {
	unsigned long pixel_rate;
	u8 timing[14];
};

struct drm_device;
#if defined(CONFIG_XIAOMI_VERMEER) && defined(CONFIG_DRM_MSM) && \
	defined(CONFIG_DRM_MSM_KMS) && defined(CONFIG_DRM_CLIENT) && defined(CONFIG_FONT_8x16)
bool vermeer_boot_screen(struct drm_device *dev);
void vermeer_wait_first_frame(void);
#else
static inline void vermeer_wait_first_frame(void) { }
static inline bool vermeer_boot_screen(struct drm_device *dev) { return false; }
#endif

struct device;
struct dpu_encoder_phys;
struct workqueue_struct;

typedef void (*vermeer_tearcheck_fn)(struct dpu_encoder_phys *enc, u32 fps);

#ifdef CONFIG_XIAOMI_VERMEER
bool vermeer_dpu_ab30(struct device *dev);
bool vermeer_vm_bind_bookkeep(void);
struct workqueue_struct *vermeer_commit_wq(struct device *dev);
const struct vermeer_dsi_link *vermeer_dsi_link(struct device *panel);
bool vermeer_tearcheck_enable(struct dpu_encoder_phys *enc, struct device *dev,
			      vermeer_tearcheck_fn configure);
void vermeer_tearcheck_disable(struct dpu_encoder_phys *enc);
void vermeer_panel_set_rate(u32 fps);
#else
static inline bool vermeer_dpu_ab30(struct device *dev) { return false; }
static inline bool vermeer_vm_bind_bookkeep(void) { return false; }
static inline struct workqueue_struct *vermeer_commit_wq(struct device *dev)
{
	return NULL;
}
static inline const struct vermeer_dsi_link *vermeer_dsi_link(struct device *panel)
{
	return NULL;
}
static inline bool vermeer_tearcheck_enable(struct dpu_encoder_phys *enc,
					   struct device *dev,
					   vermeer_tearcheck_fn configure)
{
	return false;
}
static inline void vermeer_tearcheck_disable(struct dpu_encoder_phys *enc) { }
static inline void vermeer_panel_set_rate(u32 fps) { }
#endif
#endif
