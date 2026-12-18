// SPDX-License-Identifier: GPL-2.0-only
/* N11 changes its scan rate without changing the DSI link mode. */
#include <linux/export.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/vermeer_display.h>

/* Skyward uses the bootloader's panel name to locate the backlight limits. */
static char vermeer_panel_name[128];
static const struct kparam_string vermeer_panel_param = {
	.maxlen = sizeof(vermeer_panel_name),
	.string = vermeer_panel_name,
};
__module_param_call("msm_drm.", dsi_display0, &param_ops_string,
		    .str = &vermeer_panel_param, 0444, -1, 0);

static DEFINE_MUTEX(tearcheck_lock);
static struct dpu_encoder_phys *dsi0;
static struct device *dpu_dev;
static vermeer_tearcheck_fn update_tearcheck;
static u32 panel_fps;

/* Called on both encoder enable and runtime resume, with DPU clocks on. */
bool vermeer_tearcheck_enable(struct dpu_encoder_phys *enc, struct device *dev,
			      vermeer_tearcheck_fn configure)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return false;

	guard(mutex)(&tearcheck_lock);
	dsi0 = enc;
	dpu_dev = dev;
	update_tearcheck = configure;
	configure(enc, panel_fps);
	return true;
}
EXPORT_SYMBOL_GPL(vermeer_tearcheck_enable);

void vermeer_tearcheck_disable(struct dpu_encoder_phys *enc)
{
	guard(mutex)(&tearcheck_lock);
	if (dsi0 != enc)
		return;

	dsi0 = NULL;
	dpu_dev = NULL;
	update_tearcheck = NULL;
}
EXPORT_SYMBOL_GPL(vermeer_tearcheck_disable);

void vermeer_panel_set_rate(u32 fps)
{
	guard(mutex)(&tearcheck_lock);
	panel_fps = fps;
	/* Never wake the DPU under this lock. Resume reapplies the saved rate. */
	if (dsi0 && pm_runtime_get_if_active(dpu_dev) > 0) {
		update_tearcheck(dsi0, fps);
		pm_runtime_put(dpu_dev);
	}
}
EXPORT_SYMBOL_GPL(vermeer_panel_set_rate);
