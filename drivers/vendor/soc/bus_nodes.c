// SPDX-License-Identifier: GPL-2.0-only
/*
 * The devfreq nodes of msm-4.19 that the power HAL writes to
 *
 * There they hold the bandwidth from the CPUs to the LLCC and to the DDR and the
 * speed of the L3. Here cpufreq votes for all of it together with the speed of
 * the CPUs, which the same hints of the HAL raise. So the nodes only keep what is
 * written to them.
 *
 * They must exist, though: the HAL tries again every 250 ms to write a node that
 * it cannot open, and logs each failure, as long as the phone is awake.
 */

#include <linux/devfreq.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/kstrtox.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>
#include <linux/sysfs.h>

struct bus_node {
	const char *name;
	unsigned long min;
	unsigned long max;
};

/* MB/s */
static const struct bus_node bw_nodes[] = {
	{ "soc:qcom,cpu-cpu-llcc-bw", 2288, 15258 },
	{ "soc:qcom,cpu-llcc-ddr-bw", 762, 10437 },
};

/* Hz. The SELinux policy of the vendor knows them by the path with their parent. */
#define L3_PARENT "18590000.qcom,devfreq-l3"
static const struct bus_node l3_nodes[] = {
	{ L3_PARENT ":qcom,cpu0-cpu-l3-lat", 300000000, 1804800000 },
	{ L3_PARENT ":qcom,cpu4-cpu-l3-lat", 300000000, 1804800000 },
	{ L3_PARENT ":qcom,cpu7-cpu-l3-lat", 300000000, 1804800000 },
};

/* The settings of the bandwidth monitor, which is not there */
enum { HYST_TRIGGER_COUNT, HYST_LENGTH, HIST_MEMORY, SAMPLE_MS, IO_PERCENT, NUM_TUNABLES };

struct bus_node_dev {
	struct devfreq_dev_profile profile;
	unsigned int tunable[NUM_TUNABLES];
};

static struct bus_node_dev *to_bus_node(struct device *dev)
{
	return dev_get_drvdata(dev->parent);
}

#define BUS_NODE_ATTR(_name, _id)						\
static ssize_t _name##_show(struct device *dev, struct device_attribute *attr,	\
			    char *buf)						\
{										\
	return sysfs_emit(buf, "%u\n", READ_ONCE(to_bus_node(dev)->tunable[_id])); \
}										\
static ssize_t _name##_store(struct device *dev, struct device_attribute *attr,	\
			     const char *buf, size_t count)			\
{										\
	unsigned int val;							\
	int ret = kstrtouint(buf, 10, &val);					\
										\
	if (ret)								\
		return ret;							\
	WRITE_ONCE(to_bus_node(dev)->tunable[_id], val);			\
	return count;								\
}										\
static DEVICE_ATTR_RW(_name)

BUS_NODE_ATTR(hyst_trigger_count, HYST_TRIGGER_COUNT);
BUS_NODE_ATTR(hyst_length, HYST_LENGTH);
BUS_NODE_ATTR(hist_memory, HIST_MEMORY);
BUS_NODE_ATTR(sample_ms, SAMPLE_MS);
BUS_NODE_ATTR(io_percent, IO_PERCENT);

static struct attribute *bw_hwmon_attrs[] = {
	&dev_attr_hyst_trigger_count.attr,
	&dev_attr_hyst_length.attr,
	&dev_attr_hist_memory.attr,
	&dev_attr_sample_ms.attr,
	&dev_attr_io_percent.attr,
	NULL
};

static const struct attribute_group bw_hwmon_group = {
	.name = "bw_hwmon",
	.attrs = bw_hwmon_attrs,
};

/* devfreq keeps its statistics by the entries of the table */
static int bus_node_target(struct device *dev, unsigned long *freq, u32 flags)
{
	struct dev_pm_opp *opp = devfreq_recommended_opp(dev, freq, flags);

	if (IS_ERR(opp))
		return PTR_ERR(opp);
	dev_pm_opp_put(opp);
	return 0;
}

static struct platform_device * __init bus_node_pdev(struct device *parent, const char *name)
{
	struct platform_device *pdev = platform_device_alloc(name, PLATFORM_DEVID_NONE);
	int ret;

	if (!pdev)
		return ERR_PTR(-ENOMEM);
	pdev->dev.parent = parent;
	ret = platform_device_add(pdev);
	if (ret) {
		platform_device_put(pdev);
		return ERR_PTR(ret);
	}
	return pdev;
}

static int __init bus_node_add(struct device *parent, const struct bus_node *node,
			       const struct attribute_group *group)
{
	struct platform_device *pdev;
	struct bus_node_dev *bus;
	struct devfreq *df;
	int ret;

	pdev = bus_node_pdev(parent, node->name);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);

	bus = devm_kzalloc(&pdev->dev, sizeof(*bus), GFP_KERNEL);
	ret = bus ? dev_pm_opp_add(&pdev->dev, node->min, 0) : -ENOMEM;
	if (!ret)
		ret = dev_pm_opp_add(&pdev->dev, node->max, 0);
	if (ret)
		goto err;

	bus->profile.initial_freq = node->min;
	bus->profile.target = bus_node_target;
	platform_set_drvdata(pdev, bus);
	df = devfreq_add_device(&pdev->dev, &bus->profile, DEVFREQ_GOV_POWERSAVE, NULL);
	if (IS_ERR(df)) {
		ret = PTR_ERR(df);
		goto err;
	}

	return group ? sysfs_create_group(&df->dev.kobj, group) : 0;
err:
	dev_pm_opp_remove_all_dynamic(&pdev->dev);
	platform_device_unregister(pdev);
	return ret;
}

static int __init bus_nodes_init(void)
{
	struct device *soc = bus_find_device_by_name(&platform_bus_type, NULL, "soc");
	struct platform_device *l3;
	int i, ret = 0;

	if (!soc)
		return 0;

	for (i = 0; !ret && i < ARRAY_SIZE(bw_nodes); i++)
		ret = bus_node_add(soc, &bw_nodes[i], &bw_hwmon_group);

	l3 = bus_node_pdev(soc, L3_PARENT);
	if (IS_ERR(l3))
		ret = PTR_ERR(l3);
	for (i = 0; !ret && i < ARRAY_SIZE(l3_nodes); i++)
		ret = bus_node_add(&l3->dev, &l3_nodes[i], NULL);

	put_device(soc);
	return ret;
}
late_initcall(bus_nodes_init);
