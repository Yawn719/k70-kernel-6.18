// SPDX-License-Identifier: GPL-2.0-only
/* N11 changes its scan rate without changing the DSI link mode. */
#include <linux/export.h>
#include <linux/init.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/namei.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/vermeer_display.h>
#include <linux/workqueue.h>

/*
 * On N11 at 120 Hz the previous transfer can finish less than 600 us
 * before TE. The commit worker must resume from the ping-pong wait and
 * start the next transfer within that window. Keep commits concurrent
 * and unbound, but avoid competing with normal-priority background work.
 */
static struct workqueue_struct *commit_wq __ro_after_init;
static bool vermeer_board __ro_after_init;

static int __init vermeer_commit_init(void)
{
	vermeer_board = of_machine_is_compatible("xiaomi,vermeer");
	if (vermeer_board)
		commit_wq = alloc_workqueue("vermeer_dpu", WQ_UNBOUND | WQ_HIGHPRI, 0);

	return 0;
}
subsys_initcall(vermeer_commit_init);

bool vermeer_dpu_ab30(struct device *dev)
{
	return vermeer_board && dev && of_device_is_compatible(dev->of_node, "qcom,sm8550-dpu");
}
EXPORT_SYMBOL_GPL(vermeer_dpu_ab30);

bool vermeer_vm_bind_bookkeep(void)
{
	return vermeer_board;
}
EXPORT_SYMBOL_GPL(vermeer_vm_bind_bookkeep);

struct workqueue_struct *vermeer_commit_wq(struct device *dev)
{
	if (commit_wq && dev && of_device_is_compatible(dev->of_node, "qcom,sm8550-dpu"))
		return commit_wq;

	return NULL;
}
EXPORT_SYMBOL_GPL(vermeer_commit_wq);

/* Skyward uses the bootloader's panel name to locate the backlight limits. */
static char vermeer_panel_name[128];
static const struct kparam_string vermeer_panel_param = {
	.maxlen = sizeof(vermeer_panel_name),
	.string = vermeer_panel_name,
};
__module_param_call("msm_drm.", dsi_display0, &param_ops_string,
		    .str = &vermeer_panel_param, 0444, -1, 0);

/*
 * Vermeer DTBO entry 53, N11 timing@1. The four 1.2 Gbit/s lanes carry
 * RGB888 on the DSI host side. Keep the DRM scan mode independent of this
 * command-mode transfer clock. Panel attach precedes the late initcall.
 */
const struct vermeer_dsi_link *vermeer_dsi_link(struct device *panel)
{
	static const struct vermeer_dsi_link n11 = {
		.pixel_rate = 200000000,
		.timing = { 0x00, 0x27, 0x0a, 0x0a, 0x1b, 0x25, 0x0a,
			    0x0b, 0x0a, 0x02, 0x04, 0x00, 0x20, 0x0f },
	};
	struct path path;
	bool skyward;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !of_device_is_compatible(panel->of_node, "xiaomi,vermeer-n11-42-02-0a") ||
	    kern_path("/skyward/device.toml", LOOKUP_NO_SYMLINKS, &path))
		return NULL;
	skyward = S_ISREG(d_inode(path.dentry)->i_mode);
	path_put(&path);
	return skyward ? &n11 : NULL;
}
EXPORT_SYMBOL_GPL(vermeer_dsi_link);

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
