/* SPDX-License-Identifier: GPL-2.0-only */
/* Secure (content protection) camera mode is not offered. */
#ifndef _SPECTRA_SCM_H
#define _SPECTRA_SCM_H

#include <linux/firmware/qcom/qcom_scm.h>

struct scm_desc {
	u32 arginfo;
	u64 args[10];
	u64 ret[3];
};
#define SCM_VAL			0
#define SCM_ARGS(n, ...)	(n)
#define SCM_SIP_FNID(s, c)	(((s) << 8) | (c))
#define TZ_SVC_SMMU_PROGRAM	0x15

static inline int scm_call2(u32 fn, struct scm_desc *desc)
{
	return -EOPNOTSUPP;
}

static inline u32 scm_io_read(phys_addr_t addr)
{
	unsigned int val = 0;

	qcom_scm_io_readl(addr, &val);
	return val;
}
#define scm_io_write(addr, val)	qcom_scm_io_writel(addr, val)
#endif
