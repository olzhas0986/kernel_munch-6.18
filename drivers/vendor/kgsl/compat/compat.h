/* SPDX-License-Identifier: GPL-2.0-only */
/* 6.18 replacements for the 4.19 kernel interfaces the kgsl stack uses. */
#ifndef _KGSL_COMPAT_H
#define _KGSL_COMPAT_H

#ifndef __ASSEMBLY__
#include <linux/debugfs.h>
#include <asm/cacheflush.h>
#include <linux/devfreq.h>
#include <linux/highmem.h>
#include <linux/iommu.h>
#include <linux/kgsl_iommu_compat.h>
#include <linux/pagemap.h>
#include <linux/swap.h>
#include <linux/vmstat.h>
#include <linux/mutex.h>
#include <linux/of_device.h>
#include <linux/devfreq.h>
#include <linux/hrtimer.h>
#include <linux/interrupt.h>
#include <linux/mm.h>
#include <linux/of_platform.h>
#include <linux/pm_qos.h>
#include <linux/time64.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/vmalloc.h>

#define strlcpy(d, s, n)		strscpy(d, s, n)
#define kzfree(p)			kfree_sensitive(p)
#define del_timer_sync(t)		timer_delete_sync(t)
#define del_timer(t)			timer_delete(t)
#define writel_relaxed_no_log(v, a)	writel_relaxed(v, a)
#define readl_relaxed_no_log(a)		readl_relaxed(a)
#define get_monotonic_boottime64(t)	ktime_get_boottime_ts64(t)

#ifndef DEVFREQ_NAME_LEN
#define DEVFREQ_NAME_LEN		16
#endif
#define pm_qos_update_request(r, v)	cpu_latency_qos_update_request(r, v)
#define pm_qos_remove_request(r)	cpu_latency_qos_remove_request(r)
#define nth_page(p, n)			((p) + (n))
#define of_fdt_get_ddrtype()		8	/* munch has LPDDR5 */
#define dsi_panel_get_refresh_rate()	60	/* the display stack is not ported yet */
/* the CAF per-node counters of GPU and unreclaimable memory: not kept */
#define mod_node_page_state(pgdat, item, delta)	do { } while (0)
#define NR_UNRECLAIMABLE_PAGES		0
#define NR_GPU_HEAP			0
#define dmac_flush_range(s, e)		dcache_clean_inval_poc((unsigned long)(s), (unsigned long)(e))
#define kmap_flush_unused()		do { } while (0)
#define kmap_atomic_flush_unused()	do { } while (0)
#define DMA_ATTR_STRONGLY_ORDERED	0
#define kern_addr_valid(a)		((a) != 0)	/* the arrays are vmalloc'ed: no linear map check */
#define __mutex_owner(m)		((struct task_struct *)(atomic_long_read(&(m)->owner) & ~0x7UL))
#define of_fdt_get_ddrhbb(a, b)		0	/* the bootloader's value: use the DT one */
#define getnstimeofday(t)		ktime_get_real_ts64(t)
#define DEVFREQ_GOV_INTERVAL		DEVFREQ_GOV_UPDATE_INTERVAL
#define from_timer(var, cb, field)	timer_container_of(var, cb, field)
#define timespec			timespec64
/* the CAF per-process counter of memory the kernel cannot reclaim: not kept */
#define add_mm_counter(mm, member, value)	do { } while (0)
#define MM_UNRECLAIMABLE		0
/*
 * of_find_*(from, ...) drop a reference on @from. The downstream code passes its own
 * device node without holding one, and in 6.18 the last put under devtree_lock hangs
 * the CPU: take the reference they consume.
 */
#define of_find_compatible_node(from, type, compat) \
	({ struct device_node *__from = of_node_get(from); \
	   of_find_compatible_node(__from, type, compat); })
#define of_find_node_by_name(from, name) \
	({ struct device_node *__from = of_node_get(from); \
	   of_find_node_by_name(__from, name); })
#endif

#endif
