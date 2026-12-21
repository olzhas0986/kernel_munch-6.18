// SPDX-License-Identifier: GPL-2.0-only

#include <linux/dma-mapping.h>
#include <linux/if_arp.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include "../mhi.h"

/* Keep each receive skb, including skb_shared_info, within 32 KiB. */
#define SDX55_RMNET_MRU SKB_WITH_OVERHEAD(0x8000)
/* Leaves room for the QMAP header above a 1500 byte rmnet_data MTU. */
#define SDX55_RMNET_MTU 16384
/* Pause before receive buffers that could not be allocated are tried again */
#define SDX55_RMNET_RETRY msecs_to_jiffies(100)

/* Legacy RMNET netdev ioctls used by the vendor data service. */
#define RMNET_GET_LLP		(SIOCDEVPRIVATE + 3)
#define RMNET_SET_QOS_ENABLE	(SIOCDEVPRIVATE + 4)
#define RMNET_GET_OPMODE	(SIOCDEVPRIVATE + 7)
#define RMNET_EXTENDED		(SIOCDEVPRIVATE + 13)
#define RMNET_MODE_LLP_IP	2
#define RMNET_GET_FEATURES	0
#define RMNET_GET_DRIVER_NAME	4

struct sdx55_rmnet_ext_ioctl {
	u32 command;
	union {
		u32 data;
		char name[IFNAMSIZ];
		struct {
			u32 mux_id;
			char name[IFNAMSIZ];
		} mux;
	};
};

struct sdx55_rmnet {
	struct napi_struct napi;
	struct mhi_device *mhi_dev;
	/* Hardware coalesced receive, completed through mhi_dev's event ring */
	struct mhi_device *rsc_dev;
	struct delayed_work refill_work;
};

/* The SDX55 is the only device on this bus. */
static struct net_device *sdx55_rmnet_netdev;

/* Returns false if the ring could not be filled up. */
static bool sdx55_rmnet_refill(struct mhi_device *mhi_dev, gfp_t gfp)
{
	struct device *dma_dev = mhi_dev->mhi_cntrl->dev;
	int slots = sdx55_mhi_get_no_free_descriptors(mhi_dev, DMA_FROM_DEVICE);
	struct mhi_buf *buf;
	struct sk_buff *skb;

	while (slots-- > 0) {
		buf = kmalloc(sizeof(*buf), gfp);
		if (!buf)
			return false;
		skb = alloc_skb(SDX55_RMNET_MRU, gfp);
		if (!skb) {
			kfree(buf);
			return false;
		}

		buf->skb = skb;
		buf->len = SDX55_RMNET_MRU;
		buf->dma_addr = dma_map_single(dma_dev, skb->data, buf->len, DMA_FROM_DEVICE);
		if (!dma_mapping_error(dma_dev, buf->dma_addr)) {
			if (!sdx55_mhi_queue_transfer(mhi_dev, DMA_FROM_DEVICE, buf,
						      buf->len, MHI_EOT))
				continue;
			dma_unmap_single(dma_dev, buf->dma_addr, buf->len, DMA_FROM_DEVICE);
		}
		kfree_skb(skb);
		kfree(buf);
		return false;
	}
	return true;
}

/*
 * With both rings empty no receive event arrives, so nothing else would run
 * the poll function that refills them.
 */
static void sdx55_rmnet_refill_work(struct work_struct *work)
{
	struct sdx55_rmnet *rmnet = container_of(to_delayed_work(work),
						 struct sdx55_rmnet, refill_work);

	local_bh_disable();
	napi_schedule(&rmnet->napi);
	local_bh_enable();
}

static void sdx55_rmnet_rx(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	struct net_device *netdev = dev_get_drvdata(&mhi_dev->dev);
	struct mhi_buf *buf = result->buf_addr;
	struct sk_buff *skb = buf->skb;

	dma_unmap_single(mhi_dev->mhi_cntrl->dev, buf->dma_addr, buf->len, DMA_FROM_DEVICE);
	kfree(buf);
	if (result->transaction_status || !result->bytes_xferd) {
		kfree_skb(skb);
		return;
	}

	skb_put(skb, result->bytes_xferd);
	skb->dev = netdev;
	skb_reset_mac_header(skb);
	switch (skb->data[0] >> 4) {
	case 4:
		skb->protocol = htons(ETH_P_IP);
		break;
	case 6:
		skb->protocol = htons(ETH_P_IPV6);
		break;
	default:
		skb->protocol = htons(ETH_P_MAP);
		break;
	}
	dev_sw_netstats_rx_add(netdev, skb->len);
	netif_receive_skb(skb);
}

static int sdx55_rmnet_poll(struct napi_struct *napi, int budget)
{
	struct sdx55_rmnet *rmnet = container_of(napi, struct sdx55_rmnet, napi);
	bool filled;
	int done;

	if (!budget)
		return 0;
	done = sdx55_mhi_poll(rmnet->mhi_dev, budget);
	if (done >= 0) {
		filled = sdx55_rmnet_refill(rmnet->mhi_dev, GFP_ATOMIC);
		if (rmnet->rsc_dev)
			filled &= sdx55_rmnet_refill(rmnet->rsc_dev, GFP_ATOMIC);
		if (!filled)
			schedule_delayed_work(&rmnet->refill_work, SDX55_RMNET_RETRY);
	} else {
		done = 0;
	}
	if (done < budget)
		napi_complete_done(napi, done);
	return done;
}

static void sdx55_rmnet_status(struct mhi_device *mhi_dev, enum MHI_CB reason)
{
	struct net_device *netdev = dev_get_drvdata(&mhi_dev->dev);
	struct sdx55_rmnet *rmnet;

	if (reason == MHI_CB_PENDING_DATA && netdev) {
		rmnet = netdev_priv(netdev);
		napi_schedule(&rmnet->napi);
	}
}

static netdev_tx_t sdx55_rmnet_xmit(struct sk_buff *skb, struct net_device *netdev)
{
	struct sdx55_rmnet *rmnet = netdev_priv(netdev);
	int ret = sdx55_mhi_queue_transfer(rmnet->mhi_dev, DMA_TO_DEVICE, skb,
					  skb->len, MHI_EOT);

	if (!ret)
		return NETDEV_TX_OK;
	if (ret == -ENOMEM &&
	    !sdx55_mhi_get_no_free_descriptors(rmnet->mhi_dev, DMA_TO_DEVICE)) {
		netif_stop_queue(netdev);
		/* Publish the stopped queue before checking for a racing completion. */
		smp_mb();
		if (sdx55_mhi_get_no_free_descriptors(rmnet->mhi_dev, DMA_TO_DEVICE))
			netif_wake_queue(netdev);
		return NETDEV_TX_BUSY;
	}
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
}

static void sdx55_rmnet_tx_done(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	struct net_device *netdev = dev_get_drvdata(&mhi_dev->dev);

	if (!result->transaction_status) {
		dev_sw_netstats_tx_add(netdev, 1, result->bytes_xferd);
		if (netif_running(netdev))
			netif_wake_queue(netdev);
	}
	dev_kfree_skb_any(result->buf_addr);
}

static int sdx55_rmnet_open(struct net_device *netdev)
{
	netif_start_queue(netdev);
	return 0;
}

static int sdx55_rmnet_stop(struct net_device *netdev)
{
	netif_stop_queue(netdev);
	return 0;
}

static int sdx55_rmnet_ioctl(struct net_device *netdev, struct ifreq *ifr,
			     void __user *data, int cmd)
{
	struct sdx55_rmnet_ext_ioctl ext;
	u32 mode = RMNET_MODE_LLP_IP;

	switch (cmd) {
	case RMNET_GET_LLP:
	case RMNET_GET_OPMODE:
		return copy_to_user(data, &mode, sizeof(mode)) ? -EFAULT : 0;
	case RMNET_EXTENDED:
		if (copy_from_user(&ext, data, sizeof(ext)))
			return -EFAULT;
		switch (ext.command) {
		case RMNET_GET_FEATURES:
			ext.data = 0;
			break;
		case RMNET_GET_DRIVER_NAME:
			strscpy_pad(ext.name, "rmnet_mhi", sizeof(ext.name));
			break;
		default:
			/* The vendor kernel echoes unsupported commands as success. */
			break;
		}
		return copy_to_user(data, &ext, sizeof(ext)) ? -EFAULT : 0;
	case RMNET_SET_QOS_ENABLE:
		return -EINVAL;
	default:
		/* OPEN, CLOSE, SET_LLP_IP etc. are no-ops, as in the vendor kernel. */
		return 0;
	}
}

static const struct net_device_ops sdx55_rmnet_ops = {
	.ndo_open = sdx55_rmnet_open,
	.ndo_stop = sdx55_rmnet_stop,
	.ndo_start_xmit = sdx55_rmnet_xmit,
	.ndo_siocdevprivate = sdx55_rmnet_ioctl,
};

static void sdx55_rmnet_setup(struct net_device *netdev)
{
	netdev->netdev_ops = &sdx55_rmnet_ops;
	netdev->type = ARPHRD_RAWIP;
	netdev->flags = IFF_POINTOPOINT | IFF_NOARP;
	netdev->mtu = SDX55_RMNET_MTU;
	netdev->min_mtu = 68;
	netdev->max_mtu = SDX55_RMNET_MTU;
	netdev->pcpu_stat_type = NETDEV_PCPU_STAT_TSTATS;
}

/*
 * The modem firmware asserts once the data service enables RSC unless this
 * channel is running.
 */
static int sdx55_rmnet_rsc_probe(struct mhi_device *mhi_dev)
{
	struct sdx55_rmnet *rmnet;
	int ret;

	if (!sdx55_rmnet_netdev)
		return -ENODEV;

	rmnet = netdev_priv(sdx55_rmnet_netdev);
	dev_set_drvdata(&mhi_dev->dev, sdx55_rmnet_netdev);
	ret = sdx55_mhi_prepare_for_transfer(mhi_dev);
	if (ret) {
		dev_set_drvdata(&mhi_dev->dev, NULL);
		return ret;
	}

	sdx55_rmnet_refill(mhi_dev, GFP_KERNEL);
	napi_disable(&rmnet->napi);
	rmnet->rsc_dev = mhi_dev;
	napi_enable(&rmnet->napi);
	local_bh_disable();
	napi_schedule(&rmnet->napi);
	local_bh_enable();
	return 0;
}

static int sdx55_rmnet_probe(struct mhi_device *mhi_dev, const struct mhi_device_id *id)
{
	struct net_device *netdev;
	struct sdx55_rmnet *rmnet;
	int ret;

	if (!strcmp(id->chan, "IP_HW0_RSC"))
		return sdx55_rmnet_rsc_probe(mhi_dev);

	netdev = alloc_netdev(sizeof(*rmnet), "rmnet_mhi%d", NET_NAME_PREDICTABLE,
			      sdx55_rmnet_setup);
	if (!netdev)
		return -ENOMEM;

	rmnet = netdev_priv(netdev);
	rmnet->mhi_dev = mhi_dev;
	INIT_DELAYED_WORK(&rmnet->refill_work, sdx55_rmnet_refill_work);
	SET_NETDEV_DEV(netdev, &mhi_dev->dev);
	netif_napi_add(netdev, &rmnet->napi, sdx55_rmnet_poll);
	dev_set_drvdata(&mhi_dev->dev, netdev);

	ret = sdx55_mhi_prepare_for_transfer(mhi_dev);
	if (ret)
		goto free_netdev;
	ret = register_netdev(netdev);
	if (ret)
		goto unprepare;
	sdx55_rmnet_refill(mhi_dev, GFP_KERNEL);
	napi_enable(&rmnet->napi);
	local_bh_disable();
	napi_schedule(&rmnet->napi);
	local_bh_enable();
	sdx55_rmnet_netdev = netdev;
	return 0;

unprepare:
	sdx55_mhi_unprepare_from_transfer(mhi_dev);
free_netdev:
	dev_set_drvdata(&mhi_dev->dev, NULL);
	netif_napi_del(&rmnet->napi);
	free_netdev(netdev);
	return ret;
}

static void sdx55_rmnet_remove(struct mhi_device *mhi_dev)
{
	struct net_device *netdev = dev_get_drvdata(&mhi_dev->dev);
	struct sdx55_rmnet *rmnet;

	if (mhi_dev->ul_chan == NULL) {
		/* IP_HW0 is normally removed first and has freed the netdev */
		if (sdx55_rmnet_netdev) {
			rmnet = netdev_priv(sdx55_rmnet_netdev);
			napi_disable(&rmnet->napi);
			rmnet->rsc_dev = NULL;
			napi_enable(&rmnet->napi);
		}
		dev_set_drvdata(&mhi_dev->dev, NULL);
		return;
	}

	rmnet = netdev_priv(netdev);
	sdx55_rmnet_netdev = NULL;
	napi_disable(&rmnet->napi);
	/* Only the poll function schedules it, and that no longer runs */
	cancel_delayed_work_sync(&rmnet->refill_work);
	unregister_netdev(netdev);
	netif_napi_del(&rmnet->napi);
	dev_set_drvdata(&mhi_dev->dev, NULL);
	free_netdev(netdev);
}

static const struct mhi_device_id sdx55_rmnet_ids[] = {
	{ .chan = "IP_HW0" },
	{ .chan = "IP_HW0_RSC" },
	{}
};

static struct mhi_driver sdx55_rmnet_driver = {
	.probe = sdx55_rmnet_probe,
	.remove = sdx55_rmnet_remove,
	.ul_xfer_cb = sdx55_rmnet_tx_done,
	.dl_xfer_cb = sdx55_rmnet_rx,
	.status_cb = sdx55_rmnet_status,
	.id_table = sdx55_rmnet_ids,
	.driver = {
		.name = "sdx55-rmnet",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,
	},
};
module_driver(sdx55_rmnet_driver, sdx55_mhi_driver_register, sdx55_mhi_driver_unregister);

MODULE_DESCRIPTION("SDX55 MHI RMNET data transport");
MODULE_LICENSE("GPL");
