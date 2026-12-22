/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SDX55_PCIE_H
#define SDX55_PCIE_H

#include <linux/kconfig.h>

#define SDX55_PCI_VENDOR		0x17cb
#define SDX55_PCI_DEVICE	0x0306
#define SDX55_PCI_DOMAIN	2
#define SDX55_PCI_BUS		1
#define SDX55_PCI_DEVFN		0
#define SDX55_PCI_COMPATIBLE	"qcom,sdx55-mhi"

struct dw_pcie;
struct pci_dev;
struct sdx55_pcie;

#if IS_ENABLED(CONFIG_VENDOR_SDX55)
struct sdx55_pcie *sdx55_pcie_prepare(struct dw_pcie *pci,
				     void (*retrain)(struct dw_pcie *pci));
void sdx55_pcie_host_ready(struct sdx55_pcie *host);
#else
static inline struct sdx55_pcie *sdx55_pcie_prepare(struct dw_pcie *pci,
						   void (*retrain)(struct dw_pcie *pci))
{
	return NULL;
}

static inline void sdx55_pcie_host_ready(struct sdx55_pcie *host) {}
#endif

bool sdx55_pcie_is_endpoint(struct pci_dev *pdev);
bool sdx55_pcie_link_valid(struct pci_dev *pdev);
void sdx55_pcie_wake_link(void);

bool sdx55_drv_connected(void);
int sdx55_drv_request(bool enable);

#endif
