// SPDX-License-Identifier: GPL-2.0-only
/* The msm_pcie controls used by cnss2, on top of the 6.18 host driver */

#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/msm_pcie.h>
#include <linux/pci.h>
#include <linux/pcie-qcom.h>

/* As the device tree of msm-4.19 */
#define MSM_PCIE_WLAN_RC		0
#define MSM_PCIE_WLAN_L1SS_TIMEOUT_MS	10

static struct gpio_desc *msm_pcie_wake;
static struct msm_pcie_register_event *msm_pcie_reg;
static bool msm_pcie_with_drv;

static int msm_pcie_drv_request(bool enable)
{
	return qcom_pcie_drv_request(MSM_PCIE_WLAN_RC, MSM_PCIE_WLAN_L1SS_TIMEOUT_MS,
				     enable);
}

static void msm_pcie_notify(struct msm_pcie_register_event *reg,
			    enum msm_pcie_event event)
{
	struct msm_pcie_notify notify = {
		.event = event,
		.user = reg->user,
	};

	if (reg->events & event)
		reg->callback(&notify);
}

int msm_pcie_pm_control(enum msm_pcie_pm_opt pm_opt, u32 busnr, void *user,
			void *data, u32 options)
{
	struct pci_dev *pdev = user;
	int ret;

	switch (pm_opt) {
	case MSM_PCIE_DRV_SUSPEND:
		ret = qcom_pcie_drv_suspend(pdev, msm_pcie_drv_request);
		msm_pcie_with_drv = !ret;
		return ret;
	case MSM_PCIE_SUSPEND:
		return qcom_pcie_link_suspend(pdev);
	case MSM_PCIE_RESUME:
		if (!msm_pcie_with_drv)
			return qcom_pcie_link_resume(pdev);

		/* The link is usable after an error too, except for -ENOLINK. */
		msm_pcie_with_drv = false;
		ret = qcom_pcie_drv_resume(pdev, msm_pcie_drv_request);
		if (ret)
			pci_err(pdev, "the ADSP did not return the link: %d\n", ret);
		if (ret == -ENOLINK)
			msm_pcie_notify(msm_pcie_reg, MSM_PCIE_EVENT_LINKDOWN);
		return 0;
	default:
		return 0;
	}
}

static irqreturn_t msm_pcie_wake_irq(int irq, void *data)
{
	msm_pcie_notify(data, MSM_PCIE_EVENT_WAKEUP);

	return IRQ_HANDLED;
}

static int msm_pcie_drv_event(struct notifier_block *nb, unsigned long connected,
			      void *data)
{
	msm_pcie_notify(msm_pcie_reg, connected ? MSM_PCIE_EVENT_DRV_CONNECT :
						  MSM_PCIE_EVENT_DRV_DISCONNECT);

	return NOTIFY_OK;
}

static struct notifier_block msm_pcie_drv_nb = {
	.notifier_call = msm_pcie_drv_event,
};

/*
 * Reported are WAKE#, which the device uses while the link is off, and whether
 * the ADSP can take the link.
 */
int msm_pcie_register_event(struct msm_pcie_register_event *reg)
{
	struct pci_dev *pdev = reg->user;
	struct device *rc = pci_find_host_bridge(pdev->bus)->dev.parent;
	int irq, ret;

	msm_pcie_wake = gpiod_get(rc, "wake", GPIOD_IN);
	if (IS_ERR(msm_pcie_wake))
		return PTR_ERR(msm_pcie_wake);

	irq = gpiod_to_irq(msm_pcie_wake);
	ret = irq < 0 ? irq : request_irq(irq, msm_pcie_wake_irq,
					  IRQF_TRIGGER_FALLING, "cnss-pcie-wake", reg);
	if (ret) {
		gpiod_put(msm_pcie_wake);
		return ret;
	}
	enable_irq_wake(irq);

	msm_pcie_reg = reg;
	qcom_pcie_drv_register_notifier(&msm_pcie_drv_nb);

	return 0;
}

int msm_pcie_deregister_event(struct msm_pcie_register_event *reg)
{
	int irq = gpiod_to_irq(msm_pcie_wake);

	qcom_pcie_drv_unregister_notifier(&msm_pcie_drv_nb);
	disable_irq_wake(irq);
	free_irq(irq, reg);
	gpiod_put(msm_pcie_wake);

	return 0;
}
