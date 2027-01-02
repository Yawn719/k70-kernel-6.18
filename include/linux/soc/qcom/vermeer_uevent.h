/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SOC_QCOM_VERMEER_UEVENT_H
#define _SOC_QCOM_VERMEER_UEVENT_H

#include <linux/workqueue.h>

/* Defer SCSI and gadget notifications while Vermeer userspace is frozen. */
static inline void vermeer_schedule_uevent(struct work_struct *work)
{
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER))
		queue_work(system_freezable_wq, work);
	else
		schedule_work(work);
}

#endif
