// SPDX-License-Identifier: GPL-2.0-only
/* The msm_pcie controls used by cnss2, on top of the 6.18 host driver */

#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/msm_pcie.h>
#include <linux/pci.h>
#include <linux/pcie-qcom.h>

static struct gpio_desc *msm_pcie_wake;

int msm_pcie_pm_control(enum msm_pcie_pm_opt pm_opt, u32 busnr, void *user,
			void *data, u32 options)
{
	switch (pm_opt) {
	case MSM_PCIE_SUSPEND:
		return qcom_pcie_link_suspend(user);
	case MSM_PCIE_RESUME:
		return qcom_pcie_link_resume(user);
	default:
		return 0;
	}
}

static irqreturn_t msm_pcie_wake_irq(int irq, void *data)
{
	struct msm_pcie_register_event *reg = data;

	reg->notify.event = MSM_PCIE_EVENT_WAKEUP;
	reg->notify.user = reg->user;
	reg->callback(&reg->notify);

	return IRQ_HANDLED;
}

/* Only WAKE# is reported: the device uses it while the link is suspended. */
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

	return 0;
}

int msm_pcie_deregister_event(struct msm_pcie_register_event *reg)
{
	int irq = gpiod_to_irq(msm_pcie_wake);

	disable_irq_wake(irq);
	free_irq(irq, reg);
	gpiod_put(msm_pcie_wake);

	return 0;
}
