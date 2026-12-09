// SPDX-License-Identifier: GPL-2.0-only
/*
 * Undo what Qualcomm ABL does to the root node of a mainline DT.
 *
 * ABL applies the dtbo partition of the stock firmware to the DT it boots
 * with. The stock overlays target the root node and replace its compatible
 * and model with the downstream ones ("qcom,kona-mtp", "qcom,kona", ...), so
 * everything matching on the machine compatible (UBWC config, cpufreq-dt
 * blocklist, ...) stops recognising the SoC. The boot image keeps copies of
 * the original values in /mainline-compatible and /mainline-model, which the
 * overlays leave alone: put them back before any device is probed.
 */

#include <linux/init.h>
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/slab.h>
#include <linux/string.h>

static int __init abl_dt_restore(struct device_node *root, const char *saved,
				 const char *name)
{
	const struct property *src = of_find_property(root, saved, NULL);
	struct property *prop;

	if (!src)
		return 0;

	prop = kzalloc(sizeof(*prop), GFP_KERNEL);
	if (!prop)
		return -ENOMEM;
	prop->name = kstrdup(name, GFP_KERNEL);
	prop->value = kmemdup(src->value, src->length, GFP_KERNEL);
	prop->length = src->length;
	if (!prop->name || !prop->value) {
		kfree(prop->name);
		kfree(prop->value);
		kfree(prop);
		return -ENOMEM;
	}

	return of_update_property(root, prop);
}

static int __init abl_dt_fixup(void)
{
	struct device_node *root = of_find_node_by_path("/");
	int ret;

	if (!root)
		return 0;

	if (of_property_present(root, "mainline-compatible")) {
		ret = abl_dt_restore(root, "mainline-compatible", "compatible");
		if (!ret)
			ret = abl_dt_restore(root, "mainline-model", "model");
		if (ret)
			pr_err("abl-dt-fixup: failed to restore the root node: %d\n", ret);
		else
			pr_info("abl-dt-fixup: restored the root compatible and model\n");
	}

	of_node_put(root);
	return 0;
}
core_initcall(abl_dt_fixup);
