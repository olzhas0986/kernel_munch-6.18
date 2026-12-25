// SPDX-License-Identifier: GPL-2.0
/*
 * The schedtune cgroup controller of older Android kernels, on top of
 * utilization clamping
 *
 * For a device launched with Android 11 or older, Android puts the apps into
 * the groups of /dev/stune and leaves cpu.uclamp.* alone. schedtune.boost is a
 * percentage of the CPU capacity; here it is the least utilization that the
 * tasks of the group count with. A task sees a new boost with its next wakeup.
 */

#include <linux/cgroup.h>
#include <linux/slab.h>

#include "sched.h"

struct schedtune {
	struct cgroup_subsys_state css;
	unsigned int boost;
};

static struct schedtune root_schedtune;

static struct schedtune *css_st(struct cgroup_subsys_state *css)
{
	return container_of(css, struct schedtune, css);
}

unsigned int schedtune_util_min(struct task_struct *p)
{
	unsigned int boost, small;

	rcu_read_lock();
	boost = READ_ONCE(css_st(task_css(p, schedtune_cgrp_id))->boost);
	rcu_read_unlock();
	if (!boost)
		return 0;

	boost = boost * SCHED_CAPACITY_SCALE / 100;

	/*
	 * The older kernels look for a CPU for a boosted task among the big ones
	 * first, however small the boost is. So count with a bit more than what
	 * a small CPU can do. CPU 0 is a small one.
	 */
	small = arch_scale_cpu_capacity(0);
	if (small < SCHED_CAPACITY_SCALE)
		boost = max(boost, small + 1);

	return boost;
}

static s64 boost_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return css_st(css)->boost;
}

static int boost_write(struct cgroup_subsys_state *css, struct cftype *cft,
		       s64 boost)
{
	if (boost < 0 || boost > 100)
		return -EINVAL;

	if (boost)
		sched_uclamp_enable();
	WRITE_ONCE(css_st(css)->boost, boost);
	return 0;
}

static struct cgroup_subsys_state *
schedtune_css_alloc(struct cgroup_subsys_state *parent)
{
	struct schedtune *st;

	/* Also called before the allocators work */
	if (!parent)
		return &root_schedtune.css;

	st = kzalloc(sizeof(*st), GFP_KERNEL);
	return st ? &st->css : ERR_PTR(-ENOMEM);
}

static void schedtune_css_free(struct cgroup_subsys_state *css)
{
	kfree(css_st(css));
}

static struct cftype schedtune_files[] = {
	{
		.name = "boost",
		.read_s64 = boost_read,
		.write_s64 = boost_write,
	},
	{ }	/* terminate */
};

struct cgroup_subsys schedtune_cgrp_subsys = {
	.css_alloc	= schedtune_css_alloc,
	.css_free	= schedtune_css_free,
	.legacy_cftypes	= schedtune_files,
	.early_init	= true,
};
