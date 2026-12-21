/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * msm-bus scaling clients on top of interconnect. The vectors come from the
 * msm-bus DT properties; the path is the "interconnects" entry of the device
 * that is named like the client. A client without one votes into nothing.
 */
#ifndef _KGSL_MSM_BUS_H
#define _KGSL_MSM_BUS_H

#include <soc/qcom/tcs.h>
#include <linux/device.h>
#include <linux/interconnect.h>
#include <linux/math64.h>
#include <linux/of.h>
#include <linux/platform_device.h>

struct msm_bus_vectors {
	int src, dst;
	u64 ab, ib;		/* bytes per second */
};

struct msm_bus_paths {
	int num_paths;
	struct msm_bus_vectors *vectors;
};

struct msm_bus_scale_pdata {
	struct msm_bus_paths *usecase;
	int num_usecases;
	const char *name;
	struct device *dev;
	struct icc_path *path;
};

struct msm_bus_tcs_usecase {
	int num_cmds;
	struct tcs_cmd *cmds;
};

struct msm_bus_tcs_handle {
	int num_usecases;
	struct msm_bus_tcs_usecase *usecases;
};

struct msm_bus_scale_pdata *msm_bus_pdata_from_node(struct platform_device *pdev,
						    struct device_node *np);
struct msm_bus_scale_pdata *msm_bus_cl_get_pdata(struct platform_device *pdev);
u32 msm_bus_scale_register_client(struct msm_bus_scale_pdata *p);
int msm_bus_scale_client_update_request(u32 id, unsigned int level);
void msm_bus_scale_unregister_client(u32 id);
int msm_bus_scale_query_tcs_cmd_all(struct msm_bus_tcs_handle *tcs_handle, u32 cl);

#endif
