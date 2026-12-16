// SPDX-License-Identifier: GPL-2.0-only
/* Keep USB ADB work running across silent intervals between transfers. */
#include <linux/device.h>
#include <linux/of.h>
#include <linux/pm_wakeup.h>
#include <linux/power_supply.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/vermeer_adb.h>
#include <linux/workqueue.h>

struct vermeer_adb_pm {
	struct wakeup_source *ws;
	struct delayed_work check;
	spinlock_t lock;
	struct pid *owner;
	bool active;
};

/* walk_process_tree visits children of all threads under tasklist_lock. */
static int adb_child(struct task_struct *child, void *data)
{
	bool *busy = data;

	/* An idle interactive PTY must not pin the phone awake. */
	if (child->exit_state || READ_ONCE(child->signal->tty))
		return 0;
	*busy = true;
	return -1;
}

static void adb_check(struct work_struct *work)
{
	struct vermeer_adb_pm *pm = container_of(to_delayed_work(work),
						 struct vermeer_adb_pm, check);
	union power_supply_propval online;
	struct power_supply *usb;
	struct task_struct *owner;
	bool busy = false;
	int ret;

	spin_lock_irq(&pm->lock);
	owner = get_pid_task(pm->owner, PIDTYPE_TGID);
	spin_unlock_irq(&pm->lock);
	if (!owner)
		return;

	walk_process_tree(owner, adb_child, &busy);
	put_task_struct(owner);
	if (!busy)
		return;

	/* VBUS-valid is forced on this board. Disconnect can be missed. */
	usb = power_supply_get_by_name("usb");
	if (!usb)
		return;
	ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &online);
	power_supply_put(usb);
	if (ret || !online.intval)
		return;

	spin_lock_irq(&pm->lock);
	if (pm->active) {
		__pm_wakeup_event(pm->ws, 2000);
		queue_delayed_work(system_freezable_wq, &pm->check, msecs_to_jiffies(500));
	}
	spin_unlock_irq(&pm->lock);
}

struct vermeer_adb_pm *vermeer_adb_create(const char *name)
{
	struct vermeer_adb_pm *pm;

	if (strcmp(name, "adb") || !of_machine_is_compatible("xiaomi,vermeer"))
		return NULL;
	pm = kzalloc(sizeof(*pm), GFP_KERNEL);
	if (!pm)
		return NULL;
	pm->ws = wakeup_source_register(NULL, "vermeer-adb");
	if (!pm->ws) {
		kfree(pm);
		return NULL;
	}
	spin_lock_init(&pm->lock);
	INIT_DELAYED_WORK(&pm->check, adb_check);
	return pm;
}

void vermeer_adb_open(struct vermeer_adb_pm *pm)
{
	struct pid *old;

	if (!pm)
		return;
	spin_lock_irq(&pm->lock);
	old = pm->owner;
	pm->owner = get_pid(task_tgid(current));
	spin_unlock_irq(&pm->lock);
	put_pid(old);
}

/* Only completed transfers count. adbd normally keeps empty reads queued. */
void vermeer_adb_activity(struct vermeer_adb_pm *pm)
{
	unsigned long flags;

	if (!pm)
		return;
	spin_lock_irqsave(&pm->lock, flags);
	pm->active = true;
	__pm_wakeup_event(pm->ws, 2000);
	queue_delayed_work(system_freezable_wq, &pm->check, msecs_to_jiffies(500));
	spin_unlock_irqrestore(&pm->lock, flags);
}

void vermeer_adb_disconnect(struct vermeer_adb_pm *pm)
{
	if (!pm)
		return;
	spin_lock(&pm->lock);
	pm->active = false;
	cancel_delayed_work(&pm->check);
	spin_unlock(&pm->lock);
}

void vermeer_adb_destroy(struct vermeer_adb_pm *pm)
{
	if (!pm)
		return;
	disable_delayed_work_sync(&pm->check);
	wakeup_source_unregister(pm->ws);
	put_pid(pm->owner);
	kfree(pm);
}
