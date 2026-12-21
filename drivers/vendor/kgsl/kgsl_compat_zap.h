/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _KGSL_COMPAT_ZAP_H
#define _KGSL_COMPAT_ZAP_H
#include <linux/types.h>
struct device;
int kgsl_zap_shader_load(struct device *dev, u32 pasid);
#endif
