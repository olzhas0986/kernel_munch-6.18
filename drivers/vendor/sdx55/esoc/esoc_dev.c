// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2013-2014, 2017-2018, The Linux Foundation. All rights reserved. */
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#include "../ssr/subsystem_notif.h"
#include "esoc.h"

static struct class *sdx55_esoc_class;
static dev_t sdx55_esoc_devt;

static long sdx55_esoc_wait(struct sdx55_esoc *esoc, struct file *file,
			   bool request, u32 __user *arg)
{
	u32 value;
	int ret;

	for (;;) {
		ret = wait_event_interruptible(esoc->wait, READ_ONCE(esoc->dead) ||
			(request ? !kfifo_is_empty(&esoc->requests) :
				   !kfifo_is_empty(&esoc->events)));
		if (ret)
			return ret;

		mutex_lock(&esoc->lock);
		if (esoc->dead) {
			ret = -ENODEV;
		} else if (request && esoc->req_engine != file) {
			ret = -EACCES;
		} else {
			ret = request ? kfifo_get(&esoc->requests, &value) :
					kfifo_get(&esoc->events, &value);
		}
		mutex_unlock(&esoc->lock);
		if (ret)
			break;
	}

	if (ret < 0)
		return ret;
	if (put_user(value, arg))
		return -EFAULT;

	return sizeof(value);
}

static long sdx55_esoc_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg)
{
	struct sdx55_esoc *esoc = file->private_data;
	struct esoc_link_data link;
	u32 __user *user = (u32 __user *)arg;
	u32 value = 0;
	int ret = 0;

	switch (cmd) {
	case ESOC_NOTIFY:
	case ESOC_SET_BOOT_FAIL_ACT:
	case ESOC_SET_N_PON_TRIES:
		if (get_user(value, user))
			return -EFAULT;
		break;
	case ESOC_GET_LINK_ID:
		if (copy_from_user(&link, user, sizeof(link)))
			return -EFAULT;
		break;
	}

	mutex_lock(&esoc->lock);
	if (esoc->dead) {
		ret = -ENODEV;
		goto unlock;
	}

	switch (cmd) {
	case ESOC_REG_REQ_ENG:
		if (esoc->req_engine) {
			ret = -EBUSY;
			break;
		}
		esoc->req_engine = file;
		sdx55_ssr_event(esoc, ESOC_REQ_ENG_ON);
		break;
	case ESOC_REG_CMD_ENG:
		/* SSR owns the modem command engine, as in the donor. */
		ret = -EBUSY;
		break;
	case ESOC_CMD_EXE:
		ret = -EACCES;
		break;
	case ESOC_WAIT_FOR_REQ:
		if (esoc->req_engine != file) {
			ret = -EACCES;
			break;
		}
		mutex_unlock(&esoc->lock);
		return sdx55_esoc_wait(esoc, file, true, user);
	case ESOC_WAIT_FOR_CRASH:
		mutex_unlock(&esoc->lock);
		return sdx55_esoc_wait(esoc, file, false, user);
	case ESOC_NOTIFY:
		ret = sdx55_esoc_notify(esoc, value);
		break;
	case ESOC_GET_STATUS:
	case ESOC_GET_ERR_FATAL:
		ret = gpiod_get_value_cansleep(cmd == ESOC_GET_STATUS ?
					      esoc->mdm_status : esoc->mdm_errfatal);
		if (ret >= 0) {
			value = ret;
			ret = 0;
		}
		break;
	case ESOC_GET_LINK_ID:
		if (link.prio != ESOC_MHI_HOOK || !esoc->hook ||
		    !esoc->hook->esoc_link_get_id) {
			ret = -EINVAL;
			break;
		}
		link.link_id = esoc->hook->esoc_link_get_id(esoc->hook->priv);
		break;
	case ESOC_SET_BOOT_FAIL_ACT:
		if (value >= BOOT_FAIL_ACTION_LAST)
			ret = -EINVAL;
		else
			esoc->boot_fail_action = value == BOOT_FAIL_ACTION_PANIC ?
						 BOOT_FAIL_ACTION_NOP : value;
		break;
	case ESOC_SET_N_PON_TRIES:
		esoc->boot_retries = value;
		break;
	default:
		ret = -EINVAL;
	}
unlock:
	mutex_unlock(&esoc->lock);
	if (ret)
		return ret;

	switch (cmd) {
	case ESOC_GET_STATUS:
	case ESOC_GET_ERR_FATAL:
		return put_user(value, user);
	case ESOC_GET_LINK_ID:
		return copy_to_user(user, &link, sizeof(link)) ? -EFAULT : 0;
	default:
		return 0;
	}
}

static int sdx55_esoc_open(struct inode *inode, struct file *file)
{
	struct sdx55_esoc *esoc =
		container_of(inode->i_cdev, struct sdx55_esoc, cdev);

	mutex_lock(&esoc->lock);
	if (esoc->dead) {
		mutex_unlock(&esoc->lock);
		return -ENODEV;
	}
	kref_get(&esoc->ref);
	file->private_data = esoc;
	mutex_unlock(&esoc->lock);
	return 0;
}

static int sdx55_esoc_release(struct inode *inode, struct file *file)
{
	struct sdx55_esoc *esoc = file->private_data;

	mutex_lock(&esoc->lock);
	if (esoc->req_engine == file) {
		esoc->req_engine = NULL;
		kfifo_reset(&esoc->requests);
		kfifo_reset(&esoc->events);
		if (!esoc->dead)
			sdx55_ssr_event(esoc, ESOC_REQ_ENG_OFF);
	}
	mutex_unlock(&esoc->lock);
	sdx55_esoc_put(esoc);
	return 0;
}

static const struct file_operations sdx55_esoc_fops = {
	.owner = THIS_MODULE,
	.open = sdx55_esoc_open,
	.release = sdx55_esoc_release,
	.unlocked_ioctl = sdx55_esoc_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static void sdx55_esoc_chrdev_release(struct device *dev)
{
	sdx55_esoc_put(container_of(dev, struct sdx55_esoc, chrdev));
}

int sdx55_esoc_register_dev(struct sdx55_esoc *esoc)
{
	struct device *dev = &esoc->chrdev;
	int ret;

	if (!sdx55_esoc_class)
		return -ENODEV;

	cdev_init(&esoc->cdev, &sdx55_esoc_fops);
	esoc->cdev.owner = THIS_MODULE;
	kref_get(&esoc->ref);
	device_initialize(dev);
	dev->devt = sdx55_esoc_devt;
	dev->class = sdx55_esoc_class;
	dev->parent = &esoc->clink;
	dev->release = sdx55_esoc_chrdev_release;
	ret = dev_set_name(dev, "esoc-0");
	if (!ret)
		ret = cdev_device_add(&esoc->cdev, dev);
	if (ret) {
		sdx55_esoc_disconnect(esoc);
		put_device(dev);
	}
	return ret;
}

void sdx55_esoc_unregister_dev(struct sdx55_esoc *esoc)
{
	cdev_device_del(&esoc->cdev, &esoc->chrdev);
	put_device(&esoc->chrdev);
}

static int __init sdx55_esoc_dev_init(void)
{
	struct class *class;
	int ret;

	class = class_create("esoc-dev");
	if (IS_ERR(class))
		return PTR_ERR(class);

	ret = alloc_chrdev_region(&sdx55_esoc_devt, 0, 1, "esoc");
	if (ret) {
		class_destroy(class);
		return ret;
	}

	sdx55_esoc_class = class;
	return 0;
}
subsys_initcall(sdx55_esoc_dev_init);
