// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2013-2015, 2017-2018, The Linux Foundation. All rights reserved. */
#include <linux/slab.h>
#include <linux/init.h>

#include "esoc.h"

static ssize_t esoc_name_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	return sysfs_emit(buf, "SDX55M");
}
static DEVICE_ATTR_RO(esoc_name);

static ssize_t esoc_link_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	return sysfs_emit(buf, "PCIe");
}
static DEVICE_ATTR_RO(esoc_link);

static ssize_t esoc_link_info_show(struct device *dev, struct device_attribute *attr,
				   char *buf)
{
	struct sdx55_esoc *esoc = container_of(dev, struct sdx55_esoc, clink);

	return sysfs_emit(buf, "%s", esoc->link_info);
}
static DEVICE_ATTR_RO(esoc_link_info);

static struct attribute *sdx55_esoc_attrs[] = {
	&dev_attr_esoc_name.attr,
	&dev_attr_esoc_link.attr,
	&dev_attr_esoc_link_info.attr,
	NULL,
};
ATTRIBUTE_GROUPS(sdx55_esoc);

static const struct bus_type sdx55_esoc_bus = {
	.name = "esoc",
	.dev_groups = sdx55_esoc_groups,
};

static int __init sdx55_esoc_bus_init(void)
{
	return bus_register(&sdx55_esoc_bus);
}
subsys_initcall(sdx55_esoc_bus_init);

static void sdx55_esoc_release_clink(struct device *dev)
{
	sdx55_esoc_put(container_of(dev, struct sdx55_esoc, clink));
}

int sdx55_esoc_add_clink(struct sdx55_esoc *esoc)
{
	struct device *dev = &esoc->clink;
	int ret;

	kref_get(&esoc->ref);
	device_initialize(dev);
	dev->bus = &sdx55_esoc_bus;
	dev->parent = esoc->dev;
	dev->release = sdx55_esoc_release_clink;
	ret = dev_set_name(dev, "esoc0");
	if (!ret)
		ret = device_add(dev);
	if (ret)
		put_device(dev);

	return ret;
}

void sdx55_esoc_del_clink(struct sdx55_esoc *esoc)
{
	device_unregister(&esoc->clink);
}

static void sdx55_esoc_free(struct kref *ref)
{
	struct sdx55_esoc *esoc = container_of(ref, struct sdx55_esoc, ref);

	kfree(esoc);
}

void sdx55_esoc_put(struct sdx55_esoc *esoc)
{
	kref_put(&esoc->ref, sdx55_esoc_free);
}

void sdx55_esoc_disconnect(struct sdx55_esoc *esoc)
{
	mutex_lock(&esoc->lock);
	WRITE_ONCE(esoc->dead, true);
	mutex_unlock(&esoc->lock);
	wake_up_all(&esoc->wait);
}

int sdx55_esoc_queue_request(struct sdx55_esoc *esoc, enum esoc_req request)
{
	lockdep_assert_held(&esoc->lock);

	if (!esoc->req_engine)
		return -ENOTCONN;
	if (!kfifo_put(&esoc->requests, request))
		return -ENOSPC;

	wake_up_all(&esoc->wait);
	return 0;
}
