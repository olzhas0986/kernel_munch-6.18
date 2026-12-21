#ifndef __MACH_SCM_H
#define __MACH_SCM_H
#include <linux/firmware/qcom/qcom_scm.h>
#define SCM_SVC_MP 0xC
#define SCM_SIP_FNID(s, c) (((((s) & 0xFF) << 8) | ((c) & 0xFF)) | 0x02000000)
#define SCM_ARGS(x, ...) (x)
struct scm_desc { u32 arginfo; u64 args[10]; u64 ret[3]; };
static inline int scm_call2(u32 fn_id, struct scm_desc *desc) { return -EOPNOTSUPP; }
static inline bool is_scm_armv8(void) { return true; }
#endif
