// SPDX-License-Identifier: GPL-2.0
/*
 * /sys/class/thermal/thermal_message: the interface the stock mi_thermald talks
 * to on the 4.19 kernel. Most of the nodes only keep what userspace writes.
 */
#include <linux/atomic.h>
#include <linux/backlight.h>
#include <linux/cpufreq.h>
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/pm_qos.h>
#include <linux/string.h>

#define MSG_LEN 128

static struct device thermal_message_dev;
static atomic_t switch_mode = ATOMIC_INIT(10);
static atomic_t temp_state = ATOMIC_INIT(0);
static atomic_t balance_mode = ATOMIC_INIT(0);
static atomic_t board_sensor_temp_comp = ATOMIC_INIT(0);
static atomic_t cpu_nolimit_temp = ATOMIC_INIT(0);
static atomic_t wifi_limit = ATOMIC_INIT(0);
static atomic_t market_download_limit = ATOMIC_INIT(0);
static atomic_t atc_enable = ATOMIC_INIT(0);
static char boost_buf[MSG_LEN];
static char board_sensor_temp[MSG_LEN];
static char ambient_sensor_temp[MSG_LEN];
static DEFINE_MUTEX(msg_lock);

#define INT_ATTR(_name, _var)							\
static ssize_t _name##_show(struct device *dev, struct device_attribute *a,	\
			    char *buf)						\
{										\
	return sysfs_emit(buf, "%d\n", atomic_read(&_var));			\
}										\
static ssize_t _name##_store(struct device *dev, struct device_attribute *a,	\
			     const char *buf, size_t len)			\
{										\
	int val;								\
	if (kstrtoint(buf, 10, &val))						\
		return -EINVAL;							\
	atomic_set(&_var, val);							\
	return len;								\
}										\
static DEVICE_ATTR_RW(_name)

#define STR_ATTR(_name, _var)							\
static ssize_t _name##_show(struct device *dev, struct device_attribute *a,	\
			    char *buf)						\
{										\
	ssize_t n;								\
	mutex_lock(&msg_lock);							\
	n = sysfs_emit(buf, "%s", _var);					\
	mutex_unlock(&msg_lock);						\
	return n;								\
}										\
static ssize_t _name##_store(struct device *dev, struct device_attribute *a,	\
			     const char *buf, size_t len)			\
{										\
	mutex_lock(&msg_lock);							\
	strscpy(_var, buf, sizeof(_var));					\
	mutex_unlock(&msg_lock);						\
	return len;								\
}										\
static DEVICE_ATTR_RW(_name)

INT_ATTR(sconfig, switch_mode);
INT_ATTR(temp_state, temp_state);
INT_ATTR(balance_mode, balance_mode);
INT_ATTR(board_sensor_temp_comp, board_sensor_temp_comp);
INT_ATTR(cpu_nolimit_temp, cpu_nolimit_temp);
INT_ATTR(wifi_limit, wifi_limit);
INT_ATTR(market_download_limit, market_download_limit);
INT_ATTR(atc_enable, atc_enable);
STR_ATTR(boost, boost_buf);
STR_ATTR(board_sensor_temp, board_sensor_temp);
STR_ATTR(ambient_sensor_temp, ambient_sensor_temp);

static ssize_t board_sensor_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%s", "VIRTUAL-SENSOR");
}
static DEVICE_ATTR_RO(board_sensor);

static ssize_t ambient_sensor_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%s", "ABT-SENSOR");
}
static DEVICE_ATTR_RO(ambient_sensor);

/* 1 while the panel is lit */
static ssize_t screen_state_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct backlight_device *bd = NULL;
	int on = 1;

	if (IS_REACHABLE(CONFIG_BACKLIGHT_CLASS_DEVICE))
		bd = backlight_device_get_by_name("panel0-backlight");
	if (bd) {
		on = bd->props.power == BACKLIGHT_POWER_ON && bd->props.brightness > 0 &&
		     !(bd->props.state & (BL_CORE_SUSPENDED | BL_CORE_FBBLANK));
		put_device(&bd->dev);
	}
	return sysfs_emit(buf, "%d\n", on);
}
static DEVICE_ATTR_RO(screen_state);

/* "cpuN max_khz": cap one CPU */
static struct freq_qos_request cpu_limit_req[NR_CPUS];
static bool cpu_limit_added[NR_CPUS];

static ssize_t cpu_limits_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return 0;
}

static ssize_t cpu_limits_store(struct device *dev, struct device_attribute *a,
				const char *buf, size_t len)
{
	struct cpufreq_policy *policy;
	unsigned int cpu, max;
	int ret;

	if (sscanf(buf, "cpu%u %u", &cpu, &max) != 2 || cpu >= nr_cpu_ids)
		return -EINVAL;

	policy = cpufreq_cpu_get(cpu);
	if (!policy)
		return -ENODEV;

	mutex_lock(&msg_lock);
	if (!cpu_limit_added[cpu]) {
		ret = freq_qos_add_request(&policy->constraints, &cpu_limit_req[cpu],
					   FREQ_QOS_MAX, max);
		cpu_limit_added[cpu] = ret >= 0;
	} else {
		ret = freq_qos_update_request(&cpu_limit_req[cpu], max);
	}
	mutex_unlock(&msg_lock);
	cpufreq_cpu_put(policy);

	return ret < 0 ? ret : len;
}
static DEVICE_ATTR_RW(cpu_limits);

static struct attribute *thermal_message_attrs[] = {
	&dev_attr_sconfig.attr,
	&dev_attr_temp_state.attr,
	&dev_attr_balance_mode.attr,
	&dev_attr_board_sensor_temp_comp.attr,
	&dev_attr_cpu_nolimit_temp.attr,
	&dev_attr_wifi_limit.attr,
	&dev_attr_market_download_limit.attr,
	&dev_attr_atc_enable.attr,
	&dev_attr_boost.attr,
	&dev_attr_board_sensor_temp.attr,
	&dev_attr_ambient_sensor_temp.attr,
	&dev_attr_board_sensor.attr,
	&dev_attr_ambient_sensor.attr,
	&dev_attr_screen_state.attr,
	&dev_attr_cpu_limits.attr,
	NULL,
};
ATTRIBUTE_GROUPS(thermal_message);

int thermal_message_init(const struct class *class);
int thermal_message_init(const struct class *class)
{
	thermal_message_dev.class = class;
	thermal_message_dev.groups = thermal_message_groups;
	dev_set_name(&thermal_message_dev, "thermal_message");
	return device_register(&thermal_message_dev);
}
