/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2014, 2017-2019, The Linux Foundation. All rights reserved. */
#ifndef SDX55_ESOC_CLIENT_H
#define SDX55_ESOC_CLIENT_H

#include <linux/device.h>
#include "esoc_ctrl.h"

#define ESOC_HOOK_MDM_CRASH	0x0001
#define ESOC_HOOK_MDM_DOWN	0x0002

struct device_node;
struct sdx55_esoc;

struct sdx55_esoc_client_hook {
	void *priv;
	bool (*esoc_link_sbl_ready)(void *priv);
	int (*esoc_link_power_on)(void *priv, unsigned int flags);
	void (*esoc_link_power_off)(void *priv, unsigned int flags);
	u64 (*esoc_link_get_id)(void *priv);
	void (*esoc_link_mdm_crash)(void *priv);
};

void sdx55_esoc_link_failed(void);
int devm_sdx55_esoc_register_client(struct device *dev,
				   struct device_node *endpoint,
				   struct sdx55_esoc_client_hook *hook);

#endif
