// SPDX-License-Identifier: GPL-2.0-only
/*
 * sysfs links for vendor programs that have a device path of msm-4.19
 *
 * batterysecret authenticates the battery through
 * /sys/devices/platform/soc/888000.i2c/i2c-4/4-0055/verify_digest. In mainline
 * the I2C controller is a child of its QUP wrapper. Without the program the
 * fuel gauge driver limits the charge current to 2 A.
 */

#include <linux/device.h>
#include <linux/init.h>
#include <linux/platform_device.h>
#include <linux/sysfs.h>

static int __init sysfs_links_init(void)
{
	struct device *i2c, *soc;
	int ret;

	i2c = bus_find_device_by_name(&platform_bus_type, NULL, "888000.i2c");
	if (!i2c)
		return 0;

	/* soc / 8c0000.geniqup / 888000.i2c */
	soc = i2c->parent ? i2c->parent->parent : NULL;
	ret = soc ? sysfs_create_link(&soc->kobj, &i2c->kobj, dev_name(i2c)) : 0;
	put_device(i2c);
	return ret;
}
late_initcall(sysfs_links_init);
