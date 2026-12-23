/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_PCIE_QCOM_H
#define _LINUX_PCIE_QCOM_H

#include <linux/notifier.h>
#include <linux/pci.h>

int qcom_pcie_link_suspend(struct pci_dev *endpoint);
int qcom_pcie_link_resume(struct pci_dev *endpoint);
int qcom_pcie_set_link_speed(struct pci_dev *endpoint, enum pci_bus_speed speed);
int qcom_pcie_drv_suspend(struct pci_dev *endpoint, int (*request)(bool enable));
int qcom_pcie_drv_resume(struct pci_dev *endpoint, int (*request)(bool enable));

/* The service of the ADSP that takes the links */
int qcom_pcie_drv_request(u32 rc, u32 l1ss_timeout_ms, bool enable);
int qcom_pcie_drv_register_notifier(struct notifier_block *nb);
int qcom_pcie_drv_unregister_notifier(struct notifier_block *nb);

#endif
