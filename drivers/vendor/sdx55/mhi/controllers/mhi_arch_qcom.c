// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2018-2020, The Linux Foundation. All rights reserved. */

#include <linux/pci.h>

#include "../mhi.h"
#include "mhi_qcom.h"

/* Serialize ESOC notifications with PCI probe and unbind. */
int sdx55_mhi_arch_power_on(struct pci_dev *pdev)
{
	struct mhi_controller *controller;
	int ret = -ENODEV;

	device_lock(&pdev->dev);
	controller = sdx55_mhi_pci_controller(pdev);
	if (controller)
		ret = sdx55_mhi_pci_start(controller);
	device_unlock(&pdev->dev);
	return ret;
}

void sdx55_mhi_arch_power_off(struct pci_dev *pdev, bool graceful)
{
	struct mhi_controller *controller;

	device_lock(&pdev->dev);
	controller = sdx55_mhi_pci_controller(pdev);
	if (controller)
		sdx55_mhi_pci_stop(controller, graceful);
	device_unlock(&pdev->dev);
}

void sdx55_mhi_arch_crash(struct pci_dev *pdev)
{
	struct mhi_controller *controller;
	struct sdx55_mhi_pci *priv;

	device_lock(&pdev->dev);
	controller = sdx55_mhi_pci_controller(pdev);
	if (controller) {
		priv = sdx55_mhi_controller_get_devdata(controller);
		if (priv->started)
			sdx55_mhi_control_error(controller);
	}
	device_unlock(&pdev->dev);
}

void sdx55_mhi_arch_wake(struct pci_dev *pdev)
{
	struct mhi_controller *controller;

	device_lock(&pdev->dev);
	controller = sdx55_mhi_pci_controller(pdev);
	if (controller)
		sdx55_mhi_pci_wake(controller);
	device_unlock(&pdev->dev);
}
