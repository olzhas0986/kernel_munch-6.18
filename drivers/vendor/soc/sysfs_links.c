// SPDX-License-Identifier: GPL-2.0-only
/*
 * sysfs links for vendor programs that have a device path of msm-4.19
 *
 * batterysecret authenticates the battery through
 * /sys/devices/platform/soc/888000.i2c/i2c-4/4-0055/verify_digest. In mainline
 * the I2C controller is a child of its QUP wrapper. Without the program the
 * fuel gauge driver limits the charge current to 2 A.
 *
 * cameraserver sets the torch brightness through the path of the flash LEDs,
 * /sys/devices/platform/soc/c440000.qcom,spmi/spmi-0/spmi0-05/
 * c440000.qcom,spmi:qcom,pm8150l@5:qcom,leds@d300. Without it the torch has one
 * level.
 */

#include <linux/device.h>
#include <linux/init.h>
#include <linux/platform_device.h>
#include <linux/sysfs.h>

static int __init link_fuel_gauge(void)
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

static int __init link_flash_leds(void)
{
	/* From the LEDs up: PMIC, bus, controller */
	static const char * const names[] = {
		"c440000.qcom,spmi:qcom,pm8150l@5:qcom,leds@d300",
		"spmi0-05",
		NULL,			/* spmi-0 has the same name */
		"c440000.qcom,spmi",
	};
	struct device *leds, *dev;
	int i, ret = 0;

	leds = bus_find_device_by_name(&platform_bus_type, NULL,
				       "c440000.spmi:pmic@5:qcom,leds@d300");
	if (!leds)
		return 0;

	for (i = 0, dev = leds; !ret && i < ARRAY_SIZE(names) && dev->parent;
	     i++, dev = dev->parent) {
		if (names[i])
			ret = sysfs_create_link(&dev->parent->kobj, &dev->kobj,
						names[i]);
	}
	put_device(leds);
	return ret;
}

static int __init sysfs_links_init(void)
{
	int ret = link_fuel_gauge();

	return link_flash_leds() ?: ret;
}
late_initcall(sysfs_links_init);
