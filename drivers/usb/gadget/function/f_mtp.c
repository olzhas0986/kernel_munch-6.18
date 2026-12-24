// SPDX-License-Identifier: GPL-2.0
/*
 * MTP function behind the character device /dev/mtp_usb
 *
 * Copyright (C) 2010 Google, Inc.
 * Author: Mike Lockwood <lockwood@android.com>
 *
 * Android serves MTP through FunctionFS these days, TWRP needs this device.
 */

#include <linux/bitops.h>
#include <linux/configfs.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/usb/composite.h>
#include <uapi/linux/usb/f_mtp.h>
#include <linux/wait.h>

#include "configfs.h"

#define MTP_BUFFER_SIZE			SZ_256K
#define MTP_EVENT_SIZE			28
#define MTP_TX_REQS			8
#define MTP_RX_REQS			2
#define MTP_EVENT_REQS			5

/* the size in a data header or a file range if the real one does not fit */
#define MTP_SIZE_UNKNOWN		0xffffffffU

/* class requests */
#define MTP_REQ_CANCEL			0x64
#define MTP_REQ_GET_DEVICE_STATUS	0x67

/* answers to MTP_REQ_GET_DEVICE_STATUS */
#define MTP_RESPONSE_OK			0x2001
#define MTP_RESPONSE_DEVICE_BUSY	0x2019

#define MTP_CONTAINER_DATA		2

struct mtp_device_status {
	__le16 length;
	__le16 code;
};

struct mtp_data_header {
	__le32 length;		/* with this header */
	__le16 type;
	__le16 command;
	__le32 transaction_id;
};

enum mtp_state {
	MTP_OFFLINE,		/* no host */
	MTP_READY,
	MTP_BUSY,		/* in a bulk transfer */
	MTP_CANCELED,		/* by the host, user space does not know yet */
	MTP_ERROR,		/* the bulk transfer failed */
};

struct mtp_dev {
	struct usb_function_instance func_inst;
	struct usb_function function;
	struct miscdevice misc;
	struct kref kref;
	unsigned long opened;

	struct config_group *interf_group;
	struct usb_os_desc os_desc;
	struct usb_os_desc_table os_desc_table;
	char ext_compat_id[16];

	/* held during a transfer, so that unbind waits for its end */
	struct mutex bulk_lock;
	struct mutex event_lock;

	bool linked;
	u8 interface;
	struct usb_ep *ep_in;
	struct usb_ep *ep_out;
	struct usb_ep *ep_event;
	struct usb_request *rx_req[MTP_RX_REQS];
	bool rx_done;

	spinlock_t lock;	/* for the state and the two lists */
	enum mtp_state state;
	struct list_head tx_idle;
	struct list_head event_idle;

	wait_queue_head_t read_wq;
	wait_queue_head_t write_wq;
	wait_queue_head_t event_wq;
};

/* the name of the character device is fixed, so there can be only one */
static unsigned long mtp_in_use;

static struct usb_interface_descriptor mtp_interface_desc = {
	.bLength		= USB_DT_INTERFACE_SIZE,
	.bDescriptorType	= USB_DT_INTERFACE,
	.bNumEndpoints		= 3,
	.bInterfaceClass	= USB_CLASS_VENDOR_SPEC,
	.bInterfaceSubClass	= USB_SUBCLASS_VENDOR_SPEC,
};

static struct usb_endpoint_descriptor mtp_fs_in_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bEndpointAddress	= USB_DIR_IN,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
};

static struct usb_endpoint_descriptor mtp_fs_out_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bEndpointAddress	= USB_DIR_OUT,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
};

static struct usb_endpoint_descriptor mtp_hs_in_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize		= cpu_to_le16(512),
};

static struct usb_endpoint_descriptor mtp_hs_out_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize		= cpu_to_le16(512),
};

static struct usb_endpoint_descriptor mtp_ss_in_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize		= cpu_to_le16(1024),
};

static struct usb_endpoint_descriptor mtp_ss_out_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bmAttributes		= USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize		= cpu_to_le16(1024),
};

static struct usb_ss_ep_comp_descriptor mtp_ss_bulk_comp_desc = {
	.bLength		= USB_DT_SS_EP_COMP_SIZE,
	.bDescriptorType	= USB_DT_SS_ENDPOINT_COMP,
	.bMaxBurst		= 15,
};

static struct usb_endpoint_descriptor mtp_event_desc = {
	.bLength		= USB_DT_ENDPOINT_SIZE,
	.bDescriptorType	= USB_DT_ENDPOINT,
	.bEndpointAddress	= USB_DIR_IN,
	.bmAttributes		= USB_ENDPOINT_XFER_INT,
	.wMaxPacketSize		= cpu_to_le16(MTP_EVENT_SIZE),
	.bInterval		= 6,
};

static struct usb_ss_ep_comp_descriptor mtp_ss_event_comp_desc = {
	.bLength		= USB_DT_SS_EP_COMP_SIZE,
	.bDescriptorType	= USB_DT_SS_ENDPOINT_COMP,
	.wBytesPerInterval	= cpu_to_le16(MTP_EVENT_SIZE),
};

static struct usb_descriptor_header *mtp_fs_descs[] = {
	(struct usb_descriptor_header *)&mtp_interface_desc,
	(struct usb_descriptor_header *)&mtp_fs_in_desc,
	(struct usb_descriptor_header *)&mtp_fs_out_desc,
	(struct usb_descriptor_header *)&mtp_event_desc,
	NULL,
};

static struct usb_descriptor_header *mtp_hs_descs[] = {
	(struct usb_descriptor_header *)&mtp_interface_desc,
	(struct usb_descriptor_header *)&mtp_hs_in_desc,
	(struct usb_descriptor_header *)&mtp_hs_out_desc,
	(struct usb_descriptor_header *)&mtp_event_desc,
	NULL,
};

static struct usb_descriptor_header *mtp_ss_descs[] = {
	(struct usb_descriptor_header *)&mtp_interface_desc,
	(struct usb_descriptor_header *)&mtp_ss_in_desc,
	(struct usb_descriptor_header *)&mtp_ss_bulk_comp_desc,
	(struct usb_descriptor_header *)&mtp_ss_out_desc,
	(struct usb_descriptor_header *)&mtp_ss_bulk_comp_desc,
	(struct usb_descriptor_header *)&mtp_event_desc,
	(struct usb_descriptor_header *)&mtp_ss_event_comp_desc,
	NULL,
};

static struct usb_string mtp_string_defs[] = {
	{ .s = "MTP" },		/* hosts look for this name */
	{ }
};

static struct usb_gadget_strings mtp_string_table = {
	.language		= 0x0409,	/* en-us */
	.strings		= mtp_string_defs,
};

static struct usb_gadget_strings *mtp_strings[] = {
	&mtp_string_table,
	NULL,
};

static inline struct mtp_dev *func_to_mtp(struct usb_function *f)
{
	return container_of(f, struct mtp_dev, function);
}

static inline struct mtp_dev *inst_to_mtp(struct usb_function_instance *fi)
{
	return container_of(fi, struct mtp_dev, func_inst);
}

static void mtp_release_dev(struct kref *kref)
{
	kfree(container_of(kref, struct mtp_dev, kref));
}

/* Requests */

static void mtp_req_put(struct mtp_dev *dev, struct list_head *head,
			struct usb_request *req)
{
	unsigned long flags;

	spin_lock_irqsave(&dev->lock, flags);
	list_add_tail(&req->list, head);
	spin_unlock_irqrestore(&dev->lock, flags);
}

static struct usb_request *mtp_req_get(struct mtp_dev *dev,
				       struct list_head *head)
{
	struct usb_request *req;
	unsigned long flags;

	spin_lock_irqsave(&dev->lock, flags);
	req = list_first_entry_or_null(head, struct usb_request, list);
	if (req)
		list_del(&req->list);
	spin_unlock_irqrestore(&dev->lock, flags);

	return req;
}

static void mtp_bulk_done(struct mtp_dev *dev, struct usb_request *req)
{
	unsigned long flags;

	spin_lock_irqsave(&dev->lock, flags);
	if (req->status && dev->state == MTP_BUSY)
		dev->state = MTP_ERROR;
	spin_unlock_irqrestore(&dev->lock, flags);
}

static void mtp_complete_in(struct usb_ep *ep, struct usb_request *req)
{
	struct mtp_dev *dev = req->context;

	mtp_bulk_done(dev, req);
	mtp_req_put(dev, &dev->tx_idle, req);
	wake_up(&dev->write_wq);
}

static void mtp_complete_out(struct usb_ep *ep, struct usb_request *req)
{
	struct mtp_dev *dev = req->context;

	mtp_bulk_done(dev, req);
	/* whoever sees this flag also sees the result in the request */
	smp_store_release(&dev->rx_done, true);
	wake_up(&dev->read_wq);
}

static void mtp_complete_event(struct usb_ep *ep, struct usb_request *req)
{
	struct mtp_dev *dev = req->context;

	mtp_req_put(dev, &dev->event_idle, req);
	wake_up(&dev->event_wq);
}

static struct usb_request *mtp_request_new(struct mtp_dev *dev,
					   struct usb_ep *ep, size_t size,
					   void (*complete)(struct usb_ep *ep,
							    struct usb_request *req))
{
	struct usb_request *req = usb_ep_alloc_request(ep, GFP_KERNEL);

	if (!req)
		return NULL;

	req->buf = kmalloc(size, GFP_KERNEL);
	if (!req->buf) {
		usb_ep_free_request(ep, req);
		return NULL;
	}
	req->context = dev;
	req->complete = complete;

	return req;
}

static void mtp_request_free(struct usb_ep *ep, struct usb_request *req)
{
	if (!req)
		return;

	kfree(req->buf);
	usb_ep_free_request(ep, req);
}

static void mtp_free_requests(struct mtp_dev *dev)
{
	struct usb_request *req;
	int i;

	while ((req = mtp_req_get(dev, &dev->tx_idle)))
		mtp_request_free(dev->ep_in, req);
	while ((req = mtp_req_get(dev, &dev->event_idle)))
		mtp_request_free(dev->ep_event, req);
	for (i = 0; i < MTP_RX_REQS; i++) {
		mtp_request_free(dev->ep_out, dev->rx_req[i]);
		dev->rx_req[i] = NULL;
	}
}

static int mtp_alloc_requests(struct mtp_dev *dev)
{
	struct usb_request *req;
	int i;

	for (i = 0; i < MTP_TX_REQS; i++) {
		req = mtp_request_new(dev, dev->ep_in, MTP_BUFFER_SIZE,
				      mtp_complete_in);
		if (!req)
			goto fail;
		mtp_req_put(dev, &dev->tx_idle, req);
	}
	for (i = 0; i < MTP_EVENT_REQS; i++) {
		req = mtp_request_new(dev, dev->ep_event, MTP_EVENT_SIZE,
				      mtp_complete_event);
		if (!req)
			goto fail;
		mtp_req_put(dev, &dev->event_idle, req);
	}
	for (i = 0; i < MTP_RX_REQS; i++) {
		dev->rx_req[i] = mtp_request_new(dev, dev->ep_out,
						 MTP_BUFFER_SIZE,
						 mtp_complete_out);
		if (!dev->rx_req[i])
			goto fail;
	}

	return 0;

fail:
	mtp_free_requests(dev);
	return -ENOMEM;
}

/* Bulk transfers */

static int mtp_begin(struct mtp_dev *dev)
{
	int ret;

	ret = mutex_lock_interruptible(&dev->bulk_lock);
	if (ret)
		return ret;

	spin_lock_irq(&dev->lock);
	if (dev->state == MTP_CANCELED) {
		/* the server skips its response when it sees this */
		dev->state = MTP_READY;
		ret = -ECANCELED;
	} else if (dev->state == MTP_OFFLINE) {
		ret = -ENODEV;
	} else {
		dev->state = MTP_BUSY;
	}
	spin_unlock_irq(&dev->lock);

	if (ret)
		mutex_unlock(&dev->bulk_lock);

	return ret;
}

static ssize_t mtp_end(struct mtp_dev *dev, ssize_t ret)
{
	spin_lock_irq(&dev->lock);
	if (dev->state == MTP_CANCELED)
		ret = -ECANCELED;
	else if (dev->state != MTP_OFFLINE)
		dev->state = MTP_READY;
	spin_unlock_irq(&dev->lock);

	mutex_unlock(&dev->bulk_lock);

	return ret;
}

static struct usb_request *mtp_get_tx(struct mtp_dev *dev)
{
	struct usb_request *req = NULL;
	int ret;

	ret = wait_event_killable(dev->write_wq,
				  READ_ONCE(dev->state) != MTP_BUSY ||
				  (req = mtp_req_get(dev, &dev->tx_idle)));
	if (req)
		return req;

	return ERR_PTR(ret ?: -EIO);
}

static int mtp_queue_tx(struct mtp_dev *dev, struct usb_request *req,
			size_t len, bool last)
{
	req->length = len;
	/* a short or an empty packet ends the transfer */
	req->zero = last;
	if (!usb_ep_queue(dev->ep_in, req, GFP_KERNEL))
		return 0;

	mtp_req_put(dev, &dev->tx_idle, req);
	return -EIO;
}

static int mtp_queue_rx(struct mtp_dev *dev, struct usb_request *req,
			size_t len)
{
	req->length = len;
	dev->rx_done = false;

	return usb_ep_queue(dev->ep_out, req, GFP_KERNEL) ? -EIO : 0;
}

static void mtp_cancel_rx(struct mtp_dev *dev, struct usb_request *req)
{
	if (smp_load_acquire(&dev->rx_done))
		return;

	usb_ep_dequeue(dev->ep_out, req);
	wait_event(dev->read_wq, smp_load_acquire(&dev->rx_done));
}

static int mtp_wait_rx(struct mtp_dev *dev, struct usb_request *req,
		       unsigned int task_state)
{
	int ret;

	ret = wait_event_state(dev->read_wq,
			       smp_load_acquire(&dev->rx_done) ||
			       READ_ONCE(dev->state) != MTP_BUSY,
			       task_state);
	mtp_cancel_rx(dev, req);
	if (!req->status)
		return 0;

	return ret ?: -EIO;
}

static ssize_t mtp_read(struct file *fp, char __user *buf, size_t count,
			loff_t *pos)
{
	struct mtp_dev *dev = fp->private_data;
	struct usb_request *req;
	ssize_t ret;
	size_t len;

	if (!count || count > MTP_BUFFER_SIZE)
		return -EINVAL;

	/* the server starts before there is a host */
	ret = wait_event_interruptible(dev->read_wq,
				       READ_ONCE(dev->state) != MTP_OFFLINE);
	if (ret)
		return ret;

	ret = mtp_begin(dev);
	if (ret)
		return ret;

	req = dev->rx_req[0];
	len = usb_ep_align(dev->ep_out, count);
	do {
		ret = mtp_queue_rx(dev, req, len);
		if (!ret)
			ret = mtp_wait_rx(dev, req, TASK_INTERRUPTIBLE);
		/* an empty packet is the end of the transfer before */
	} while (!ret && !req->actual);

	if (!ret) {
		ret = min_t(size_t, req->actual, count);
		if (copy_to_user(buf, req->buf, ret))
			ret = -EFAULT;
	}

	return mtp_end(dev, ret);
}

static ssize_t mtp_write(struct file *fp, const char __user *buf, size_t count,
			 loff_t *pos)
{
	struct mtp_dev *dev = fp->private_data;
	struct usb_request *req;
	size_t left = count;
	size_t len;
	int ret;

	ret = mtp_begin(dev);
	if (ret)
		return ret;

	do {
		req = mtp_get_tx(dev);
		if (IS_ERR(req)) {
			ret = PTR_ERR(req);
			break;
		}

		len = min_t(size_t, left, MTP_BUFFER_SIZE);
		if (copy_from_user(req->buf, buf, len)) {
			mtp_req_put(dev, &dev->tx_idle, req);
			ret = -EFAULT;
			break;
		}

		buf += len;
		left -= len;
		ret = mtp_queue_tx(dev, req, len, !left);
	} while (!ret && left);

	return mtp_end(dev, ret ?: count);
}

static int mtp_send_file(struct mtp_dev *dev, struct file *filp,
			 const struct mtp_file_range *mfr, bool with_header)
{
	size_t header_len = with_header ? sizeof(struct mtp_data_header) : 0;
	u64 left = mfr->length + header_len;
	struct mtp_data_header *header;
	loff_t pos = mfr->offset;
	struct usb_request *req;
	ssize_t ret;
	size_t len;

	do {
		req = mtp_get_tx(dev);
		if (IS_ERR(req))
			return PTR_ERR(req);

		len = min_t(u64, left, MTP_BUFFER_SIZE);
		if (header_len) {
			header = req->buf;
			header->length = cpu_to_le32(min_t(u64, left,
							   MTP_SIZE_UNKNOWN));
			header->type = cpu_to_le16(MTP_CONTAINER_DATA);
			header->command = cpu_to_le16(mfr->command);
			header->transaction_id =
					cpu_to_le32(mfr->transaction_id);
		}

		ret = kernel_read(filp, req->buf + header_len,
				  len - header_len, &pos);
		if (ret != len - header_len) {
			mtp_req_put(dev, &dev->tx_idle, req);
			return ret < 0 ? ret : -EIO;
		}

		header_len = 0;
		left -= len;
		ret = mtp_queue_tx(dev, req, len, !left);
	} while (!ret && left);

	return ret;
}

static int mtp_receive_file(struct mtp_dev *dev, struct file *filp,
			    const struct mtp_file_range *mfr)
{
	/* such a file ends with the first short packet */
	bool unknown = mfr->length == MTP_SIZE_UNKNOWN;
	struct usb_request *full = NULL;
	struct usb_request *req;
	loff_t pos = mfr->offset;
	u64 left = mfr->length;
	unsigned int next = 0;
	bool last;
	ssize_t ret;
	size_t len;

	/* fill one buffer while the other one goes to the file */
	while (left || full) {
		req = NULL;
		if (left) {
			req = dev->rx_req[next];
			next = (next + 1) % MTP_RX_REQS;

			len = MTP_BUFFER_SIZE;
			if (!unknown && left < len)
				len = usb_ep_align(dev->ep_out, left);
			ret = mtp_queue_rx(dev, req, len);
			if (ret)
				return ret;
		}

		if (full) {
			ret = kernel_write(filp, full->buf, full->actual, &pos);
			if (ret != full->actual) {
				if (req)
					mtp_cancel_rx(dev, req);
				return ret < 0 ? ret : -EIO;
			}
			full = NULL;
		}

		if (req) {
			ret = mtp_wait_rx(dev, req, TASK_KILLABLE);
			if (ret)
				return ret;

			last = req->actual < req->length;
			if (!unknown) {
				req->actual = min_t(u64, req->actual, left);
				left -= req->actual;
			}
			if (last)
				left = 0;
			full = req;
		}
	}

	return 0;
}

static long mtp_transfer_file(struct mtp_dev *dev, unsigned int code,
			      const struct mtp_file_range *mfr)
{
	fmode_t mode = code == MTP_RECEIVE_FILE ? FMODE_WRITE : FMODE_READ;
	struct file *filp;
	int ret;

	if (mfr->length < 0)
		return -EINVAL;

	filp = fget(mfr->fd);
	if (!filp)
		return -EBADF;
	if (!(filp->f_mode & mode)) {
		ret = -EBADF;
		goto put_file;
	}

	ret = mtp_begin(dev);
	if (ret)
		goto put_file;

	if (code == MTP_RECEIVE_FILE)
		ret = mtp_receive_file(dev, filp, mfr);
	else
		ret = mtp_send_file(dev, filp, mfr,
				    code == MTP_SEND_FILE_WITH_HEADER);
	ret = mtp_end(dev, ret);

put_file:
	fput(filp);

	return ret;
}

static long mtp_send_event(struct mtp_dev *dev, const struct mtp_event *event)
{
	struct usb_request *req = NULL;
	long ret;

	if (event->length > MTP_EVENT_SIZE)
		return -EINVAL;

	ret = mutex_lock_interruptible(&dev->event_lock);
	if (ret)
		return ret;

	/* the host may not ask for events at all */
	ret = wait_event_interruptible_timeout(dev->event_wq,
			READ_ONCE(dev->state) == MTP_OFFLINE ||
			(req = mtp_req_get(dev, &dev->event_idle)), HZ);
	if (!req) {
		if (ret >= 0)
			ret = ret ? -ENODEV : -ETIME;
		goto unlock;
	}

	ret = 0;
	if (copy_from_user(req->buf, (void __user *)event->data,
			   event->length)) {
		ret = -EFAULT;
	} else {
		req->length = event->length;
		if (usb_ep_queue(dev->ep_event, req, GFP_KERNEL))
			ret = -EIO;
	}
	if (ret)
		mtp_req_put(dev, &dev->event_idle, req);

unlock:
	mutex_unlock(&dev->event_lock);

	return ret;
}

static long mtp_ioctl(struct file *fp, unsigned int code, unsigned long arg)
{
	struct mtp_dev *dev = fp->private_data;
	void __user *argp = (void __user *)arg;
	struct mtp_file_range mfr;
	struct mtp_event event;

	switch (code) {
	case MTP_SEND_FILE:
	case MTP_RECEIVE_FILE:
	case MTP_SEND_FILE_WITH_HEADER:
		if (copy_from_user(&mfr, argp, sizeof(mfr)))
			return -EFAULT;
		return mtp_transfer_file(dev, code, &mfr);
	case MTP_SEND_EVENT:
		if (copy_from_user(&event, argp, sizeof(event)))
			return -EFAULT;
		return mtp_send_event(dev, &event);
	default:
		return -ENOTTY;
	}
}

static int mtp_open(struct inode *inode, struct file *fp)
{
	struct mtp_dev *dev = container_of(fp->private_data, struct mtp_dev,
					   misc);

	if (test_and_set_bit(0, &dev->opened))
		return -EBUSY;

	/* misc_deregister() waits for us, so the device still exists */
	kref_get(&dev->kref);
	fp->private_data = dev;

	return 0;
}

static int mtp_release(struct inode *inode, struct file *fp)
{
	struct mtp_dev *dev = fp->private_data;

	clear_bit(0, &dev->opened);
	kref_put(&dev->kref, mtp_release_dev);

	return 0;
}

static const struct file_operations mtp_fops = {
	.owner		= THIS_MODULE,
	.read		= mtp_read,
	.write		= mtp_write,
	.unlocked_ioctl	= mtp_ioctl,
	.open		= mtp_open,
	.release	= mtp_release,
};

/* USB function */

static void mtp_set_offline(struct mtp_dev *dev)
{
	unsigned long flags;

	spin_lock_irqsave(&dev->lock, flags);
	dev->state = MTP_OFFLINE;
	spin_unlock_irqrestore(&dev->lock, flags);

	usb_ep_disable(dev->ep_in);
	usb_ep_disable(dev->ep_out);
	usb_ep_disable(dev->ep_event);

	wake_up(&dev->read_wq);
	wake_up(&dev->write_wq);
	wake_up(&dev->event_wq);
}

static void mtp_function_disable(struct usb_function *f)
{
	mtp_set_offline(func_to_mtp(f));
}

static int mtp_enable_ep(struct usb_function *f, struct usb_ep *ep)
{
	int ret;

	ret = config_ep_by_speed(f->config->cdev->gadget, f, ep);
	if (ret)
		return ret;

	return usb_ep_enable(ep);
}

static int mtp_function_set_alt(struct usb_function *f, unsigned int intf,
				unsigned int alt)
{
	struct mtp_dev *dev = func_to_mtp(f);
	unsigned long flags;
	int ret;

	if (alt)
		return -EINVAL;

	if (READ_ONCE(dev->state) != MTP_OFFLINE)
		mtp_set_offline(dev);

	ret = mtp_enable_ep(f, dev->ep_in);
	if (!ret)
		ret = mtp_enable_ep(f, dev->ep_out);
	if (!ret)
		ret = mtp_enable_ep(f, dev->ep_event);
	if (ret) {
		mtp_set_offline(dev);
		return ret;
	}

	spin_lock_irqsave(&dev->lock, flags);
	dev->state = MTP_READY;
	spin_unlock_irqrestore(&dev->lock, flags);
	wake_up(&dev->read_wq);

	return 0;
}

static int mtp_function_setup(struct usb_function *f,
			      const struct usb_ctrlrequest *ctrl)
{
	struct usb_composite_dev *cdev = f->config->cdev;
	struct mtp_dev *dev = func_to_mtp(f);
	struct mtp_device_status *status = cdev->req->buf;
	u16 w_length = le16_to_cpu(ctrl->wLength);
	unsigned long flags;
	bool canceled;
	int len;

	if ((ctrl->bRequestType & USB_TYPE_MASK) != USB_TYPE_CLASS ||
	    le16_to_cpu(ctrl->wIndex) != dev->interface || ctrl->wValue)
		return -EOPNOTSUPP;

	if (ctrl->bRequest == MTP_REQ_CANCEL &&
	    !(ctrl->bRequestType & USB_DIR_IN)) {
		spin_lock_irqsave(&dev->lock, flags);
		if (dev->state == MTP_BUSY)
			dev->state = MTP_CANCELED;
		spin_unlock_irqrestore(&dev->lock, flags);
		wake_up(&dev->read_wq);
		wake_up(&dev->write_wq);

		/* take the data, there is nothing of interest in it */
		len = w_length;
	} else if (ctrl->bRequest == MTP_REQ_GET_DEVICE_STATUS &&
		   (ctrl->bRequestType & USB_DIR_IN)) {
		/* busy until user space knows about the cancellation */
		canceled = READ_ONCE(dev->state) == MTP_CANCELED;
		status->length = cpu_to_le16(sizeof(*status));
		status->code = cpu_to_le16(canceled ? MTP_RESPONSE_DEVICE_BUSY :
						      MTP_RESPONSE_OK);
		len = min_t(int, w_length, sizeof(*status));
	} else {
		return -EOPNOTSUPP;
	}

	cdev->req->zero = len < w_length;
	cdev->req->length = len;

	return usb_ep_queue(cdev->gadget->ep0, cdev->req, GFP_ATOMIC);
}

static int mtp_function_bind(struct usb_configuration *c,
			     struct usb_function *f)
{
	struct usb_composite_dev *cdev = c->cdev;
	struct mtp_dev *dev = func_to_mtp(f);
	struct usb_string *us;
	int ret;

	us = usb_gstrings_attach(cdev, mtp_strings,
				 ARRAY_SIZE(mtp_string_defs));
	if (IS_ERR(us))
		return PTR_ERR(us);
	mtp_interface_desc.iInterface = us[0].id;

	ret = usb_interface_id(c, f);
	if (ret < 0)
		return ret;
	dev->interface = ret;
	mtp_interface_desc.bInterfaceNumber = ret;

	if (cdev->use_os_string) {
		dev->os_desc_table.if_id = dev->interface;
		f->os_desc_table = &dev->os_desc_table;
		f->os_desc_n = 1;
	}

	dev->ep_in = usb_ep_autoconfig(cdev->gadget, &mtp_fs_in_desc);
	dev->ep_out = usb_ep_autoconfig(cdev->gadget, &mtp_fs_out_desc);
	dev->ep_event = usb_ep_autoconfig(cdev->gadget, &mtp_event_desc);
	if (!dev->ep_in || !dev->ep_out || !dev->ep_event)
		return -ENODEV;

	mtp_hs_in_desc.bEndpointAddress = mtp_fs_in_desc.bEndpointAddress;
	mtp_hs_out_desc.bEndpointAddress = mtp_fs_out_desc.bEndpointAddress;
	mtp_ss_in_desc.bEndpointAddress = mtp_fs_in_desc.bEndpointAddress;
	mtp_ss_out_desc.bEndpointAddress = mtp_fs_out_desc.bEndpointAddress;

	ret = usb_assign_descriptors(f, mtp_fs_descs, mtp_hs_descs,
				     mtp_ss_descs, mtp_ss_descs);
	if (ret)
		return ret;

	ret = mtp_alloc_requests(dev);
	if (ret)
		usb_free_all_descriptors(f);

	return ret;
}

static void mtp_function_unbind(struct usb_configuration *c,
				struct usb_function *f)
{
	struct mtp_dev *dev = func_to_mtp(f);

	/* the function is disabled, transfers are on their way out */
	mutex_lock(&dev->bulk_lock);
	mutex_lock(&dev->event_lock);
	mtp_free_requests(dev);
	mutex_unlock(&dev->event_lock);
	mutex_unlock(&dev->bulk_lock);

	usb_free_all_descriptors(f);
	f->os_desc_table = NULL;
	f->os_desc_n = 0;
}

static void mtp_free_func(struct usb_function *f)
{
	func_to_mtp(f)->linked = false;
}

static struct usb_function *mtp_alloc(struct usb_function_instance *fi)
{
	struct mtp_dev *dev = inst_to_mtp(fi);
	struct usb_function *f = &dev->function;

	/* one device cannot serve two configurations */
	if (dev->linked)
		return ERR_PTR(-EBUSY);
	dev->linked = true;

	memset(f, 0, sizeof(*f));
	f->name = "mtp";
	f->bind = mtp_function_bind;
	f->unbind = mtp_function_unbind;
	f->set_alt = mtp_function_set_alt;
	f->disable = mtp_function_disable;
	f->setup = mtp_function_setup;
	f->free_func = mtp_free_func;

	return f;
}

/* Function instance */

static void mtp_attr_release(struct config_item *item)
{
	usb_put_function_instance(container_of(to_config_group(item),
					       struct usb_function_instance,
					       group));
}

static struct configfs_item_operations mtp_item_ops = {
	.release	= mtp_attr_release,
};

static const struct config_item_type mtp_func_type = {
	.ct_item_ops	= &mtp_item_ops,
	.ct_owner	= THIS_MODULE,
};

static void mtp_free_inst(struct usb_function_instance *fi)
{
	struct mtp_dev *dev = inst_to_mtp(fi);

	misc_deregister(&dev->misc);
	kfree(dev->interf_group);
	kref_put(&dev->kref, mtp_release_dev);
	clear_bit(0, &mtp_in_use);
}

static struct usb_function_instance *mtp_alloc_inst(void)
{
	struct usb_os_desc *descs[1];
	char *names[1] = { "MTP" };
	struct mtp_dev *dev;
	int ret;

	if (test_and_set_bit(0, &mtp_in_use))
		return ERR_PTR(-EBUSY);

	dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	if (!dev) {
		ret = -ENOMEM;
		goto err_unused;
	}

	kref_init(&dev->kref);
	mutex_init(&dev->bulk_lock);
	mutex_init(&dev->event_lock);
	spin_lock_init(&dev->lock);
	INIT_LIST_HEAD(&dev->tx_idle);
	INIT_LIST_HEAD(&dev->event_idle);
	init_waitqueue_head(&dev->read_wq);
	init_waitqueue_head(&dev->write_wq);
	init_waitqueue_head(&dev->event_wq);

	dev->func_inst.free_func_inst = mtp_free_inst;
	config_group_init_type_name(&dev->func_inst.group, "", &mtp_func_type);

	/* Windows picks its driver by this ID */
	strscpy(dev->ext_compat_id, "MTP");
	dev->os_desc.ext_compat_id = dev->ext_compat_id;
	INIT_LIST_HEAD(&dev->os_desc.ext_prop);
	dev->os_desc_table.os_desc = &dev->os_desc;
	descs[0] = &dev->os_desc;
	dev->interf_group = usb_os_desc_prepare_interf_dir(&dev->func_inst.group,
							   1, descs, names,
							   THIS_MODULE);
	if (IS_ERR(dev->interf_group)) {
		ret = PTR_ERR(dev->interf_group);
		goto err_free;
	}

	dev->misc.minor = MISC_DYNAMIC_MINOR;
	dev->misc.name = "mtp_usb";
	dev->misc.fops = &mtp_fops;
	ret = misc_register(&dev->misc);
	if (ret)
		goto err_group;

	return &dev->func_inst;

err_group:
	kfree(dev->interf_group);
err_free:
	kfree(dev);
err_unused:
	clear_bit(0, &mtp_in_use);
	return ERR_PTR(ret);
}

DECLARE_USB_FUNCTION_INIT(mtp, mtp_alloc_inst, mtp_alloc);
MODULE_DESCRIPTION("MTP function driver");
MODULE_LICENSE("GPL");
