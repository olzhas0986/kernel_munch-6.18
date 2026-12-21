/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The downstream IOMMU API as kgsl uses it, on top of the 6.18 one.
 *
 * FIXME: the domain attributes (dynamic per-process page tables, TTBR0,
 * CONTEXTIDR, context bank number, secure VMID, LLC hints, stall model) have no
 * counterpart in arm-smmu any more. They fail here; kgsl_iommu.c has to be moved
 * to the adreno-smmu interface (struct adreno_smmu_priv) as drm/msm does.
 */
#ifndef _KGSL_IOMMU_COMPAT_H
#define _KGSL_IOMMU_COMPAT_H

#include <linux/err.h>
#include <linux/iommu.h>

enum kgsl_domain_attr {
	DOMAIN_ATTR_CONTEXT_BANK,
	DOMAIN_ATTR_TTBR0,
	DOMAIN_ATTR_CONTEXTIDR,
	DOMAIN_ATTR_PROCID,
	DOMAIN_ATTR_DYNAMIC,
	DOMAIN_ATTR_SECURE_VMID,
	DOMAIN_ATTR_USE_UPSTREAM_HINT,
	DOMAIN_ATTR_USE_LLC_NWA,
	DOMAIN_ATTR_FAULT_MODEL_NO_STALL,
	DOMAIN_ATTR_FAULT_MODEL_STALL_DISABLE,
	DOMAIN_ATTR_FAULT_MODEL_HUPCF,
	DOMAIN_ATTR_FAULT_MODEL_NON_FATAL,
};

/* fault flags of the downstream arm-smmu, which reports them to the handler */
#define IOMMU_USE_LLC_NWA		0
#define IOMMU_FAULT_TRANSLATION		(1 << 8)
#define IOMMU_FAULT_PERMISSION		(1 << 9)
#define IOMMU_FAULT_EXTERNAL		(1 << 10)
#define IOMMU_FAULT_TRANSACTION_STALLED	(1 << 11)

static inline int iommu_domain_set_attr(struct iommu_domain *domain,
					enum kgsl_domain_attr attr, void *data)
{
	return -EOPNOTSUPP;
}

static inline int iommu_domain_get_attr(struct iommu_domain *domain,
					enum kgsl_domain_attr attr, void *data)
{
	return -EOPNOTSUPP;
}

/* iommu_map*() take the allocation flags now */
#define iommu_map(d, iova, pa, size, prot)	iommu_map(d, iova, pa, size, prot, GFP_KERNEL)
#define iommu_map_sg(d, iova, sg, nents, prot)	iommu_map_sg(d, iova, sg, nents, prot, GFP_KERNEL)

/* The domain is made for a device now, not for a bus. Callers pass the device. */
static inline struct iommu_domain *kgsl_iommu_domain_alloc(struct device *dev)
{
	struct iommu_domain *domain = iommu_paging_domain_alloc(dev);

	return IS_ERR(domain) ? NULL : domain;
}
#endif
