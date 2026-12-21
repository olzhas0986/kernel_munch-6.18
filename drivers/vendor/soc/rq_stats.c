// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2010-2015, 2017, 2019-2020, The Linux Foundation. All rights reserved.
 *
 * /sys/devices/system/cpu/cpu0/rq-stats/def_timer_ms from msm-4.19. User space
 * (msm_irqbalance) writes a period and polls the file to sleep for that long
 * without waking an idle CPU. msm-4.19 hooked the scheduler tick for this, a
 * deferrable work does the same.
 */

#include <linux/cpu.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/ktime.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

static struct kobject *rq_stats_kobj;
static unsigned long def_timer_jiffies;
static ktime_t def_start_time;

static void def_timer_fn(struct work_struct *work)
{
	/* Notify polling threads */
	sysfs_notify(rq_stats_kobj, NULL, "def_timer_ms");
	schedule_delayed_work(to_delayed_work(work), READ_ONCE(def_timer_jiffies));
}
static DECLARE_DEFERRABLE_WORK(def_timer_work, def_timer_fn);

static ssize_t def_timer_ms_show(struct kobject *kobj, struct kobj_attribute *attr,
				 char *buf)
{
	return sysfs_emit(buf, "%u\n",
			  (unsigned int)ktime_ms_delta(ktime_get(), def_start_time));
}

static ssize_t def_timer_ms_store(struct kobject *kobj, struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	unsigned int val;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;

	def_start_time = ktime_get();
	WRITE_ONCE(def_timer_jiffies, max(msecs_to_jiffies(val), 1UL));
	/* Nothing runs until user space asks for it */
	mod_delayed_work(system_wq, &def_timer_work, def_timer_jiffies);
	return count;
}

static struct kobj_attribute def_timer_ms_attr = __ATTR_RW_MODE(def_timer_ms, 0600);

static int __init rq_stats_init(void)
{
	int ret;

	rq_stats_kobj = kobject_create_and_add("rq-stats", &get_cpu_device(0)->kobj);
	if (!rq_stats_kobj)
		return -ENOMEM;

	ret = sysfs_create_file(rq_stats_kobj, &def_timer_ms_attr.attr);
	if (ret)
		kobject_put(rq_stats_kobj);
	return ret;
}
late_initcall(rq_stats_init);
