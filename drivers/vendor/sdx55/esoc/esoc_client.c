// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2014, 2017-2019, The Linux Foundation. All rights reserved. */
#include <linux/of.h>

#include "esoc.h"

static DEFINE_MUTEX(sdx55_client_lock);
static struct sdx55_esoc *sdx55_modem;

int sdx55_esoc_publish(struct sdx55_esoc *esoc)
{
	int ret = 0;

	mutex_lock(&sdx55_client_lock);
	if (sdx55_modem)
		ret = -EBUSY;
	else
		sdx55_modem = esoc;
	mutex_unlock(&sdx55_client_lock);
	return ret;
}

void sdx55_esoc_unpublish(struct sdx55_esoc *esoc)
{
	mutex_lock(&sdx55_client_lock);
	if (sdx55_modem == esoc)
		sdx55_modem = NULL;
	mutex_unlock(&sdx55_client_lock);
}

/*
 * The modem did not take its boot loader. Called without esoc->lock, its owner
 * may be waiting for the caller.
 */
void sdx55_esoc_link_failed(void)
{
	mutex_lock(&sdx55_client_lock);
	if (sdx55_modem) {
		WRITE_ONCE(sdx55_modem->link_failed, true);
		wake_up_all(&sdx55_modem->wait);
	}
	mutex_unlock(&sdx55_client_lock);
}

static void sdx55_esoc_remove_client(void *data)
{
	struct sdx55_esoc *esoc = data;

	mutex_lock(&esoc->lock);
	esoc->hook = NULL;
	mutex_unlock(&esoc->lock);
	sdx55_esoc_put(esoc);
}

int devm_sdx55_esoc_register_client(struct device *dev,
				   struct device_node *endpoint,
				   struct sdx55_esoc_client_hook *hook)
{
	struct device_node *node;
	struct sdx55_esoc *esoc;
	int ret = -EPROBE_DEFER;

	if (!hook)
		return -EINVAL;

	node = of_parse_phandle(endpoint, "esoc-0", 0);
	if (!node)
		return -ENODEV;

	mutex_lock(&sdx55_client_lock);
	esoc = sdx55_modem;
	if (esoc && esoc->dev->of_node == node) {
		mutex_lock(&esoc->lock);
		if (esoc->dead) {
			ret = -ENODEV;
		} else if (esoc->hook) {
			ret = -EBUSY;
		} else {
			kref_get(&esoc->ref);
			esoc->hook = hook;
			if (esoc->powered && hook->esoc_link_power_on)
				hook->esoc_link_power_on(hook->priv, 0);
			ret = 0;
		}
		mutex_unlock(&esoc->lock);
	}
	mutex_unlock(&sdx55_client_lock);
	of_node_put(node);

	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, sdx55_esoc_remove_client, esoc);
}
