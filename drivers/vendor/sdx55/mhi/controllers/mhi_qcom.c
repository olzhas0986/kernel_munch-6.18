// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2018-2020, The Linux Foundation. All rights reserved. */

#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/ktime.h>
#include <linux/log2.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/pcie-qcom.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>

#include "../../esoc/esoc_client.h"
#include "../../sdx55-pcie.h"
#include "../mhi.h"
#include "mhi_qcom.h"

#define SDX55_MHI_BAR		0
#define SDX55_MHI_BUSY_MS	100
#define SDX55_MHI_XO_HZ		19200000
#define SDX55_MHI_SFR_LEN	256
/* As msm-4.19 */
#define SDX55_MHI_IDLE_MS	250

static struct pci_driver sdx55_mhi_driver;

struct mhi_controller *sdx55_mhi_pci_controller(struct pci_dev *pdev)
{
	if (pdev->driver != &sdx55_mhi_driver)
		return NULL;

	return pci_get_drvdata(pdev);
}

static int sdx55_mhi_link_status(struct mhi_controller *controller, void *data)
{
	struct sdx55_mhi_pci *priv = data;
	u16 status;

	if (pcie_capability_read_word(priv->pdev->bus->self, PCI_EXP_LNKSTA, &status) ||
	    !(status & PCI_EXP_LNKSTA_DLLLA))
		return -ENOLINK;
	return 0;
}

/*
 * Runtime PM is that of the MHI device: the PCI core must not touch the config
 * space of an endpoint whose link is with the ADSP.
 */
static struct device *sdx55_mhi_pm_dev(struct mhi_controller *controller)
{
	return &controller->mhi_dev->dev;
}

static int sdx55_mhi_runtime_get(struct mhi_controller *controller, void *data)
{
	pm_runtime_get(sdx55_mhi_pm_dev(controller));
	return 0;
}

static void sdx55_mhi_runtime_put(struct mhi_controller *controller, void *data)
{
	pm_runtime_put_autosuspend(sdx55_mhi_pm_dev(controller));
}

/* Without the ADSP the link stays on, and so it does during a call. */
static bool sdx55_mhi_may_suspend(struct mhi_controller *controller)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);

	return priv->started && controller->ee == MHI_EE_AMSS &&
	       !atomic_read(&controller->dev_wake) && sdx55_drv_connected();
}

static int sdx55_mhi_link_suspend(struct mhi_controller *controller)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	int ret;

	ret = qcom_pcie_drv_suspend(priv->pdev, sdx55_drv_request);
	if (ret)
		dev_warn_ratelimited(controller->dev, "the ADSP did not take the link: %d\n",
				     ret);
	priv->handed_over = !ret;

	return ret;
}

static int sdx55_mhi_link_resume(struct mhi_controller *controller)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	int ret;

	priv->handed_over = false;
	ret = qcom_pcie_drv_resume(priv->pdev, sdx55_drv_request);
	if (ret)
		dev_err(controller->dev, "the ADSP did not return the link: %d\n", ret);

	/* After any other error the link is usable. */
	return ret == -ENOLINK ? ret : 0;
}

static int sdx55_mhi_runtime_suspend(struct device *dev)
{
	struct mhi_controller *controller = sdx55_to_mhi_device(dev)->mhi_cntrl;

	guard(mutex)(&controller->pm_mutex);

	if (!sdx55_mhi_may_suspend(controller) ||
	    sdx55_mhi_pm_fast_suspend(controller, true))
		goto busy;

	if (!sdx55_mhi_link_suspend(controller))
		return 0;

	sdx55_mhi_pm_fast_resume(controller, true);
busy:
	pm_runtime_mark_last_busy(dev);
	return -EBUSY;
}

static int sdx55_mhi_runtime_resume(struct device *dev)
{
	struct mhi_controller *controller = sdx55_to_mhi_device(dev)->mhi_cntrl;
	int ret;

	guard(mutex)(&controller->pm_mutex);

	ret = sdx55_mhi_link_resume(controller);
	if (!ret)
		ret = sdx55_mhi_pm_fast_resume(controller, true);
	if (ret)
		dev_err(controller->dev, "failed to resume MHI: %d\n", ret);

	return 0;
}

static struct dev_pm_domain sdx55_mhi_pm_domain = {
	.ops = {
		RUNTIME_PM_OPS(sdx55_mhi_runtime_suspend, sdx55_mhi_runtime_resume, NULL)
	},
};

static void sdx55_mhi_pm_init(struct mhi_controller *controller)
{
	struct device *dev = sdx55_mhi_pm_dev(controller);

	dev_pm_domain_set(dev, &sdx55_mhi_pm_domain);
	pm_runtime_set_autosuspend_delay(dev, SDX55_MHI_IDLE_MS);
	pm_runtime_use_autosuspend(dev);
	/* Until the modem runs its own firmware. */
	pm_runtime_get_noresume(dev);
	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
}

static void sdx55_mhi_pm_deinit(struct mhi_controller *controller)
{
	struct device *dev = sdx55_mhi_pm_dev(controller);

	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	pm_runtime_put_noidle(dev);
	pm_runtime_dont_use_autosuspend(dev);
	dev_pm_domain_set(dev, NULL);
}

/* Bring the link back if it is with the ADSP. */
void sdx55_mhi_pci_wake(struct mhi_controller *controller)
{
	struct device *dev = sdx55_mhi_pm_dev(controller);

	pm_runtime_get_sync(dev);
	pm_runtime_put_autosuspend(dev);
}

/*
 * The modem changes from the PCIe setup of its boot loader to its own one when
 * the link goes off for the first time. Before that it never requests L1.
 */
static int sdx55_mhi_cycle_link(struct mhi_controller *controller)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	int tries = DIV_ROUND_UP(controller->timeout_ms, SDX55_MHI_BUSY_MS);
	struct pci_dev *pdev = priv->pdev;
	int ret;

	guard(mutex)(&controller->pm_mutex);

	/* A client may still be closing its boot loader channel. */
	do {
		ret = sdx55_mhi_pm_suspend(controller);
		if (ret != -EBUSY)
			break;
		msleep(SDX55_MHI_BUSY_MS);
	} while (--tries);
	if (ret)
		return ret;

	pci_save_state(pdev);
	pci_clear_master(pdev);
	pdev->dev_flags &= ~PCI_DEV_FLAGS_NO_D3;
	pci_set_power_state(pdev, PCI_D3hot);
	pdev->dev_flags |= PCI_DEV_FLAGS_NO_D3;

	/* If the link stays on, the modem only has to leave D3hot and M3. */
	ret = qcom_pcie_link_suspend(pdev);
	if (ret)
		dev_warn(&pdev->dev, "failed to switch the link off: %d\n", ret);
	ret = qcom_pcie_link_resume(pdev);
	if (ret)
		return ret;

	pci_set_power_state(pdev, PCI_D0);
	pci_restore_state(pdev);
	pci_set_master(pdev);

	return sdx55_mhi_pm_resume(controller);
}

static void sdx55_mhi_status(struct mhi_controller *controller, void *data,
			     enum MHI_CB reason)
{
	struct sdx55_mhi_pci *priv = data;
	int ret;

	dev_dbg(controller->dev, "MHI status %u\n", reason);
	if (reason == MHI_CB_BOOTUP_TIMEOUT)
		sdx55_esoc_link_failed();
	if (reason != MHI_CB_EE_MISSION_MODE)
		return;

	ret = sdx55_mhi_cycle_link(controller);
	if (!ret)
		ret = pci_enable_link_state(priv->pdev, PCIE_LINK_STATE_L1 |
					    PCIE_LINK_STATE_L1_1 | PCIE_LINK_STATE_L1_2);
	if (ret) {
		dev_err(controller->dev, "the modem link will not sleep: %d\n", ret);
		return;
	}

	if (!priv->runtime_pm) {
		priv->runtime_pm = true;
		sdx55_mhi_runtime_put(controller, data);
	}
}

static int sdx55_mhi_keep_link_active(struct mhi_controller *controller, void *data)
{
	/* Time reads only lose the exit latency of L1 in accuracy. */
	return 0;
}

/* The modem asks for the link speed it needs, Gen1 when it is idle. */
static int sdx55_mhi_bw_scale(struct mhi_controller *controller,
			      struct mhi_link_info *link_info)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	enum pci_bus_speed speed;

	switch (link_info->target_link_speed) {
	case PCI_EXP_LNKSTA_CLS_2_5GB:
		speed = PCIE_SPEED_2_5GT;
		break;
	case PCI_EXP_LNKSTA_CLS_5_0GB:
		speed = PCIE_SPEED_5_0GT;
		break;
	case PCI_EXP_LNKSTA_CLS_8_0GB:
		speed = PCIE_SPEED_8_0GT;
		break;
	default:
		return -EINVAL;
	}

	return qcom_pcie_set_link_speed(priv->pdev, speed);
}

static u64 sdx55_mhi_time_get(struct mhi_controller *controller, void *data)
{
	return mul_u64_u32_div(ktime_get_raw_ns(), SDX55_MHI_XO_HZ, NSEC_PER_SEC);
}

int sdx55_mhi_pci_start(struct mhi_controller *controller)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	struct pci_dev *pdev = priv->pdev;
	int boot_error, ret;

	if (!sdx55_pcie_link_valid(pdev))
		return -ENOLINK;
	if (priv->started) {
		boot_error = READ_ONCE(controller->boot_error);
		if (!boot_error)
			return 0;

		/* With no firmware transfer, the endpoint is still in PBL. */
		sdx55_mhi_pci_stop(controller, boot_error != -ENOENT);
	}

	if (priv->saved_state) {
		ret = pci_load_saved_state(pdev, priv->saved_state);
		if (ret)
			return ret;

		pci_restore_state(pdev);
		pci_set_master(pdev);
	}

	ret = sdx55_mhi_async_power_up(controller);
	if (!ret)
		priv->started = true;

	return ret;
}

void sdx55_mhi_pci_stop(struct mhi_controller *controller, bool graceful)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	struct device *dev = sdx55_mhi_pm_dev(controller);
	bool link_valid;

	if (!priv->started)
		return;

	pm_runtime_get_sync(dev);

	/* Stop endpoint DMA before unmapping channels and freeing contexts. */
	link_valid = sdx55_pcie_link_valid(priv->pdev);
	if (link_valid)
		pci_clear_master(priv->pdev);
	sdx55_mhi_power_down(controller, graceful && link_valid);
	priv->started = false;

	/* The next start needs one reference, see sdx55_mhi_pm_init(). */
	if (!priv->runtime_pm)
		pm_runtime_put_noidle(dev);
	priv->runtime_pm = false;
}

static void sdx55_mhi_log_pci_msi(struct pci_dev *pdev)
{
	int cap = pdev->msi_cap;
	u32 addr_lo = 0, addr_hi = 0;
	u16 flags = 0, data = 0;
	int ret;

	ret = pci_read_config_word(pdev, cap + PCI_MSI_FLAGS, &flags);
	if (!ret)
		ret = pci_read_config_dword(pdev, cap + PCI_MSI_ADDRESS_LO, &addr_lo);
	if (!ret && (flags & PCI_MSI_FLAGS_64BIT))
		ret = pci_read_config_dword(pdev, cap + PCI_MSI_ADDRESS_HI, &addr_hi);
	if (!ret)
		ret = pci_read_config_word(pdev, cap + ((flags & PCI_MSI_FLAGS_64BIT) ?
					   PCI_MSI_DATA_64 : PCI_MSI_DATA_32), &data);

	dev_info(&pdev->dev, "MHI PCI MSI address=0x%08x%08x data=0x%x flags=0x%x ret=%d\n",
		 addr_hi, addr_lo, data, flags, ret);
}

static int sdx55_mhi_pci_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct device *dev = &pdev->dev;
	struct mhi_controller *controller;
	struct sdx55_mhi_pci *priv;
	void __iomem *regs;
	int i, ret;

	if (!sdx55_pcie_is_endpoint(pdev))
		return -ENODEV;

	ret = pcim_enable_device(pdev);
	if (ret)
		return ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	regs = pcim_iomap_region(pdev, SDX55_MHI_BAR, "sdx55_mhi");
	if (IS_ERR(regs))
		return PTR_ERR(regs);

	/* The states below L1 follow when the modem has booted. */
	pci_disable_link_state(pdev, PCIE_LINK_STATE_L0S | PCIE_LINK_STATE_CLKPM);
	pci_set_master(pdev);

	controller = sdx55_mhi_alloc_controller(sizeof(*priv));
	if (!controller)
		return -ENOMEM;

	priv = sdx55_mhi_controller_get_devdata(controller);
	priv->pdev = pdev;
	controller->dev = dev;
	controller->of_node = dev_of_node(dev);
	controller->dev_id = pdev->device;
	controller->domain = pci_domain_nr(pdev->bus);
	controller->bus = pdev->bus->number;
	controller->slot = PCI_SLOT(pdev->devfn);
	controller->iova_start = 0;
	controller->iova_stop = DMA_BIT_MASK(32);
	controller->fw_image = "sdx55m/sbl1.mbn";
	if (of_property_read_bool(controller->of_node, "mhi,sfr-support"))
		controller->sfr_len = SDX55_MHI_SFR_LEN;
	controller->runtime_get = sdx55_mhi_runtime_get;
	controller->runtime_put = sdx55_mhi_runtime_put;
	controller->status_cb = sdx55_mhi_status;
	controller->link_status = sdx55_mhi_link_status;
	controller->lpm_disable = sdx55_mhi_keep_link_active;
	controller->lpm_enable = sdx55_mhi_keep_link_active;
	controller->time_get = sdx55_mhi_time_get;
	controller->bw_scale = sdx55_mhi_bw_scale;
	controller->local_timer_freq = SDX55_MHI_XO_HZ;
	controller->remote_timer_freq = SDX55_MHI_XO_HZ;

	ret = sdx55_of_register_mhi_controller(controller);
	if (ret)
		goto free_controller;

	controller->regs = regs;
	controller->base_addr = pci_resource_start(pdev, SDX55_MHI_BAR);
	controller->len = pci_resource_len(pdev, SDX55_MHI_BAR);

	/* MSI allocates a power-of-two block covering the highest DT index. */
	ret = pci_alloc_irq_vectors(pdev, controller->msi_required,
				    roundup_pow_of_two(controller->msi_required),
				    PCI_IRQ_MSI);
	if (ret < 0)
		goto unregister_controller;

	controller->msi_allocated = ret;
	controller->irq = devm_kcalloc(dev, ret, sizeof(*controller->irq), GFP_KERNEL);
	if (!controller->irq) {
		ret = -ENOMEM;
		goto free_vectors;
	}

	for (i = 0; i < controller->msi_allocated; i++) {
		ret = pci_irq_vector(pdev, i);
		if (ret < 0)
			goto free_vectors;
		controller->irq[i] = ret;
	}
	sdx55_mhi_log_pci_msi(pdev);

	ret = pci_save_state(pdev);
	if (ret)
		goto free_vectors;

	priv->saved_state = pci_store_saved_state(pdev);
	if (!priv->saved_state) {
		ret = -ENOMEM;
		goto free_vectors;
	}

	sdx55_mhi_pm_init(controller);
	ret = sdx55_mhi_async_power_up(controller);
	if (ret)
		goto stop_pm;

	priv->started = true;
	priv->no_d3 = pdev->dev_flags & PCI_DEV_FLAGS_NO_D3;
	pdev->dev_flags |= PCI_DEV_FLAGS_NO_D3;
	pci_set_drvdata(pdev, controller);
	return 0;

stop_pm:
	sdx55_mhi_pm_deinit(controller);
	kfree(priv->saved_state);
free_vectors:
	pci_free_irq_vectors(pdev);
unregister_controller:
	sdx55_mhi_unregister_mhi_controller(controller);
free_controller:
	sdx55_mhi_free_controller(controller);
	return dev_err_probe(dev, ret, "failed to start SDX55 MHI\n");
}

static void sdx55_mhi_pci_remove(struct pci_dev *pdev)
{
	struct mhi_controller *controller = pci_get_drvdata(pdev);
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);

	sdx55_mhi_pci_stop(controller, true);
	sdx55_mhi_pm_deinit(controller);
	pci_set_drvdata(pdev, NULL);
	kfree(priv->saved_state);
	pci_free_irq_vectors(pdev);
	sdx55_mhi_unregister_mhi_controller(controller);
	if (!priv->no_d3)
		pdev->dev_flags &= ~PCI_DEV_FLAGS_NO_D3;
	sdx55_mhi_free_controller(controller);
}

static int sdx55_mhi_pci_suspend(struct device *dev)
{
	struct mhi_controller *controller = dev_get_drvdata(dev);
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	int ret;

	/* The PCI core needs the config space until the noirq phase. */
	pm_runtime_get_sync(sdx55_mhi_pm_dev(controller));

	guard(mutex)(&controller->pm_mutex);

	/*
	 * Without the ADSP the link stays on. The same goes for a client that
	 * holds the modem awake. During a call it is the audio driver: the ADSP
	 * exchanges the voice over this link while the CPUs sleep.
	 */
	if (!sdx55_mhi_may_suspend(controller))
		return 0;

	ret = sdx55_mhi_pm_fast_suspend(controller, true);
	if (ret == -EBUSY) {
		sdx55_mhi_runtime_put(controller, priv);
		return ret;
	}
	/* A modem in an error state must not keep the system awake. */
	if (ret)
		dev_warn(dev, "failed to suspend MHI: %d\n", ret);
	priv->fast_suspended = !ret;

	return 0;
}

static int sdx55_mhi_pci_resume(struct device *dev)
{
	struct mhi_controller *controller = dev_get_drvdata(dev);
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(controller);
	int ret = 0;

	guard(mutex)(&controller->pm_mutex);

	if (priv->fast_suspended) {
		ret = sdx55_mhi_pm_fast_resume(controller, true);
		if (ret)
			dev_err(dev, "failed to resume MHI: %d\n", ret);
	}
	priv->fast_suspended = false;
	sdx55_mhi_runtime_put(controller, priv);

	return ret;
}

/*
 * The ADSP gets the link after the PCI core has suspended the Root Port and
 * gives it back before the core resumes it.
 */
static int sdx55_mhi_pci_suspend_noirq(struct device *dev)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(dev_get_drvdata(dev));
	struct pci_dev *pdev = priv->pdev;
	int ret;

	/* With the state saved, the PCI core leaves the device alone. */
	ret = pci_save_state(pdev);
	if (ret || !priv->fast_suspended)
		return ret;

	sdx55_mhi_link_suspend(dev_get_drvdata(dev));
	pdev->skip_bus_pm = true;

	return 0;
}

static int sdx55_mhi_pci_resume_noirq(struct device *dev)
{
	struct sdx55_mhi_pci *priv = sdx55_mhi_controller_get_devdata(dev_get_drvdata(dev));

	/* Without the link MHI stays suspended. */
	if (priv->handed_over && sdx55_mhi_link_resume(dev_get_drvdata(dev)))
		priv->fast_suspended = false;

	return 0;
}

static const struct dev_pm_ops sdx55_mhi_pci_pm_ops = {
	SYSTEM_SLEEP_PM_OPS(sdx55_mhi_pci_suspend, sdx55_mhi_pci_resume)
	NOIRQ_SYSTEM_SLEEP_PM_OPS(sdx55_mhi_pci_suspend_noirq,
				  sdx55_mhi_pci_resume_noirq)
};

static const struct pci_device_id sdx55_mhi_pci_ids[] = {
	{ PCI_DEVICE(SDX55_PCI_VENDOR, SDX55_PCI_DEVICE) },
	{}
};
MODULE_DEVICE_TABLE(pci, sdx55_mhi_pci_ids);

static struct pci_driver sdx55_mhi_driver = {
	.name = "sdx55_mhi_pci",
	.id_table = sdx55_mhi_pci_ids,
	.probe = sdx55_mhi_pci_probe,
	.remove = sdx55_mhi_pci_remove,
	.driver.pm = pm_sleep_ptr(&sdx55_mhi_pci_pm_ops),
};
module_pci_driver(sdx55_mhi_driver);

MODULE_FIRMWARE("sdx55m/sbl1.mbn");
MODULE_LICENSE("GPL");
