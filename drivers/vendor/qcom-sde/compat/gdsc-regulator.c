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

struct spectra_gdsc {
	struct regulator_desc desc;
	struct device *dev;
	struct device *pd_dev;
	bool enabled;
};

static int spectra_gdsc_enable(struct regulator_dev *rdev)
{
	struct spectra_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = pm_runtime_resume_and_get(gdsc->dev);

	if (!ret)
		gdsc->enabled = true;
	return ret;
}

static int spectra_gdsc_disable(struct regulator_dev *rdev)
{
	struct spectra_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = pm_runtime_put_sync(gdsc->dev);

	gdsc->enabled = false;
	return ret < 0 ? ret : 0;
}

static int spectra_gdsc_is_enabled(struct regulator_dev *rdev)
{
	struct spectra_gdsc *gdsc = rdev_get_drvdata(rdev);

	return gdsc->enabled;
}

/*
 * The stack takes IPE and BPS back from hardware control before it touches their
 * clocks (NORMAL), and hands them over once they run (FAST). Under hardware
 * control the domain may be off, and a register access then hangs the SoC.
 * The other camera domains have no such mode.
 */
static int spectra_gdsc_set_mode(struct regulator_dev *rdev, unsigned int mode)
{
	struct spectra_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret = dev_pm_genpd_set_hwmode(gdsc->pd_dev,
					  mode == REGULATOR_MODE_FAST);

	return ret == -EOPNOTSUPP ? 0 : ret;
}

static const struct regulator_ops spectra_gdsc_ops = {
	.enable = spectra_gdsc_enable,
	.disable = spectra_gdsc_disable,
	.is_enabled = spectra_gdsc_is_enabled,
	.set_mode = spectra_gdsc_set_mode,
};

static int spectra_gdsc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config config = { .dev = dev, .of_node = dev->of_node };
	struct dev_pm_domain_list *domains = NULL;
	struct regulator_init_data *init_data;
	struct regulator_dev *rdev;
	struct spectra_gdsc *gdsc;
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
	/* several domains are attached as virtual devices, ours is the first */
	gdsc->pd_dev = domains && domains->num_pds ? domains->pd_devs[0] : dev;
	gdsc->desc.name = dev->of_node->name;
	gdsc->desc.ops = &spectra_gdsc_ops;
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

static const struct of_device_id spectra_gdsc_match[] = {
	{ .compatible = "spectra,gdsc-regulator" },
	{ }
};

static struct platform_driver spectra_gdsc_driver = {
	.probe = spectra_gdsc_probe,
	.driver = {
		.name = "spectra-gdsc-regulator",
		.of_match_table = spectra_gdsc_match,
	},
};
builtin_platform_driver(spectra_gdsc_driver);
