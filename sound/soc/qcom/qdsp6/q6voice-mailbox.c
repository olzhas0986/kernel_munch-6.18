// SPDX-License-Identifier: GPL-2.0
/*
 * Voice mailbox of an external modem on PCIe, such as the SDX55 next to SM8250.
 *
 * The ADSP and the modem exchange voice packets in a buffer in the memory of
 * the host. The buffer is mapped for the ADSP (through the audio stream ID of
 * the SMMU) and for the modem (through the SMMU of its PCIe controller), and
 * the ADSP is told both addresses before a call starts.
 */

#include <linux/dma-mapping.h>
#include <linux/gfp.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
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
	struct device_node *pcie;
	struct page *pages;
	dma_addr_t adsp_addr;
	u64 sid_bits;

	/* The modem the buffer is mapped for, if any */
	struct pci_dev *pdev;
	dma_addr_t pcie_addr;

	struct notifier_block nb;
};

/* Protects mailbox and its modem */
static DEFINE_MUTEX(mailbox_lock);
static struct q6voice_mailbox *mailbox;

static bool q6voice_mailbox_is_modem(struct q6voice_mailbox *mb,
				     struct pci_dev *pdev)
{
	struct pci_host_bridge *bridge;

	if (pci_is_bridge(pdev))
		return false;

	bridge = pci_find_host_bridge(pdev->bus);
	return bridge && bridge->dev.parent &&
	       bridge->dev.parent->of_node == mb->pcie;
}

static void q6voice_mailbox_unmap(struct q6voice_mailbox *mb)
{
	if (!mb->pdev)
		return;

	dma_unmap_page(&mb->pdev->dev, mb->pcie_addr, MAILBOX_SIZE,
		       DMA_BIDIRECTIONAL);
	pci_dev_put(mb->pdev);
	mb->pdev = NULL;
}

static int q6voice_mailbox_map(struct q6voice_mailbox *mb)
{
	struct pci_dev *pdev = NULL;

	if (mb->pdev)
		return 0;

	for_each_pci_dev(pdev) {
		if (q6voice_mailbox_is_modem(mb, pdev) && pdev->dev.driver)
			break;
	}
	if (!pdev)
		return -ENODEV;

	mb->pcie_addr = dma_map_page(&pdev->dev, mb->pages, 0, MAILBOX_SIZE,
				     DMA_BIDIRECTIONAL);
	if (dma_mapping_error(&pdev->dev, mb->pcie_addr)) {
		pci_dev_put(pdev);
		return -ENOMEM;
	}

	mb->pdev = pdev;
	dev_dbg(mb->dev, "mapped for %s at %pad\n", pci_name(pdev),
		&mb->pcie_addr);
	return 0;
}

/**
 * q6voice_mailbox_setup() - Share the voice mailbox with ADSP and modem
 *
 * Return: 1 if the mailbox was set up, 0 if there is no external modem,
 * or a negative error code.
 */
int q6voice_mailbox_setup(void)
{
	struct vss_ipktexg_cmd_set_mailbox_memory_config cmd = {};
	struct q6voice_mailbox *mb;
	int ret;

	mutex_lock(&mailbox_lock);
	mb = mailbox;
	if (!mb) {
		ret = 0;
		goto out;
	}

	ret = q6voice_mailbox_map(mb);
	if (ret) {
		dev_err(mb->dev, "modem not found: %d\n", ret);
		goto out;
	}

	cmd.hdr.pkt_size = sizeof(cmd);
	cmd.hdr.opcode = VSS_IPKTEXG_CMD_SET_MAILBOX_MEMORY_CONFIG;
	cmd.adsp_addr = mb->adsp_addr | mb->sid_bits;
	cmd.pcie_addr = mb->pcie_addr;
	cmd.size = MAILBOX_SIZE;

	ret = q6voice_common_command(Q6VOICE_SERVICE_MVM, Q6VOICE_PATH_VOICE,
				     &cmd.hdr);
	if (ret) {
		dev_err(mb->dev, "failed to set mailbox: %d\n", ret);
		goto out;
	}

	dev_info(mb->dev, "mailbox at %#llx (ADSP), %#llx (PCIe)\n",
		cmd.adsp_addr, cmd.pcie_addr);
	ret = 1;
out:
	mutex_unlock(&mailbox_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(q6voice_mailbox_setup);

static int q6voice_mailbox_pci_notify(struct notifier_block *nb,
				      unsigned long action, void *data)
{
	struct q6voice_mailbox *mb = container_of(nb, struct q6voice_mailbox, nb);
	struct device *dev = data;

	if (action != BUS_NOTIFY_UNBIND_DRIVER && action != BUS_NOTIFY_DEL_DEVICE)
		return NOTIFY_DONE;

	mutex_lock(&mailbox_lock);
	if (mb->pdev && &mb->pdev->dev == dev)
		q6voice_mailbox_unmap(mb);
	mutex_unlock(&mailbox_lock);

	return NOTIFY_OK;
}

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

	mb->pcie = of_parse_phandle(dev->of_node, "qcom,pcie", 0);
	if (!mb->pcie)
		return dev_err_probe(dev, -EINVAL, "no PCIe controller\n");

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_node;

	mb->pages = alloc_pages(GFP_KERNEL | __GFP_ZERO, get_order(MAILBOX_SIZE));
	if (!mb->pages) {
		ret = -ENOMEM;
		goto err_node;
	}

	mb->adsp_addr = dma_map_page(dev, mb->pages, 0, MAILBOX_SIZE,
				     DMA_BIDIRECTIONAL);
	if (dma_mapping_error(dev, mb->adsp_addr)) {
		ret = -ENOMEM;
		goto err_pages;
	}

	mb->nb.notifier_call = q6voice_mailbox_pci_notify;
	ret = bus_register_notifier(&pci_bus_type, &mb->nb);
	if (ret)
		goto err_unmap;

	mutex_lock(&mailbox_lock);
	if (mailbox) {
		mutex_unlock(&mailbox_lock);
		ret = -EBUSY;
		goto err_notifier;
	}
	mailbox = mb;
	mutex_unlock(&mailbox_lock);

	platform_set_drvdata(pdev, mb);
	return 0;

err_notifier:
	bus_unregister_notifier(&pci_bus_type, &mb->nb);
err_unmap:
	dma_unmap_page(dev, mb->adsp_addr, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
err_pages:
	__free_pages(mb->pages, get_order(MAILBOX_SIZE));
err_node:
	of_node_put(mb->pcie);
	return ret;
}

static void q6voice_mailbox_remove(struct platform_device *pdev)
{
	struct q6voice_mailbox *mb = platform_get_drvdata(pdev);

	bus_unregister_notifier(&pci_bus_type, &mb->nb);

	mutex_lock(&mailbox_lock);
	mailbox = NULL;
	q6voice_mailbox_unmap(mb);
	mutex_unlock(&mailbox_lock);

	dma_unmap_page(&pdev->dev, mb->adsp_addr, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
	__free_pages(mb->pages, get_order(MAILBOX_SIZE));
	of_node_put(mb->pcie);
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
module_platform_driver(q6voice_mailbox_driver);

MODULE_DESCRIPTION("Q6Voice mailbox of an external modem");
MODULE_LICENSE("GPL");
