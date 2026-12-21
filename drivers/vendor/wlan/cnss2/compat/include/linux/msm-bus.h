/* SPDX-License-Identifier: GPL-2.0-only */
/* cnss2 on 6.18: no msm-bus; interconnect votes are not needed for bring-up. */
#ifndef _CNSS_COMPAT_MSM_BUS_H
#define _CNSS_COMPAT_MSM_BUS_H
#include <linux/platform_device.h>
struct msm_bus_scale_pdata;
static inline struct msm_bus_scale_pdata *msm_bus_cl_get_pdata(struct platform_device *pdev) { return NULL; }
static inline u32 msm_bus_scale_register_client(struct msm_bus_scale_pdata *pdata) { return 0; }
static inline int msm_bus_scale_client_update_request(u32 cl, unsigned int index) { return 0; }
static inline void msm_bus_scale_unregister_client(u32 cl) { }
#endif
