/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * msm-bus scaling clients on top of interconnect. The vectors come from the
 * msm-bus DT properties; the path is the "interconnects" entry of the device
 * that is named like the client. A client without one votes into nothing.
 */
#ifndef _SPECTRA_MSM_BUS_H
#define _SPECTRA_MSM_BUS_H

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

#define SPECTRA_BUS_CLIENTS	16
/* One table per user; the stack registers its clients from cam_cpas only. */
static struct msm_bus_scale_pdata *spectra_bus_client[SPECTRA_BUS_CLIENTS];

static inline struct msm_bus_scale_pdata *
msm_bus_pdata_from_node(struct platform_device *pdev, struct device_node *np)
{
	struct msm_bus_scale_pdata *p;
	u32 cases, paths, i, j, v[4];

	if (of_property_read_u32(np, "qcom,msm-bus,num-cases", &cases) ||
	    of_property_read_u32(np, "qcom,msm-bus,num-paths", &paths))
		return NULL;

	p = devm_kzalloc(&pdev->dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return NULL;
	p->usecase = devm_kcalloc(&pdev->dev, cases, sizeof(*p->usecase), GFP_KERNEL);
	if (!p->usecase || of_property_read_string(np, "qcom,msm-bus,name", &p->name))
		return NULL;
	p->num_usecases = cases;
	p->dev = &pdev->dev;

	for (i = 0; i < cases; i++) {
		p->usecase[i].num_paths = paths;
		p->usecase[i].vectors = devm_kcalloc(&pdev->dev, paths,
				sizeof(struct msm_bus_vectors), GFP_KERNEL);
		if (!p->usecase[i].vectors)
			return NULL;
		for (j = 0; j < paths * 4; j++) {
			if (of_property_read_u32_index(np, "qcom,msm-bus,vectors-KBps",
					i * paths * 4 + j, &v[j % 4]))
				return NULL;
			if (j % 4 == 3) {
				struct msm_bus_vectors *vec = &p->usecase[i].vectors[j / 4];

				vec->src = v[0];
				vec->dst = v[1];
				vec->ab = v[2] * 1000ULL;
				vec->ib = v[3] * 1000ULL;
			}
		}
	}
	return p;
}

static inline u32 msm_bus_scale_register_client(struct msm_bus_scale_pdata *p)
{
	int i;

	for (i = 0; i < SPECTRA_BUS_CLIENTS; i++) {
		if (spectra_bus_client[i])
			continue;
		p->path = of_icc_get(p->dev, p->name);
		if (IS_ERR(p->path))
			return 0;
		if (!p->path)
			dev_warn(p->dev, "no interconnect path for %s\n", p->name);
		spectra_bus_client[i] = p;
		return i + 1;
	}
	return 0;
}

static inline int msm_bus_scale_client_update_request(u32 id, unsigned int level)
{
	struct msm_bus_scale_pdata *p;
	u64 ab = 0, ib = 0;
	int i;

	if (!id || id > SPECTRA_BUS_CLIENTS || !(p = spectra_bus_client[id - 1]) ||
	    level >= p->num_usecases)
		return -EINVAL;
	for (i = 0; i < p->usecase[level].num_paths; i++) {
		ab += p->usecase[level].vectors[i].ab;
		ib = max(ib, p->usecase[level].vectors[i].ib);
	}
	return icc_set_bw(p->path, Bps_to_icc(ab), Bps_to_icc(ib));
}

static inline void msm_bus_scale_unregister_client(u32 id)
{
	if (!id || id > SPECTRA_BUS_CLIENTS || !spectra_bus_client[id - 1])
		return;
	icc_put(spectra_bus_client[id - 1]->path);
	spectra_bus_client[id - 1] = NULL;
}
#endif
