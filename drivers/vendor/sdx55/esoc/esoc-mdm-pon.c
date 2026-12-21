// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2015-2019, The Linux Foundation. All rights reserved. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>

#include "esoc-mdm.h"

int sdx55_mdm_first_power_on(struct sdx55_esoc *esoc, bool reset)
{
	int ret;

	ret = gpiod_set_value_cansleep(esoc->ap_errfatal, 0);
	if (ret)
		return ret;
	if (reset) {
		ret = sdx55_pon_reset(esoc->pon);
		if (ret)
			return ret;
	}

	esoc->powered = true;
	if (reset)
		msleep(150);
	ret = gpiod_set_value_cansleep(esoc->ap_status, 1);
	if (ret)
		return ret;
	return sdx55_esoc_queue_request(esoc, ESOC_REQ_IMG);
}

int sdx55_mdm_power_down(struct sdx55_esoc *esoc)
{
	int gpio_ret, reset_ret;

	gpio_ret = gpiod_set_value_cansleep(esoc->ap_status, 0);
	reset_ret = sdx55_pon_reset(esoc->pon);
	return reset_ret ?: gpio_ret;
}
