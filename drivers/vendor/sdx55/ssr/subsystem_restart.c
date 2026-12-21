// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2011-2019, The Linux Foundation. All rights reserved. */
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/module.h>

#include "../esoc/esoc.h"

static struct class *sdx55_ssr_class;
static dev_t sdx55_ssr_devt;

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "esoc0\n");
}
static DEVICE_ATTR_RO(name);

static struct attribute *sdx55_ssr_attrs[] = {
	&dev_attr_name.attr,
	NULL,
};
ATTRIBUTE_GROUPS(sdx55_ssr);

static const struct bus_type sdx55_ssr_bus = {
	.name = "msm_subsys",
	.dev_groups = sdx55_ssr_groups,
};

static int sdx55_ssr_open(struct inode *inode, struct file *file)
{
	struct sdx55_ssr *ssr = container_of(inode->i_cdev, struct sdx55_ssr, cdev);
	struct sdx55_esoc *esoc = container_of(ssr, struct sdx55_esoc, ssr);
	int ret;

	ret = mutex_lock_interruptible(&ssr->lock);
	if (ret)
		return ret;
	if (READ_ONCE(esoc->dead)) {
		ret = -ENODEV;
		goto unlock;
	}
	if (!ssr->online) {
		ret = sdx55_mdm_powerup(esoc, 0);
		if (ret)
			goto unlock;
		ssr->online = true;
	}
	ssr->users++;
	kref_get(&esoc->ref);
	file->private_data = esoc;
unlock:
	mutex_unlock(&ssr->lock);
	return ret;
}

static int sdx55_ssr_release(struct inode *inode, struct file *file)
{
	struct sdx55_esoc *esoc = file->private_data;
	struct sdx55_ssr *ssr = &esoc->ssr;
	int ret = 0;

	mutex_lock(&ssr->lock);
	if (--ssr->users == 0) {
		ssr->online = false;
		if (!READ_ONCE(esoc->dead)) {
			ret = sdx55_mdm_shutdown(esoc, ESOC_HOOK_MDM_DOWN);
			if (ret && ret != -ENODEV)
				dev_err(esoc->dev, "modem shutdown failed: %d\n", ret);
		}
	}
	mutex_unlock(&ssr->lock);
	sdx55_esoc_put(esoc);

	return ret;
}

static const struct file_operations sdx55_ssr_fops = {
	.owner = THIS_MODULE,
	.open = sdx55_ssr_open,
	.release = sdx55_ssr_release,
};

static void sdx55_ssr_restart(struct work_struct *work)
{
	struct sdx55_ssr *ssr = container_of(work, struct sdx55_ssr, restart_work);
	struct sdx55_esoc *esoc = container_of(ssr, struct sdx55_esoc, ssr);
	int ret;

	mutex_lock(&ssr->lock);
	if (ssr->online && !READ_ONCE(esoc->dead)) {
		ssr->online = false;
		ret = sdx55_mdm_shutdown(esoc, ESOC_HOOK_MDM_CRASH);
		if (!ret)
			ret = sdx55_mdm_powerup(esoc, ESOC_HOOK_MDM_CRASH);
		if (!ret)
			ssr->online = true;
		else if (ret != -ENODEV)
			dev_err(esoc->dev, "modem restart failed: %d\n", ret);
	}
	mutex_unlock(&ssr->lock);
}

static void sdx55_ssr_dev_release(struct device *dev)
{
	struct sdx55_ssr *ssr = container_of(dev, struct sdx55_ssr, dev);

	sdx55_esoc_put(container_of(ssr, struct sdx55_esoc, ssr));
}

static void sdx55_ssr_bus_dev_release(struct device *dev)
{
	struct sdx55_ssr *ssr = container_of(dev, struct sdx55_ssr, bus_dev);

	sdx55_esoc_put(container_of(ssr, struct sdx55_esoc, ssr));
}

int sdx55_ssr_register(struct sdx55_esoc *esoc)
{
	struct sdx55_ssr *ssr = &esoc->ssr;
	int ret;

	if (!sdx55_ssr_class)
		return -ENODEV;

	mutex_init(&ssr->lock);
	INIT_WORK(&ssr->restart_work, sdx55_ssr_restart);
	cdev_init(&ssr->cdev, &sdx55_ssr_fops);
	ssr->cdev.owner = THIS_MODULE;
	kref_get(&esoc->ref);
	device_initialize(&ssr->dev);
	ssr->dev.devt = sdx55_ssr_devt;
	ssr->dev.class = sdx55_ssr_class;
	ssr->dev.parent = esoc->dev;
	ssr->dev.release = sdx55_ssr_dev_release;
	ret = dev_set_name(&ssr->dev, "subsys_esoc0");
	if (!ret)
		ret = cdev_device_add(&ssr->cdev, &ssr->dev);
	if (ret)
		goto put_char_dev;

	kref_get(&esoc->ref);
	device_initialize(&ssr->bus_dev);
	ssr->bus_dev.parent = esoc->dev;
	ssr->bus_dev.bus = &sdx55_ssr_bus;
	ssr->bus_dev.release = sdx55_ssr_bus_dev_release;
	ret = dev_set_name(&ssr->bus_dev, "subsys0");
	if (!ret)
		ret = device_add(&ssr->bus_dev);
	if (!ret)
		return 0;

	put_device(&ssr->bus_dev);
	cdev_device_del(&ssr->cdev, &ssr->dev);
put_char_dev:
	sdx55_esoc_disconnect(esoc);
	put_device(&ssr->dev);
	return ret;
}

void sdx55_ssr_unregister(struct sdx55_esoc *esoc)
{
	struct sdx55_ssr *ssr = &esoc->ssr;

	device_unregister(&ssr->bus_dev);
	cdev_device_del(&ssr->cdev, &ssr->dev);
	cancel_work_sync(&ssr->restart_work);
	mutex_lock(&ssr->lock);
	ssr->online = false;
	mutex_unlock(&ssr->lock);
	put_device(&ssr->dev);
}

static int __init sdx55_ssr_init(void)
{
	struct class *class;
	int ret;

	class = class_create("subsys");
	if (IS_ERR(class))
		return PTR_ERR(class);

	ret = alloc_chrdev_region(&sdx55_ssr_devt, 0, 1, "subsys");
	if (ret)
		goto destroy_class;
	ret = bus_register(&sdx55_ssr_bus);
	if (ret)
		goto unregister_devt;

	sdx55_ssr_class = class;
	return 0;

unregister_devt:
	unregister_chrdev_region(sdx55_ssr_devt, 1);
destroy_class:
	class_destroy(class);
	return ret;
}
subsys_initcall(sdx55_ssr_init);
