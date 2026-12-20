// SPDX-License-Identifier: GPL-2.0-only
/* OS4 mi_thermald publishes virtual sensor values and policy decisions here. */
#include <linux/cpufreq.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/vermeer_thermal.h>

static struct device *message_dev;
static atomic_t screen_on;
static bool screen_known;
static DEFINE_MUTEX(limit_lock);
static struct freq_qos_request caps[NR_CPUS];

/* A separate maximum vote cannot relax the cooling driver or the perf HAL. */
static int policy_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct cpufreq_policy *policy = data;
	int cpu, ret;

	guard(mutex)(&limit_lock);
	for_each_cpu(cpu, policy->related_cpus) {
		if (event == CPUFREQ_CREATE_POLICY) {
			ret = freq_qos_add_request(&policy->constraints, &caps[cpu],
						   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
			if (ret < 0)
				pr_warn("Vermeer thermal: CPU%d QoS unavailable: %d\n", cpu, ret);
		} else if (event == CPUFREQ_REMOVE_POLICY && freq_qos_request_active(&caps[cpu])) {
			freq_qos_remove_request(&caps[cpu]);
		}
	}
	return NOTIFY_OK;
}

static struct notifier_block policy_nb = { .notifier_call = policy_event };

static int __init thermal_votes_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	return cpufreq_register_notifier(&policy_nb, CPUFREQ_POLICY_NOTIFIER);
}
core_initcall_sync(thermal_votes_init);

static ssize_t cpu_limits_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int cpu, n = 0;

	guard(mutex)(&limit_lock);
	for_each_present_cpu(cpu)
		if (freq_qos_request_active(&caps[cpu]))
			n += sysfs_emit_at(buf, n, "cpu%d %d\n", cpu, caps[cpu].pnode.prio);
	return n;
}

static ssize_t cpu_limits_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	char *freq, *key;
	char *copy __free(kfree) = kstrdup(buf, GFP_KERNEL);
	unsigned int cpu, khz;
	int ret;

	if (!copy)
		return -ENOMEM;
	freq = strim(copy);
	key = strsep(&freq, " \t");
	if (!freq || strncmp(key, "cpu", 3) || kstrtouint(key + 3, 10, &cpu) ||
	    cpu >= nr_cpu_ids || !cpu_present(cpu) || kstrtouint(skip_spaces(freq), 10, &khz) ||
	    !khz || memchr(buf, 0, count))
		return -EINVAL;
	guard(mutex)(&limit_lock);
	if (!freq_qos_request_active(&caps[cpu]))
		return -ENODEV;
	ret = freq_qos_update_request(&caps[cpu], min_t(u32, khz, S32_MAX));
	return ret < 0 ? ret : (ssize_t)count;
}
static DEVICE_ATTR_RW(cpu_limits);

void vermeer_thermal_screen(bool on)
{
	/* Pair with publication after both class devices have been created. */
	struct device *dev = smp_load_acquire(&message_dev);
	bool changed = atomic_xchg(&screen_on, on) != on;

	smp_store_release(&screen_known, true);
	if (changed && dev)
		sysfs_notify(&dev->kobj, NULL, "screen_state");
}
EXPORT_SYMBOL_GPL(vermeer_thermal_screen);

bool vermeer_screen_off(void)
{
	return smp_load_acquire(&screen_known) && !atomic_read(&screen_on);
}
EXPORT_SYMBOL_GPL(vermeer_screen_off);

static ssize_t screen_state_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", atomic_read(&screen_on));
}
static DEVICE_ATTR_RO(screen_state);

static ssize_t usb_online_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct power_supply *usb = power_supply_get_by_name("usb");
	union power_supply_propval val;
	int ret;

	if (!usb)
		return -ENODEV;
	ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &val);
	power_supply_put(usb);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", !!val.intval);
}
static DEVICE_ATTR_RO(usb_online);

static int usb_changed(struct notifier_block *nb, unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (event == PSY_EVENT_PROP_CHANGED && !strcmp(psy->desc->name, "usb"))
		sysfs_notify(&message_dev->kobj, NULL, "usb_online");
	return NOTIFY_OK;
}

static struct notifier_block usb_nb = { .notifier_call = usb_changed };

static ssize_t board_sensor_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	/* Both Vermeer DTBOs select this userspace virtual sensor. */
	return sysfs_emit(buf, "VIRTUAL-SENSOR0\n");
}
static DEVICE_ATTR_RO(board_sensor);

/* The stock daemon and perf HAL exchange text, including multi-value boosts. */
struct thermal_text {
	struct device_attribute attr;
	char text[128];
};

static DEFINE_MUTEX(text_lock);

static ssize_t text_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct thermal_text *field = container_of(attr, struct thermal_text, attr);

	guard(mutex)(&text_lock);
	return sysfs_emit(buf, "%s\n", field->text);
}

static ssize_t text_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct thermal_text *field = container_of(attr, struct thermal_text, attr);
	int temp, ret;

	if (!count || count >= sizeof(field->text) || memchr(buf, 0, count))
		return -EINVAL;
	guard(mutex)(&text_lock);
	if (!strcmp(attr->attr.name, "board_sensor_temp")) {
		if (kstrtoint(buf, 10, &temp) || temp < -40000 || temp > 125000)
			return -ERANGE;
		/* OS4 writes millidegrees. Charger PD consumes tenths of a degree. */
		ret = vermeer_charger_board_temp(temp / 100);
		if (ret)
			return ret;
	}
	memcpy(field->text, buf, count);
	field->text[count] = 0;
	if (field->text[count - 1] == '\n')
		field->text[count - 1] = 0;
	sysfs_notify(&dev->kobj, NULL, attr->attr.name);
	return count;
}

#define MSG_TEXT(name) static struct thermal_text name = { \
	.attr = __ATTR(name, 0644, text_show, text_store) }
MSG_TEXT(boost);
MSG_TEXT(board_sensor_temp);
MSG_TEXT(board_sensor_second_temp);
MSG_TEXT(board_sensor_other_temp);
MSG_TEXT(ambient_sensor_temp);

/* These are shared policy values, not additional physical sensors. */
#define MSG_INT(name, initial) \
	static int name = initial; \
	static DEVICE_INT_ATTR(name, 0644, name)
MSG_INT(temp_state, 0);
MSG_INT(sconfig, -1);
MSG_INT(balance_mode, 0);
MSG_INT(modem_limit, 0);
MSG_INT(wifi_limit, 0);
MSG_INT(flash_state, 0);
MSG_INT(torch_level, 0);
MSG_INT(torch_real_level, -1);
MSG_INT(thermal_max_brightness, 0);
MSG_INT(voice_limit, 0);
MSG_INT(market_download_limit, 0);
MSG_INT(board_sensor_temp_comp, 0);
MSG_INT(poor_modem_limit, 0);
MSG_INT(cpu_nolimit_temp, 0);
MSG_INT(modem_rate, 0);
MSG_INT(modem_level, 0);
MSG_INT(charger_temp, -1);
MSG_INT(powersave_mode, -1);
MSG_INT(power_level, -1);

static struct attribute *message_attrs[] = {
	&dev_attr_cpu_limits.attr, &dev_attr_screen_state.attr, &dev_attr_usb_online.attr,
	&dev_attr_board_sensor.attr, &boost.attr.attr, &board_sensor_temp.attr.attr,
	&board_sensor_second_temp.attr.attr, &board_sensor_other_temp.attr.attr,
	&ambient_sensor_temp.attr.attr,
	&dev_attr_temp_state.attr.attr, &dev_attr_sconfig.attr.attr,
	&dev_attr_balance_mode.attr.attr, &dev_attr_modem_limit.attr.attr,
	&dev_attr_wifi_limit.attr.attr, &dev_attr_flash_state.attr.attr,
	&dev_attr_torch_level.attr.attr, &dev_attr_torch_real_level.attr.attr,
	&dev_attr_thermal_max_brightness.attr.attr, &dev_attr_voice_limit.attr.attr,
	&dev_attr_market_download_limit.attr.attr, &dev_attr_board_sensor_temp_comp.attr.attr,
	&dev_attr_poor_modem_limit.attr.attr, &dev_attr_cpu_nolimit_temp.attr.attr,
	&dev_attr_modem_rate.attr.attr, &dev_attr_modem_level.attr.attr,
	&dev_attr_charger_temp.attr.attr, NULL,
};
ATTRIBUTE_GROUPS(message);

static struct attribute *power_save_attrs[] = {
	&dev_attr_powersave_mode.attr.attr, &dev_attr_power_level.attr.attr, NULL,
};
ATTRIBUTE_GROUPS(power_save);

static int __init thermal_message_init(void)
{
	const struct class *cls = vermeer_thermal_class();
	struct device *dev, *power;
	int ret;

	if (!cls || !of_machine_is_compatible("xiaomi,vermeer"))
		return 0;
	dev = device_create_with_groups(cls, NULL, 0, NULL, message_groups, "thermal_message");
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	power = device_create_with_groups(cls, NULL, 0, NULL, power_save_groups, "power_save");
	if (IS_ERR(power)) {
		device_unregister(dev);
		return PTR_ERR(power);
	}
	/* Built-in devices remain registered for the lifetime of the panel. */
	smp_store_release(&message_dev, dev);
	ret = power_supply_reg_notifier(&usb_nb);
	if (ret)
		dev_warn(dev, "USB change notifications unavailable: %d\n", ret);
	return 0;
}
late_initcall(thermal_message_init);
