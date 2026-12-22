/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_PCIE_QCOM_H
#define _LINUX_PCIE_QCOM_H

struct pci_dev;

int qcom_pcie_link_suspend(struct pci_dev *endpoint);
int qcom_pcie_link_resume(struct pci_dev *endpoint);
int qcom_pcie_drv_suspend(struct pci_dev *endpoint, int (*request)(bool enable));
int qcom_pcie_drv_resume(struct pci_dev *endpoint, int (*request)(bool enable));

#endif
