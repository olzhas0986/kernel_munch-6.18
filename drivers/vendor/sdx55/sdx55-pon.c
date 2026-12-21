// SPDX-License-Identifier: GPL-2.0-only
/* Reset sequence from the downstream Qualcomm QPNP PON driver. */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/spmi.h>

#include "esoc/esoc-mdm.h"

#define SDX55_PON_USID		8
#define SDX55_PON_BASE		0x800
#define SDX55_PON_RESET_TYPE	(SDX55_PON_BASE + 0x62)
#define SDX55_PON_RESET_ENABLE	(SDX55_PON_BASE + 0x63)
#define SDX55_PON_RESET_GO	(SDX55_PON_BASE + 0x64)
#define SDX55_PON_WARM_RESET	0x01
#define SDX55_PON_RESET_EN	BIT(7)
#define SDX55_PON_GO		0xa5

int sdx55_pon_reset(struct spmi_device *pon)
{
	const u8 disable = 0, warm = SDX55_PON_WARM_RESET;
	const u8 enable = SDX55_PON_RESET_EN, go = SDX55_PON_GO;
	int ret;

	ret = spmi_ext_register_writel(pon, SDX55_PON_RESET_ENABLE, &disable, 1);
	if (ret)
		return ret;

	/* Allow at least ten sleep-clock cycles before changing the type. */
	fsleep(500);
	ret = spmi_ext_register_writel(pon, SDX55_PON_RESET_TYPE, &warm, 1);
	if (ret)
		return ret;

	ret = spmi_ext_register_writel(pon, SDX55_PON_RESET_ENABLE, &enable, 1);
	if (ret)
		return ret;

	fsleep(500);
	return spmi_ext_register_writel(pon, SDX55_PON_RESET_GO, &go, 1);
}

static int sdx55_pon_probe(struct spmi_device *pon)
{
	u32 base;
	int ret;

	ret = of_property_read_u32(pon->dev.of_node, "qcom,pon-base", &base);
	if (ret)
		return ret;

	if (pon->usid != SDX55_PON_USID || base != SDX55_PON_BASE)
		return dev_err_probe(&pon->dev, -EINVAL, "invalid modem PON address\n");

	spmi_device_set_drvdata(pon, pon);
	return 0;
}

static void sdx55_pon_remove(struct spmi_device *pon)
{
	spmi_device_set_drvdata(pon, NULL);
}

static const struct of_device_id sdx55_pon_of_match[] = {
	{ .compatible = "qcom,sdx55-modem-pon" },
	{ }
};
MODULE_DEVICE_TABLE(of, sdx55_pon_of_match);

static struct spmi_driver sdx55_pon_driver = {
	.probe = sdx55_pon_probe,
	.remove = sdx55_pon_remove,
	.driver = {
		.name = "sdx55-modem-pon",
		.of_match_table = sdx55_pon_of_match,
	},
};
module_spmi_driver(sdx55_pon_driver);

MODULE_LICENSE("GPL");
