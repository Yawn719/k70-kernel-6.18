// SPDX-License-Identifier: GPL-2.0-only
#include <linux/of.h>
#include <linux/sched.h>
#include <linux/soc/qcom/vermeer.h>

/* Stock netmgrd only enables rmnet on the 4.9 and 5.x releases it knows. */
void vermeer_compat_release(char *release, size_t len)
{
	if (release[0] < '6' || (strcmp(current->comm, "netmgrd") &&
				 strcmp(current->group_leader->comm, "netmgrd")))
		return;
	if (of_machine_is_compatible("xiaomi,vermeer"))
		strscpy(release, "5.15.167-android17-vermeer", len);
}
