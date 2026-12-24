// SPDX-License-Identifier: GPL-2.0-only

#include <linux/device.h>
#include <linux/module.h>
#include <linux/skbuff.h>
#include <net/sock.h>

#include "../../drivers/vendor/sdx55/mhi/mhi.h"
#include "qrtr.h"

struct qrtr_sdx55 {
	struct qrtr_endpoint endpoint;
	struct mhi_device *mhi_dev;
	struct wakeup_source *ws;
	spinlock_t tx_lock;
};

static int qrtr_sdx55_send(struct qrtr_endpoint *ep, struct sk_buff *skb)
{
	struct qrtr_sdx55 *link = container_of(ep, struct qrtr_sdx55, endpoint);
	int ret;

	ret = skb_linearize(skb);
	if (ret) {
		kfree_skb(skb);
		return ret;
	}

	if (skb->sk)
		sock_hold(skb->sk);

	spin_lock_bh(&link->tx_lock);
	ret = sdx55_mhi_queue_transfer(link->mhi_dev, DMA_TO_DEVICE, skb,
				       skb->len, MHI_EOT);
	spin_unlock_bh(&link->tx_lock);
	if (ret) {
		if (skb->sk)
			sock_put(skb->sk);
		kfree_skb(skb);
	}
	return ret;
}

static void qrtr_sdx55_tx_done(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	struct sk_buff *skb = result->buf_addr;

	if (skb->sk)
		sock_put(skb->sk);
	consume_skb(skb);
}

static void qrtr_sdx55_rx(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	struct qrtr_sdx55 *link = dev_get_drvdata(&mhi_dev->dev);

	if (result->transaction_status)
		return;

	/* A call or an SMS must not wait until something else wakes the phone. */
	pm_wakeup_ws_event(link->ws, 0, true);

	/* MHI owns and recycles the auto-queued IPCR receive buffers. */
	if (qrtr_endpoint_post(&link->endpoint, result->buf_addr, result->bytes_xferd) == -EINVAL)
		dev_err_ratelimited(&mhi_dev->dev, "Invalid QRTR packet\n");
}

static int qrtr_sdx55_probe(struct mhi_device *mhi_dev, const struct mhi_device_id *id)
{
	struct qrtr_sdx55 *link;
	int ret;

	link = devm_kzalloc(&mhi_dev->dev, sizeof(*link), GFP_KERNEL);
	if (!link)
		return -ENOMEM;

	link->mhi_dev = mhi_dev;
	link->endpoint.xmit = qrtr_sdx55_send;
	spin_lock_init(&link->tx_lock);
	/* the name of msm-4.19, 3 is the node of the modem */
	link->ws = wakeup_source_register(&mhi_dev->dev, "qrtr_3");
	dev_set_drvdata(&mhi_dev->dev, link);

	ret = qrtr_endpoint_register(&link->endpoint, QRTR_EP_NID_AUTO);
	if (ret) {
		dev_set_drvdata(&mhi_dev->dev, NULL);
		wakeup_source_unregister(link->ws);
	}
	return ret;
}

static void qrtr_sdx55_remove(struct mhi_device *mhi_dev)
{
	struct qrtr_sdx55 *link = dev_get_drvdata(&mhi_dev->dev);

	qrtr_endpoint_unregister(&link->endpoint);
	dev_set_drvdata(&mhi_dev->dev, NULL);
	wakeup_source_unregister(link->ws);
}

static const struct mhi_device_id qrtr_sdx55_ids[] = {
	{ .chan = "IPCR" },
	{}
};

static struct mhi_driver qrtr_sdx55_driver = {
	.probe = qrtr_sdx55_probe,
	.remove = qrtr_sdx55_remove,
	.ul_xfer_cb = qrtr_sdx55_tx_done,
	.dl_xfer_cb = qrtr_sdx55_rx,
	.id_table = qrtr_sdx55_ids,
	.driver = {
		.name = "qrtr-sdx55",
		.owner = THIS_MODULE,
	},
};
module_driver(qrtr_sdx55_driver, sdx55_mhi_driver_register, sdx55_mhi_driver_unregister);

MODULE_DESCRIPTION("QRTR transport for vendor SDX55 MHI");
MODULE_LICENSE("GPL");
