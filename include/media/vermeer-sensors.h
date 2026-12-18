/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MEDIA_VERMEER_SENSORS_H
#define _MEDIA_VERMEER_SENSORS_H

#include <linux/compiler.h>
#include <linux/kconfig.h>

/* Built-in CAMSS cannot depend on a loadable or disabled sensor driver. */
#if IS_REACHABLE(CONFIG_VIDEO_VERMEER_SENSORS)
extern int vermeer_cphy_variant;

static inline int vermeer_get_cphy_variant(void)
{
	return READ_ONCE(vermeer_cphy_variant);
}
#else
static inline int vermeer_get_cphy_variant(void) { return 0; }
#endif

#endif
