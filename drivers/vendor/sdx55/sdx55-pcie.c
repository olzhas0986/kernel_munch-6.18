// SPDX-License-Identifier: GPL-2.0-only

#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/pcie-qcom.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "../../pci/controller/dwc/pcie-designware.h"
#include "../../pci/pci.h"
#include "esoc/esoc_client.h"
#include "mhi/mhi.h"
#include "mhi/controllers/mhi_qcom.h"
#include "sdx55-pcie.h"

#define SDX55_PCIE_PARF		0x01c10000
#define SDX55_RESCAN_DELAY_MS	250
#define SDX55_RESCAN_ATTEMPTS	40
/* As msm-4.19 */
#define SDX55_LINK_UP_POLL_US	(5 * USEC_PER_MSEC)
#define SDX55_LINK_UP_TIMEOUT_US	(100 * USEC_PER_MSEC)
/* Time for the clients to take their own wakeup sources after WAKE# */
#define SDX55_WAKE_MS		500

struct sdx55_pcie {
	struct dw_pcie *pci;
	struct gpio_desc *wake;
	struct wakeup_source *ws;
	struct mutex lock;
	struct delayed_work scan;
	struct sdx55_esoc_client_hook hook;
	void (*retrain)(struct dw_pcie *pci);
	unsigned int attempts;
	bool ready;
	bool stopped;
	bool needs_reset;
};

bool sdx55_pcie_is_endpoint(struct pci_dev *pdev)
{
	struct device_node *node = dev_of_node(&pdev->dev);

	return pci_domain_nr(pdev->bus) == SDX55_PCI_DOMAIN &&
	       pdev->bus->number == SDX55_PCI_BUS && pdev->devfn == SDX55_PCI_DEVFN &&
	       pdev->vendor == SDX55_PCI_VENDOR && pdev->device == SDX55_PCI_DEVICE &&
	       of_device_is_compatible(node, SDX55_PCI_COMPATIBLE);
}

bool sdx55_pcie_link_valid(struct pci_dev *pdev)
{
	u32 id;

	/* DWC checks the Root Port's DLLLA before issuing downstream config. */
	return !pci_read_config_dword(pdev, PCI_VENDOR_ID, &id) &&
	       id == (SDX55_PCI_DEVICE << 16 | SDX55_PCI_VENDOR);
}

static struct pci_dev *sdx55_pcie_get_endpoint(void)
{
	struct pci_dev *pdev;

	pdev = pci_get_domain_bus_and_slot(SDX55_PCI_DOMAIN, SDX55_PCI_BUS, SDX55_PCI_DEVFN);
	if (pdev && !sdx55_pcie_is_endpoint(pdev)) {
		pci_dev_put(pdev);
		return NULL;
	}
	return pdev;
}

/* Take the link back from the ADSP. */
void sdx55_pcie_wake_link(void)
{
	struct pci_dev *pdev = sdx55_pcie_get_endpoint();

	if (!pdev)
		return;

	sdx55_mhi_arch_wake(pdev);
	pci_dev_put(pdev);
}

static void sdx55_pcie_rescan(struct sdx55_pcie *host)
{
	struct pci_dev *port;

	port = pci_get_slot(host->pci->pp.bridge->bus, PCI_DEVFN(0, 0));
	if (!port)
		return;

	if (port->subordinate) {
		if (list_empty(&port->subordinate->devices))
			pci_rescan_bus_bridge_resize(port);
		else
			pci_rescan_bus(port->subordinate);
	}

	pci_dev_put(port);
}

/*
 * The first scan may come before the end of the link training. A reset then
 * hits the modem in the middle of its boot and it does not come up any more.
 */
static bool sdx55_pcie_wait_link_up(struct sdx55_pcie *host)
{
	bool up;

	return !read_poll_timeout(dw_pcie_link_up, up, up, SDX55_LINK_UP_POLL_US,
				  SDX55_LINK_UP_TIMEOUT_US, false, host->pci);
}

static void sdx55_pcie_scan(struct work_struct *work)
{
	struct sdx55_pcie *host = container_of(to_delayed_work(work),
					      struct sdx55_pcie, scan);
	struct pci_dev *pdev;
	bool failed = false;
	int ret = -ENOLINK;

	mutex_lock(&host->lock);
	if (!host->ready || host->stopped)
		goto unlock;

	pci_lock_rescan_remove();
	sdx55_pcie_wake_link();
	pdev = sdx55_pcie_get_endpoint();
	if (host->needs_reset && pdev) {
		if (!qcom_pcie_link_resume(pdev))
			host->needs_reset = false;
	} else if (host->needs_reset ||
	    (host->attempts == SDX55_RESCAN_ATTEMPTS && !sdx55_pcie_wait_link_up(host))) {
		host->retrain(host->pci);
		host->needs_reset = false;
	}
	pci_dev_put(pdev);

	if (dw_pcie_link_up(host->pci)) {
		pdev = sdx55_pcie_get_endpoint();
		if (!pdev) {
			sdx55_pcie_rescan(host);
			pdev = sdx55_pcie_get_endpoint();
		}

		if (pdev) {
			ret = sdx55_mhi_arch_power_on(pdev);
			if (ret == -ENODEV && device_attach(&pdev->dev) > 0)
				ret = sdx55_mhi_arch_power_on(pdev);
			pci_dev_put(pdev);
		}
	}
	pci_unlock_rescan_remove();

	if (ret && --host->attempts) {
		queue_delayed_work(system_freezable_wq, &host->scan,
				   msecs_to_jiffies(SDX55_RESCAN_DELAY_MS));
	} else if (ret) {
		dev_warn(host->pci->dev, "SDX55 PCIe link or MHI unavailable: %d\n", ret);
		failed = true;
	}
unlock:
	mutex_unlock(&host->lock);
	if (failed)
		sdx55_esoc_link_failed();
}

static void sdx55_pcie_schedule(struct sdx55_pcie *host)
{
	lockdep_assert_held(&host->lock);
	host->attempts = SDX55_RESCAN_ATTEMPTS;
	if (host->ready)
		mod_delayed_work(system_freezable_wq, &host->scan, 0);
}

static irqreturn_t sdx55_pcie_wake_irq(int irq, void *data)
{
	struct sdx55_pcie *host = data;

	pm_wakeup_ws_event(host->ws, SDX55_WAKE_MS, true);

	mutex_lock(&host->lock);
	if (!host->stopped)
		sdx55_pcie_schedule(host);
	mutex_unlock(&host->lock);
	return IRQ_HANDLED;
}

static bool sdx55_pcie_sbl_ready(void *data)
{
	struct sdx55_pcie *host = data;
	struct mhi_controller *controller;
	struct pci_dev *pdev;
	bool ready = false;

	mutex_lock(&host->lock);
	pdev = host->ready && !host->stopped ? sdx55_pcie_get_endpoint() : NULL;
	if (pdev) {
		device_lock(&pdev->dev);
		controller = sdx55_mhi_pci_controller(pdev);
		if (controller && sdx55_pcie_link_valid(pdev)) {
			read_lock_bh(&controller->pm_lock);
			ready = !controller->power_down &&
				controller->dev_state == MHI_STATE_M0 &&
				controller->ee == MHI_EE_SBL;
			read_unlock_bh(&controller->pm_lock);
		}
		device_unlock(&pdev->dev);
		pci_dev_put(pdev);
	}
	mutex_unlock(&host->lock);
	return ready;
}

static int sdx55_pcie_power_on(void *data, unsigned int flags)
{
	struct sdx55_pcie *host = data;

	mutex_lock(&host->lock);
	host->needs_reset |= host->stopped;
	host->stopped = false;
	sdx55_pcie_schedule(host);
	mutex_unlock(&host->lock);
	return 0;
}

static void sdx55_pcie_power_off(void *data, unsigned int flags)
{
	struct sdx55_pcie *host = data;
	struct pci_dev *pdev;
	int ret;

	mutex_lock(&host->lock);
	host->stopped = true;
	cancel_delayed_work(&host->scan);
	if (host->ready) {
		pci_lock_rescan_remove();
		pdev = sdx55_pcie_get_endpoint();
		if (pdev) {
			sdx55_mhi_arch_power_off(pdev, !(flags & ESOC_HOOK_MDM_CRASH));
			/* As msm-4.19: the modem is reset with the link off. */
			ret = qcom_pcie_link_suspend(pdev);
			if (ret)
				dev_warn(host->pci->dev, "the SDX55 link stays on: %d\n", ret);
			pci_dev_put(pdev);
		}
		pci_unlock_rescan_remove();
	}
	mutex_unlock(&host->lock);
}

static void sdx55_pcie_crash(void *data)
{
	struct sdx55_pcie *host = data;
	struct pci_dev *pdev;

	mutex_lock(&host->lock);
	pdev = host->ready ? sdx55_pcie_get_endpoint() : NULL;
	if (pdev) {
		sdx55_mhi_arch_crash(pdev);
		pci_dev_put(pdev);
	}
	mutex_unlock(&host->lock);
}

static u64 sdx55_pcie_get_link_id(void *data)
{
	/* Numeric form of 0306_02.01.00: device, domain, bus, slot. */
	return (u64)SDX55_PCI_DEVICE << 24 | SDX55_PCI_DOMAIN << 16 |
	       SDX55_PCI_BUS << 8 | PCI_SLOT(SDX55_PCI_DEVFN);
}

static void sdx55_pcie_cancel_scan(void *data)
{
	struct sdx55_pcie *host = data;

	cancel_delayed_work_sync(&host->scan);
}

static void sdx55_pcie_unregister_ws(void *data)
{
	wakeup_source_unregister(data);
}

struct sdx55_pcie *sdx55_pcie_prepare(struct dw_pcie *pci,
				     void (*retrain)(struct dw_pcie *pci))
{
	struct device *dev = pci->dev;
	struct device_node *endpoint = NULL;
	struct sdx55_pcie *host;
	struct resource *parf;
	u32 domain, boot_option;
	int irq, ret;

	parf = platform_get_resource_byname(to_platform_device(dev), IORESOURCE_MEM, "parf");
	if (!parf || parf->start != SDX55_PCIE_PARF ||
	    !of_device_is_compatible(dev->of_node, "qcom,pcie-sm8250") ||
	    of_property_read_u32(dev->of_node, "linux,pci-domain", &domain) ||
	    domain != SDX55_PCI_DOMAIN ||
	    of_property_read_u32(dev->of_node, "qcom,boot-option", &boot_option) ||
	    boot_option != 1)
		return NULL;

	for_each_available_child_of_node_scoped(dev->of_node, port) {
		if (!of_node_is_type(port, "pci"))
			continue;

		for_each_available_child_of_node_scoped(port, child)
			if (of_device_is_compatible(child, SDX55_PCI_COMPATIBLE)) {
				endpoint = of_node_get(child);
				break;
			}

		if (endpoint)
			break;
	}

	if (!endpoint)
		return NULL;

	host = devm_kzalloc(dev, sizeof(*host), GFP_KERNEL);
	if (!host) {
		of_node_put(endpoint);
		return ERR_PTR(-ENOMEM);
	}

	host->pci = pci;
	host->retrain = retrain;
	mutex_init(&host->lock);
	INIT_DELAYED_WORK(&host->scan, sdx55_pcie_scan);
	ret = devm_add_action_or_reset(dev, sdx55_pcie_cancel_scan, host);
	if (ret)
		goto put_node;

	host->wake = devm_gpiod_get(dev, "wake", GPIOD_IN);
	if (IS_ERR(host->wake)) {
		ret = PTR_ERR(host->wake);
		goto put_node;
	}

	host->ws = wakeup_source_register(dev, "sdx55-pcie-wake");
	if (!host->ws) {
		ret = -ENOMEM;
		goto put_node;
	}
	ret = devm_add_action_or_reset(dev, sdx55_pcie_unregister_ws, host->ws);
	if (ret)
		goto put_node;

	irq = gpiod_to_irq(host->wake);
	if (irq < 0) {
		ret = irq;
		goto put_node;
	}

	ret = devm_request_threaded_irq(dev, irq, NULL, sdx55_pcie_wake_irq,
					IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
					"sdx55-pcie-wake", host);
	if (ret)
		goto put_node;

	/* The modem pulls WAKE# for a call or a message while its link is off. */
	ret = enable_irq_wake(irq);
	if (ret)
		dev_warn(dev, "WAKE# cannot wake the system: %d\n", ret);

	host->hook = (struct sdx55_esoc_client_hook) {
		.priv = host,
		.esoc_link_sbl_ready = sdx55_pcie_sbl_ready,
		.esoc_link_power_on = sdx55_pcie_power_on,
		.esoc_link_power_off = sdx55_pcie_power_off,
		.esoc_link_get_id = sdx55_pcie_get_link_id,
		.esoc_link_mdm_crash = sdx55_pcie_crash,
	};
	ret = devm_sdx55_esoc_register_client(dev, endpoint, &host->hook);
put_node:
	of_node_put(endpoint);
	return ret ? ERR_PTR(ret) : host;
}

void sdx55_pcie_host_ready(struct sdx55_pcie *host)
{
	if (!host)
		return;

	mutex_lock(&host->lock);
	host->ready = true;
	if (!host->stopped &&
	    (host->attempts || gpiod_get_value_cansleep(host->wake) > 0))
		sdx55_pcie_schedule(host);
	mutex_unlock(&host->lock);
}
