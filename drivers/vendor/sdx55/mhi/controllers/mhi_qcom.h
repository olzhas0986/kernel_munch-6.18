/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2018-2020, The Linux Foundation. All rights reserved. */
#ifndef SDX55_MHI_QCOM_H
#define SDX55_MHI_QCOM_H

#include <linux/types.h>

struct mhi_controller;
struct pci_dev;
struct pci_saved_state;

struct sdx55_mhi_pci {
	struct pci_dev *pdev;
	struct pci_saved_state *saved_state;
	bool started;
	bool no_d3;
	bool fast_suspended;
	bool handed_over;
	bool runtime_pm;
};

struct mhi_controller *sdx55_mhi_pci_controller(struct pci_dev *pdev);
int sdx55_mhi_pci_start(struct mhi_controller *controller);
void sdx55_mhi_pci_stop(struct mhi_controller *controller, bool graceful);
void sdx55_mhi_pci_wake(struct mhi_controller *controller);
int sdx55_mhi_arch_power_on(struct pci_dev *pdev);
void sdx55_mhi_arch_power_off(struct pci_dev *pdev, bool graceful);
void sdx55_mhi_arch_crash(struct pci_dev *pdev);
void sdx55_mhi_arch_wake(struct pci_dev *pdev);

#endif
