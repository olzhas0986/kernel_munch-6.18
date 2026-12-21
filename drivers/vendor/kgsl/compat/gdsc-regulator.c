// SPDX-License-Identifier: GPL-2.0-only
/*
 * A power domain as a regulator: the stack switches the camera GDSCs with
 * regulator_enable(), as msm-4.19 exposed them.
 */

#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>

struct kgsl_gdsc {
	struct regulator_desc desc;
	/* runtime PM of this device switches the domain */
	struct device *dev;
	struct device *pd_dev;
	bool enabled;
};

static int kgsl_gdsc_enable(struct regulator_dev *rdev)
{
	struct kgsl_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = pm_runtime_resume_and_get(gdsc->dev);

	if (!ret)
		gdsc->enabled = true;
	return ret;
}

static int kgsl_gdsc_disable(struct regulator_dev *rdev)
{
	struct kgsl_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = pm_runtime_put_sync(gdsc->dev);

	gdsc->enabled = false;
	return ret < 0 ? ret : 0;
}

static int kgsl_gdsc_is_enabled(struct regulator_dev *rdev)
{
	struct kgsl_gdsc *gdsc = rdev_get_drvdata(rdev);

	return gdsc->enabled;
}

/*
 * The stack takes IPE and BPS back from hardware control before it touches their
 * clocks (NORMAL), and hands them over once they run (FAST). Under hardware
 * control the domain may be off, and a register access then hangs the SoC.
 * The other camera domains have no such mode.
 */
static int kgsl_gdsc_set_mode(struct regulator_dev *rdev, unsigned int mode)
{
	struct kgsl_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = dev_pm_genpd_set_hwmode(gdsc->pd_dev,
					  mode == REGULATOR_MODE_FAST);

	return ret == -EOPNOTSUPP ? 0 : ret;
}

static const struct regulator_ops kgsl_gdsc_ops = {
	.enable = kgsl_gdsc_enable,
	.disable = kgsl_gdsc_disable,
	.is_enabled = kgsl_gdsc_is_enabled,
	.set_mode = kgsl_gdsc_set_mode,
};

static int kgsl_gdsc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config config = { .dev = dev, .of_node = dev->of_node };
	struct dev_pm_domain_list *domains = NULL;
	struct regulator_init_data *init_data;
	struct regulator_dev *rdev;
	struct kgsl_gdsc *gdsc;
	int ret;

	gdsc = devm_kzalloc(dev, sizeof(*gdsc), GFP_KERNEL);
	if (!gdsc)
		return -ENOMEM;

	/* A single domain is attached by the core, several are not */
	if (!dev->pm_domain) {
		ret = devm_pm_domain_attach_list(dev, NULL, &domains);
		if (ret < 0)
			return ret;
	}
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	gdsc->dev = dev;
	/*
	 * fw_devlink keeps the suppliers of an active device active, and kgsl stays
	 * active while the GPU is open. The CX domain would then never switch off
	 * with the regulator, so control it through a device without such links.
	 * GX (the one with a parent supply) is switched by the GMU, leave it alone.
	 */
	if (dev->pm_domain && !of_property_present(dev->of_node, "vin-supply")) {
		dev_pm_domain_detach(dev, true);
		gdsc->dev = dev_pm_domain_attach_by_id(dev, 0);
		if (IS_ERR_OR_NULL(gdsc->dev))
			return gdsc->dev ? PTR_ERR(gdsc->dev) : -ENODEV;
	}
	/* several domains are attached as virtual devices, ours is the first */
	gdsc->pd_dev = domains && domains->num_pds ? domains->pd_devs[0] : gdsc->dev;
	gdsc->desc.name = dev->of_node->name;
	gdsc->desc.ops = &kgsl_gdsc_ops;
	gdsc->desc.type = REGULATOR_VOLTAGE;
	gdsc->desc.owner = THIS_MODULE;
	if (of_property_present(dev->of_node, "vin-supply"))
		gdsc->desc.supply_name = "vin";
	config.driver_data = gdsc;
	init_data = of_get_regulator_init_data(dev, dev->of_node, &gdsc->desc);
	if (!init_data)
		return -ENOMEM;
	init_data->constraints.valid_ops_mask |= REGULATOR_CHANGE_MODE;
	init_data->constraints.valid_modes_mask |=
		REGULATOR_MODE_FAST | REGULATOR_MODE_NORMAL;
	config.init_data = init_data;

	rdev = devm_regulator_register(dev, &gdsc->desc, &config);
	return PTR_ERR_OR_ZERO(rdev);
}

static const struct of_device_id kgsl_gdsc_match[] = {
	{ .compatible = "spectra,gdsc-regulator" },
	{ }
};

static struct platform_driver kgsl_gdsc_driver = {
	.probe = kgsl_gdsc_probe,
	.driver = {
		.name = "kgsl-gdsc-regulator",
		.of_match_table = kgsl_gdsc_match,
	},
};
builtin_platform_driver(kgsl_gdsc_driver);
