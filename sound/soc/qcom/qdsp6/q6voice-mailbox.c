// SPDX-License-Identifier: GPL-2.0
/*
 * Voice mailbox of an external modem on PCIe, such as the SDX55 next to SM8250.
 *
 * The ADSP and the modem exchange voice packets in a buffer in the memory of
 * the host. The buffer is mapped for the ADSP (through the audio stream ID of
 * the SMMU) and for the modem (through the SMMU of its PCIe controller), and
 * the ADSP is told both addresses as soon as the modem offers its voice
 * channel, before any call.
 */

#include <linux/dma-mapping.h>
#include <linux/gfp.h>
#include <linux/mhi.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/workqueue.h>
#include "q6voice-common.h"
#include "q6voice-mailbox.h"

#define VSS_IPKTEXG_CMD_SET_MAILBOX_MEMORY_CONFIG	0x0001333B

struct vss_ipktexg_cmd_set_mailbox_memory_config {
	struct apr_hdr hdr;
	u64 adsp_addr;
	u64 pcie_addr;
	u32 size;
} __packed;

#define MAILBOX_SIZE	SZ_128K
#define SID_MASK	0xf

struct q6voice_mailbox {
	struct device *dev;
	struct page *pages;
	dma_addr_t adsp_addr;
	u64 sid_bits;
};

/* Protects everything below */
static DEFINE_MUTEX(mailbox_lock);
static struct q6voice_mailbox *mailbox;
/* The voice channel of the modem and the buffer mapped for it */
static struct mhi_device *voice_mhi;
static dma_addr_t pcie_addr;
static bool configured;

static void q6voice_mailbox_work_fn(struct work_struct *work);
static DECLARE_WORK(mailbox_work, q6voice_mailbox_work_fn);

static void q6voice_mailbox_unmap(void)
{
	if (!pcie_addr)
		return;

	dma_unmap_page(voice_mhi->mhi_cntrl->cntrl_dev, pcie_addr,
		       MAILBOX_SIZE, DMA_BIDIRECTIONAL);
	pcie_addr = 0;
}

/* Called with mailbox_lock held */
static int q6voice_mailbox_configure(void)
{
	struct vss_ipktexg_cmd_set_mailbox_memory_config cmd = {};
	struct q6voice_mailbox *mb = mailbox;
	struct device *pdev;
	int ret;

	if (!mb || !voice_mhi)
		return -ENODEV;
	if (configured)
		return 0;

	if (!pcie_addr) {
		pdev = voice_mhi->mhi_cntrl->cntrl_dev;
		pcie_addr = dma_map_page(pdev, mb->pages, 0, MAILBOX_SIZE,
					 DMA_BIDIRECTIONAL);
		if (dma_mapping_error(pdev, pcie_addr)) {
			pcie_addr = 0;
			return -ENOMEM;
		}
	}

	cmd.hdr.pkt_size = sizeof(cmd);
	cmd.hdr.opcode = VSS_IPKTEXG_CMD_SET_MAILBOX_MEMORY_CONFIG;
	cmd.adsp_addr = mb->adsp_addr | mb->sid_bits;
	cmd.pcie_addr = pcie_addr;
	cmd.size = MAILBOX_SIZE;

	ret = q6voice_common_command(Q6VOICE_SERVICE_MVM, Q6VOICE_PATH_VOICE,
				     &cmd.hdr);
	if (ret) {
		dev_err(mb->dev, "failed to set mailbox: %d\n", ret);
		return ret;
	}

	configured = true;
	dev_info(mb->dev, "mailbox at %#llx (ADSP), %#llx (PCIe)\n",
		 cmd.adsp_addr, cmd.pcie_addr);

	return 0;
}

static void q6voice_mailbox_work_fn(struct work_struct *work)
{
	mutex_lock(&mailbox_lock);
	q6voice_mailbox_configure();
	mutex_unlock(&mailbox_lock);
}

/**
 * q6voice_mailbox_setup() - Make sure the ADSP knows the voice mailbox
 *
 * Return: 1 if there is an external modem with a mailbox, 0 if there is no
 * external modem, or a negative error code.
 */
int q6voice_mailbox_setup(void)
{
	int ret;

	mutex_lock(&mailbox_lock);
	if (!mailbox)
		ret = 0;
	else
		ret = q6voice_mailbox_configure() ?: 1;
	mutex_unlock(&mailbox_lock);

	return ret;
}
EXPORT_SYMBOL_GPL(q6voice_mailbox_setup);

static int q6voice_mailbox_mhi_probe(struct mhi_device *mhi_dev,
				     const struct mhi_device_id *id)
{
	mutex_lock(&mailbox_lock);
	if (voice_mhi) {
		mutex_unlock(&mailbox_lock);
		return -EBUSY;
	}
	voice_mhi = mhi_dev;
	configured = false;
	mutex_unlock(&mailbox_lock);

	schedule_work(&mailbox_work);

	return 0;
}

static void q6voice_mailbox_mhi_remove(struct mhi_device *mhi_dev)
{
	cancel_work_sync(&mailbox_work);

	mutex_lock(&mailbox_lock);
	if (voice_mhi == mhi_dev) {
		q6voice_mailbox_unmap();
		voice_mhi = NULL;
		configured = false;
	}
	mutex_unlock(&mailbox_lock);
}

static const struct mhi_device_id q6voice_mailbox_mhi_ids[] = {
	{ .chan = "AUDIO_VOICE_0" },
	{}
};
MODULE_DEVICE_TABLE(mhi, q6voice_mailbox_mhi_ids);

static struct mhi_driver q6voice_mailbox_mhi_driver = {
	.id_table = q6voice_mailbox_mhi_ids,
	.probe = q6voice_mailbox_mhi_probe,
	.remove = q6voice_mailbox_mhi_remove,
	.driver.name = "q6voice-mailbox",
};

static int q6voice_mailbox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct of_phandle_args args;
	struct q6voice_mailbox *mb;
	int ret;

	mb = devm_kzalloc(dev, sizeof(*mb), GFP_KERNEL);
	if (!mb)
		return -ENOMEM;

	mb->dev = dev;

	ret = of_parse_phandle_with_args(dev->of_node, "iommus", "#iommu-cells",
					 0, &args);
	if (ret)
		return dev_err_probe(dev, ret, "no stream ID\n");
	of_node_put(args.np);
	mb->sid_bits = (u64)(args.args[0] & SID_MASK) << 32;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	mb->pages = alloc_pages(GFP_KERNEL | __GFP_ZERO, get_order(MAILBOX_SIZE));
	if (!mb->pages)
		return -ENOMEM;

	mb->adsp_addr = dma_map_page(dev, mb->pages, 0, MAILBOX_SIZE,
				     DMA_BIDIRECTIONAL);
	if (dma_mapping_error(dev, mb->adsp_addr)) {
		ret = -ENOMEM;
		goto err_pages;
	}

	mutex_lock(&mailbox_lock);
	if (mailbox) {
		mutex_unlock(&mailbox_lock);
		ret = -EBUSY;
		goto err_unmap;
	}
	mailbox = mb;
	/* A new ADSP has to hear about the mailbox again */
	configured = false;
	mutex_unlock(&mailbox_lock);

	platform_set_drvdata(pdev, mb);
	schedule_work(&mailbox_work);

	return 0;

err_unmap:
	dma_unmap_page(dev, mb->adsp_addr, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
err_pages:
	__free_pages(mb->pages, get_order(MAILBOX_SIZE));
	return ret;
}

static void q6voice_mailbox_remove(struct platform_device *pdev)
{
	struct q6voice_mailbox *mb = platform_get_drvdata(pdev);

	cancel_work_sync(&mailbox_work);

	mutex_lock(&mailbox_lock);
	if (voice_mhi)
		q6voice_mailbox_unmap();
	mailbox = NULL;
	configured = false;
	mutex_unlock(&mailbox_lock);

	dma_unmap_page(&pdev->dev, mb->adsp_addr, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
	__free_pages(mb->pages, get_order(MAILBOX_SIZE));
}

static const struct of_device_id q6voice_mailbox_of_match[] = {
	{ .compatible = "qcom,q6voice-mailbox" },
	{}
};
MODULE_DEVICE_TABLE(of, q6voice_mailbox_of_match);

static struct platform_driver q6voice_mailbox_driver = {
	.probe = q6voice_mailbox_probe,
	.remove = q6voice_mailbox_remove,
	.driver = {
		.name = "q6voice-mailbox",
		.of_match_table = q6voice_mailbox_of_match,
	},
};

static int __init q6voice_mailbox_init(void)
{
	int ret;

	ret = platform_driver_register(&q6voice_mailbox_driver);
	if (ret)
		return ret;

	ret = mhi_driver_register(&q6voice_mailbox_mhi_driver);
	if (ret)
		platform_driver_unregister(&q6voice_mailbox_driver);

	return ret;
}
module_init(q6voice_mailbox_init);

static void __exit q6voice_mailbox_exit(void)
{
	mhi_driver_unregister(&q6voice_mailbox_mhi_driver);
	platform_driver_unregister(&q6voice_mailbox_driver);
}
module_exit(q6voice_mailbox_exit);

MODULE_DESCRIPTION("Q6Voice mailbox of an external modem");
MODULE_LICENSE("GPL");
