/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Force-included into the 4.19 cnss2 sources: maps kernel APIs that were
 * renamed or removed between 4.19 and 6.18 onto their 6.18 equivalents.
 */
#ifndef _CNSS_COMPAT_H
#define _CNSS_COMPAT_H

#include <linux/version.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/pm_qos.h>
#include <linux/panic_notifier.h>
#include <linux/pci.h>
#include <asm/arch_timer.h>

#define strlcpy(d, s, n)		strscpy(d, s, n)
#define del_timer(t)			timer_delete(t)
#define del_timer_sync(t)		timer_delete_sync(t)
#ifndef from_timer
#define from_timer(var, cb, field)	timer_container_of(var, cb, field)
#endif

/* pm_qos classes are gone; cnss only uses CPU_DMA_LATENCY */
#define PM_QOS_CPU_DMA_LATENCY		0
#define pm_qos_add_request(req, cls, val)	cpu_latency_qos_add_request(req, val)
#define pm_qos_update_request(req, val)		cpu_latency_qos_update_request(req, val)
#define pm_qos_remove_request(req)		cpu_latency_qos_remove_request(req)

#define arch_counter_get_cntvct()	__arch_counter_get_cntvct()
#define pci_find_pcie_root_port(d)	pcie_find_root_port(d)

#ifndef QMI_ERR_NETWORK_NOT_READY_V01
#define QMI_ERR_NETWORK_NOT_READY_V01	53
#endif

/* Xiaomi hwid (4.19 socinfo); cnss2 only logs these */
static inline uint32_t get_hw_version_platform(void) { return 0; }
static inline uint32_t get_hw_country_version(void) { return 0; }

#include <linux/mhi.h>

/* downstream-only MHI callback reasons cnss2 switches on; never raised upstream */
#define MHI_CB_FW_FALLBACK_IMG	(MHI_CB_BW_REQ + 100)
#define MHI_CB_BOOTUP_TIMEOUT	(MHI_CB_BW_REQ + 101)

/* not in the !CONFIG_PCI_MSM stub branch of msm_pcie.h */
static inline int msm_pcie_set_link_bandwidth(struct pci_dev *pci_dev,
					      u16 target_link_speed,
					      u16 target_link_width) { return 0; }

#endif
