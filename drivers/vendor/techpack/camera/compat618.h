/* SPDX-License-Identifier: GPL-2.0-only */
/* 6.18 replacements for the 4.19 kernel interfaces the Spectra stack uses. */
#ifndef _SPECTRA_COMPAT_H
#define _SPECTRA_COMPAT_H

#ifndef __ASSEMBLY__
#include <linux/debugfs.h>
#include <linux/gpio.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/of_gpio.h>
#include <linux/timer.h>
#include <linux/vmalloc.h>

/*
 * The stack relies on its initcall order: CPAS before everything that registers
 * with it. CPAS needs the interconnect providers, which link after media/.
 */
#undef module_init
#define module_init(fn)			device_initcall_sync(fn)

#define strlcpy(d, s, n)		strscpy(d, s, n)
#define kzfree(p)			kfree_sensitive(p)
#define del_timer_sync(t)		timer_delete_sync(t)
#define del_timer(t)			timer_delete(t)
#define writel_relaxed_no_log(v, a)	writel_relaxed(v, a)
#define readl_relaxed_no_log(a)		readl_relaxed(a)
#define get_monotonic_boottime64(t)	ktime_get_boottime_ts64(t)

/* msm: DDR type from the bootloader. munch has LPDDR5. */
/* Legacy GPIO helpers gone from the kernel. */
struct gpio {
	unsigned int gpio;
	unsigned long flags;
	const char *label;
};
#define of_get_gpio(np, i)	of_get_named_gpio(np, "gpios", i)
#define of_gpio_count(np)	of_count_phandle_with_args(np, "gpios", "#gpio-cells")
static inline void gpio_free_array(const struct gpio *array, size_t num)
{
	while (num--)
		gpio_free(array[num].gpio);
}

/* debugfs helpers return nothing now; the callers test for failure. */
#define debugfs_create_u8(...)		({ debugfs_create_u8(__VA_ARGS__); (void *)1; })
#define debugfs_create_u32(...)		({ debugfs_create_u32(__VA_ARGS__); (void *)1; })
#define debugfs_create_u64(...)		({ debugfs_create_u64(__VA_ARGS__); (void *)1; })
#define debugfs_create_bool(...)	({ debugfs_create_bool(__VA_ARGS__); (void *)1; })
#define debugfs_create_ulong(...)	({ debugfs_create_ulong(__VA_ARGS__); (void *)1; })

#define DDR_TYPE_LPDDR5			8
#define of_fdt_get_ddrtype()		DDR_TYPE_LPDDR5
#endif

#endif
