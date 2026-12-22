// SPDX-License-Identifier: GPL-2.0-only
/*
 * /dev/rmnet_ctrl: the QMI control channel of a PC that uses the modem over
 * USB (gsi.rmnet on msm-4.19). That USB function needs the IPA and is not
 * ported. The vendor's qti daemon opens the node at boot, waits in read() for
 * a PC, and is restarted every 10 seconds without the node.
 */

#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/poll.h>
#include <linux/wait.h>

static DECLARE_WAIT_QUEUE_HEAD(rmnet_ctrl_wq);

/* No PC ever connects */
static ssize_t rmnet_ctrl_read(struct file *file, char __user *buf,
			       size_t count, loff_t *pos)
{
	if (file->f_flags & O_NONBLOCK)
		return -EAGAIN;
	return wait_event_interruptible(rmnet_ctrl_wq, false);
}

/* As msm-4.19 without a cable */
static ssize_t rmnet_ctrl_write(struct file *file, const char __user *buf,
				size_t count, loff_t *pos)
{
	return -ECONNRESET;
}

static long rmnet_ctrl_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	return -ECONNRESET;
}

static __poll_t rmnet_ctrl_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &rmnet_ctrl_wq, wait);
	return 0;
}

static const struct file_operations rmnet_ctrl_fops = {
	.owner = THIS_MODULE,
	.read = rmnet_ctrl_read,
	.write = rmnet_ctrl_write,
	.unlocked_ioctl = rmnet_ctrl_ioctl,
	.compat_ioctl = rmnet_ctrl_ioctl,
	.poll = rmnet_ctrl_poll,
};

static struct miscdevice rmnet_ctrl_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "rmnet_ctrl",
	.fops = &rmnet_ctrl_fops,
};
builtin_misc_device(rmnet_ctrl_dev);
