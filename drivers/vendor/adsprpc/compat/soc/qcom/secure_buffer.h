#ifndef __ADSPRPC_COMPAT_SECURE_BUFFER_H__
#define __ADSPRPC_COMPAT_SECURE_BUFFER_H__
#include <linux/scatterlist.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/slab.h>

enum vmid {
	VMID_HLOS = 0x3,
	VMID_CP_BITSTREAM = 0x9,
	VMID_MSS_MSA = 0xF,
	VMID_LAST,
	VMID_INVAL = -1
};
#define PERM_READ	0x4
#define PERM_WRITE	0x2
#define PERM_EXEC	0x1

/* 4.19 hyp_assign_phys() on top of qcom_scm_assign_mem() */
static inline int hyp_assign_phys(phys_addr_t addr, u64 size, u32 *src,
				  int src_n, int *dst, int *dst_perm, int dst_n)
{
	struct qcom_scm_vmperm *perms;
	u64 srcmask = 0;
	int i, ret;

	for (i = 0; i < src_n; i++)
		srcmask |= BIT_ULL(src[i]);
	perms = kcalloc(dst_n, sizeof(*perms), GFP_KERNEL);
	if (!perms)
		return -ENOMEM;
	for (i = 0; i < dst_n; i++) {
		perms[i].vmid = dst[i];
		perms[i].perm = dst_perm[i];
	}
	ret = qcom_scm_assign_mem(addr, size, &srcmask, perms, dst_n);
	kfree(perms);
	if (ret)
		pr_err("adsprpc: hyp_assign_phys %pa+%llx failed %d\n", &addr, size, ret);
	return ret;
}

static inline int hyp_assign_table(struct sg_table *t, u32 *src, int src_n,
				   int *dst, int *dst_perm, int dst_n)
{
	struct scatterlist *sg;
	int i, ret;

	for_each_sgtable_sg(t, sg, i) {
		ret = hyp_assign_phys(sg_phys(sg), sg->length, src, src_n,
				      dst, dst_perm, dst_n);
		if (ret)
			return ret;
	}
	return 0;
}
#endif
