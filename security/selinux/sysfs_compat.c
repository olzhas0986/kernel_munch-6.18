// SPDX-License-Identifier: GPL-2.0-only
/*
 * sysfs labels for a policy written for another kernel
 *
 * genfscon rules label sysfs files by path. The vendor policy of a phone names
 * the paths of the kernel it shipped with, here msm-4.19, and some devices have
 * another path in mainline: upstream device tree nodes and bus drivers name them
 * differently. Look such devices up under the path that the policy knows.
 */

#include <linux/kernel.h>
#include <linux/string.h>

#include "security.h"

#define SOC		"/devices/platform/soc/"
#define SPMI		SOC "c440000.spmi/spmi-0/0-"
#define SPMI_419	SOC "c440000.qcom,spmi/spmi-0/spmi0-"

static const struct {
	const char *path;
	const char *policy_path;
} sysfs_paths[] = {
	/* PMICs: RTC, charger and USB PD, flash LEDs */
	{ SPMI     "00/c440000.spmi:pmic@0:rtc@6000/",
	  SPMI_419 "00/c440000.qcom,spmi:qcom,pm8150@0:qcom,pm8150_rtc/" },
	{ SPMI     "02/c440000.spmi:pmic@2:",
	  SPMI_419 "02/c440000.qcom,spmi:qcom,pm8150b@2:" },
	{ SPMI     "05/c440000.spmi:pmic@5:",
	  SPMI_419 "05/c440000.qcom,spmi:qcom,pm8150l@5:" },
	/* Charge pumps and fuel gauge */
	{ SOC "ac0000.geniqup/a8c000.i2c/i2c-11/11-", SOC "a8c000.i2c/i2c-2/2-" },
	{ SOC "8c0000.geniqup/884000.i2c/i2c-15/15-", SOC "884000.i2c/i2c-3/3-" },
	{ SOC "8c0000.geniqup/888000.i2c/i2c-16/16-", SOC "888000.i2c/i2c-4/4-" },
	/* USB controller, modem */
	{ SOC "a6f8800.ssusb/", SOC "a600000.ssusb/" },
	{ SOC "1c10000.pcie/", SOC "1c10000.qcom,pcie/" },
};

static char *put_prefix(char *buffer, char *rest, const char *prefix)
{
	size_t len = strlen(prefix);

	if (rest - buffer < len)
		return NULL;
	return memcpy(rest - len, prefix, len);
}

/**
 * selinux_sysfs_policy_path - path to label a sysfs file by
 * @buffer: start of the buffer that holds @path
 * @path: path of the file in sysfs, changed in place
 *
 * Return: the path to look up in the policy, @path if it is not a known device.
 */
char *selinux_sysfs_policy_path(char *buffer, char *path)
{
	char *rest, *new = NULL;
	size_t len;
	int i;

	/*
	 * Any device can have a wakeup source. The policy lists them one by one
	 * but has a rule for their class, which labels them the same.
	 */
	rest = strstr(path, "/wakeup/wakeup");
	if (rest) {
		new = put_prefix(buffer, rest, "/class");
		return new ?: path;
	}

	for (i = 0; i < ARRAY_SIZE(sysfs_paths); i++) {
		len = str_has_prefix(path, sysfs_paths[i].path);
		if (len) {
			new = put_prefix(buffer, path + len,
					 sysfs_paths[i].policy_path);
			break;
		}
	}
	return new ?: path;
}
