// SPDX-License-Identifier: GPL-2.0-only
/*
 * Hand-over of the SDX55 PCIe link to the ADSP while the CPUs do not use it.
 *
 * The ADSP and the SLPI talk to the modem over this link on their own, so it
 * must not be switched off behind their back. The protocol is the one of
 * msm_pcie_drv_suspend() in msm-4.19.
 */
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/pcie-qcom.h>
#include <linux/rpmsg.h>

#include "sdx55-pcie.h"

#define DRV_CMD_ENABLE		0xc0000000
#define DRV_CMD_DISABLE		0xc0000001
#define DRV_MSG_ACK		0xa
#define DRV_MSG_CMD		0xc
#define DRV_SEQ_RESERVED	0xffff
#define DRV_L1SS_TIMEOUT_MS	100
#define DRV_ACK_TIMEOUT_MS	250

struct sdx55_drv_header {
	__le16 major;
	__le16 minor;
	__le16 msg_id;
	__le16 seq;
	__le16 reply_seq;
	__le16 payload_size;
	__le32 dev_id;
	u8 reserved[8];
} __packed;

struct sdx55_drv_msg {
	struct sdx55_drv_header hdr;
	__le32 dword[4];
} __packed;

struct sdx55_drv_ack {
	struct sdx55_drv_header hdr;
	__le32 status;
} __packed;

static struct rpmsg_device *drv_rpdev;
static DEFINE_MUTEX(drv_lock);
static DECLARE_COMPLETION(drv_done);
static BLOCKING_NOTIFIER_HEAD(drv_notifier);
static u16 drv_seq, drv_reply_seq;
static int drv_status;

static int sdx55_drv_callback(struct rpmsg_device *rpdev, void *data, int len,
			      void *priv, u32 src)
{
	const struct sdx55_drv_ack *ack = data;

	if (len < sizeof(*ack) || le16_to_cpu(ack->hdr.msg_id) != DRV_MSG_ACK) {
		dev_warn(&rpdev->dev, "unexpected message, %d bytes\n", len);
		return 0;
	}
	if (le16_to_cpu(ack->hdr.reply_seq) != READ_ONCE(drv_reply_seq))
		return 0;

	drv_status = le32_to_cpu(ack->status);
	complete(&drv_done);
	return 0;
}

bool sdx55_drv_connected(void)
{
	return READ_ONCE(drv_rpdev);
}

/*
 * As msm-4.19, do not block on a full FIFO: in system sleep an ADSP that stopped
 * reading would hold up the whole system.
 */
static int sdx55_drv_send(struct sdx55_drv_msg *msg)
{
	unsigned long end = jiffies + msecs_to_jiffies(DRV_ACK_TIMEOUT_MS);
	int ret;

	while ((ret = rpmsg_trysend(drv_rpdev->ept, msg, sizeof(*msg))) == -EAGAIN &&
	       time_before(jiffies, end))
		usleep_range(1000, 2000);

	/* The ADSP has queued no buffer, ask for one. */
	if (ret == -EBUSY)
		ret = rpmsg_send(drv_rpdev->ept, msg, sizeof(*msg));

	return ret;
}

/**
 * qcom_pcie_drv_request - give a link to the ADSP or take it back
 * @rc: number of the controller
 * @l1ss_timeout_ms: how long the link is in L1SS before the ADSP drops its votes
 * @enable: true to give the link away
 */
int qcom_pcie_drv_request(u32 rc, u32 l1ss_timeout_ms, bool enable)
{
	struct sdx55_drv_msg msg = {
		.hdr = {
			.major = cpu_to_le16(1),
			.msg_id = cpu_to_le16(DRV_MSG_CMD),
			.payload_size = cpu_to_le16(sizeof(msg.dword)),
			.dev_id = cpu_to_le32(rc),
		},
		.dword = {
			cpu_to_le32(enable ? DRV_CMD_ENABLE : DRV_CMD_DISABLE),
			cpu_to_le32(rc),
			cpu_to_le32(enable ? l1ss_timeout_ms : 0),
		},
	};
	int ret;

	guard(mutex)(&drv_lock);
	if (!drv_rpdev)
		return -ENODEV;

	reinit_completion(&drv_done);
	WRITE_ONCE(drv_reply_seq, drv_seq);
	msg.hdr.seq = cpu_to_le16(drv_seq);
	if (++drv_seq == DRV_SEQ_RESERVED)
		drv_seq = 0;

	ret = sdx55_drv_send(&msg);
	if (ret)
		return ret;
	if (!wait_for_completion_timeout(&drv_done, msecs_to_jiffies(DRV_ACK_TIMEOUT_MS)))
		return -ETIMEDOUT;

	return drv_status ? -EIO : 0;
}
EXPORT_SYMBOL_GPL(qcom_pcie_drv_request);

int sdx55_drv_request(bool enable)
{
	return qcom_pcie_drv_request(SDX55_PCI_DOMAIN, DRV_L1SS_TIMEOUT_MS, enable);
}

/**
 * qcom_pcie_drv_register_notifier - learn when the ADSP can take a link
 * @nb: called with true when the service comes up and with false when it goes
 */
int qcom_pcie_drv_register_notifier(struct notifier_block *nb)
{
	int ret = blocking_notifier_chain_register(&drv_notifier, nb);

	if (!ret && sdx55_drv_connected())
		nb->notifier_call(nb, true, NULL);

	return ret;
}
EXPORT_SYMBOL_GPL(qcom_pcie_drv_register_notifier);

int qcom_pcie_drv_unregister_notifier(struct notifier_block *nb)
{
	return blocking_notifier_chain_unregister(&drv_notifier, nb);
}
EXPORT_SYMBOL_GPL(qcom_pcie_drv_unregister_notifier);

static int sdx55_drv_probe(struct rpmsg_device *rpdev)
{
	scoped_guard(mutex, &drv_lock)
		WRITE_ONCE(drv_rpdev, rpdev);

	dev_info(&rpdev->dev, "the ADSP can take the PCIe links\n");
	blocking_notifier_call_chain(&drv_notifier, true, NULL);
	return 0;
}

static void sdx55_drv_remove(struct rpmsg_device *rpdev)
{
	scoped_guard(mutex, &drv_lock)
		WRITE_ONCE(drv_rpdev, NULL);

	blocking_notifier_call_chain(&drv_notifier, false, NULL);
	sdx55_pcie_wake_link();
}

static const struct rpmsg_device_id sdx55_drv_match[] = {
	{ .name = "pcie_drv" },
	{ }
};

static struct rpmsg_driver sdx55_drv_driver = {
	.probe = sdx55_drv_probe,
	.remove = sdx55_drv_remove,
	.callback = sdx55_drv_callback,
	.id_table = sdx55_drv_match,
	.drv.name = "sdx55-pcie-drv",
};
module_rpmsg_driver(sdx55_drv_driver);

MODULE_DESCRIPTION("SDX55 PCIe link hand-over to the ADSP");
MODULE_LICENSE("GPL");
