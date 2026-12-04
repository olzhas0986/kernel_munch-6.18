// SPDX-License-Identifier: GPL-2.0
/*
 * Power-on sequence for the external SDX55M modem of Xiaomi phones
 *
 * The modem does not start from the state it has after power-up: it needs a
 * warm reset through its PMIC first. This is a supply of the PCIe controller
 * of the modem, so it runs right before the link comes up.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

#define PON_SW_RST_S2_CTL	0x62
#define PON_SW_RST_S2_CTL2	0x63
#define PON_SW_RST_GO		0x64

#define PON_RESET_EN		BIT(7)
#define PON_SW_RST_GO_VAL	0xa5
#define PON_TYPE_WARM_RESET	0x01

struct sdx55_mdm {
	struct device *dev;
	struct regmap *map;
	u32 base;
	struct gpio_desc *status;
	bool on;
};

static int sdx55_mdm_warm_reset(struct sdx55_mdm *m)
{
	int ret;

	ret = regmap_write(m->map, m->base + PON_SW_RST_S2_CTL2, 0);
	if (ret)
		return ret;
	/* At least 10 sleep clock cycles */
	usleep_range(500, 600);

	ret = regmap_write(m->map, m->base + PON_SW_RST_S2_CTL,
			   PON_TYPE_WARM_RESET);
	if (ret)
		return ret;

	ret = regmap_write(m->map, m->base + PON_SW_RST_S2_CTL2, PON_RESET_EN);
	if (ret)
		return ret;
	usleep_range(500, 600);

	return regmap_write(m->map, m->base + PON_SW_RST_GO, PON_SW_RST_GO_VAL);
}

static int sdx55_mdm_enable(struct regulator_dev *rdev)
{
	struct sdx55_mdm *m = rdev_get_drvdata(rdev);
	int ret;

	gpiod_set_value_cansleep(m->status, 0);

	ret = sdx55_mdm_warm_reset(m);
	if (ret) {
		dev_err(m->dev, "modem PMIC warm reset failed: %d\n", ret);
		return ret;
	}
	msleep(150);

	gpiod_set_value_cansleep(m->status, 1);
	m->on = true;

	return 0;
}

static int sdx55_mdm_disable(struct regulator_dev *rdev)
{
	struct sdx55_mdm *m = rdev_get_drvdata(rdev);

	gpiod_set_value_cansleep(m->status, 0);
	m->on = false;

	return 0;
}

static int sdx55_mdm_is_enabled(struct regulator_dev *rdev)
{
	struct sdx55_mdm *m = rdev_get_drvdata(rdev);

	return m->on;
}

static const struct regulator_ops sdx55_mdm_ops = {
	.enable = sdx55_mdm_enable,
	.disable = sdx55_mdm_disable,
	.is_enabled = sdx55_mdm_is_enabled,
};

static const struct regulator_desc sdx55_mdm_desc = {
	.name = "sdx55-power",
	.ops = &sdx55_mdm_ops,
	.type = REGULATOR_VOLTAGE,
	.owner = THIS_MODULE,
};

static int sdx55_mdm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config cfg = {};
	struct regulator_dev *rdev;
	struct sdx55_mdm *m;
	int ret;

	m = devm_kzalloc_obj(dev, *m);
	if (!m)
		return -ENOMEM;
	m->dev = dev;

	m->map = dev_get_regmap(dev->parent, NULL);
	if (!m->map)
		return dev_err_probe(dev, -ENODEV, "no PMIC regmap\n");

	ret = device_property_read_u32(dev, "reg", &m->base);
	if (ret)
		return dev_err_probe(dev, ret, "no PON base address\n");

	m->status = devm_gpiod_get(dev, "ap2mdm-status", GPIOD_OUT_LOW);
	if (IS_ERR(m->status))
		return dev_err_probe(dev, PTR_ERR(m->status),
				     "no AP2MDM_STATUS GPIO\n");

	cfg.dev = dev;
	cfg.of_node = dev->of_node;
	cfg.driver_data = m;
	cfg.init_data = of_get_regulator_init_data(dev, dev->of_node,
						   &sdx55_mdm_desc);
	if (!cfg.init_data)
		return -ENOMEM;

	rdev = devm_regulator_register(dev, &sdx55_mdm_desc, &cfg);
	if (IS_ERR(rdev))
		return dev_err_probe(dev, PTR_ERR(rdev),
				     "cannot register the modem supply\n");

	return 0;
}

static const struct of_device_id sdx55_mdm_of_match[] = {
	{ .compatible = "xiaomi,sdx55-power" },
	{ }
};
MODULE_DEVICE_TABLE(of, sdx55_mdm_of_match);

static struct platform_driver sdx55_mdm_driver = {
	.probe = sdx55_mdm_probe,
	.driver = {
		.name = "xiaomi-sdx55-power",
		.of_match_table = sdx55_mdm_of_match,
	},
};
module_platform_driver(sdx55_mdm_driver);

MODULE_DESCRIPTION("Xiaomi SDX55M modem power-on sequence");
MODULE_LICENSE("GPL");
