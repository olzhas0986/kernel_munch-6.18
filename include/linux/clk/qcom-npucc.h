/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CLK_QCOM_NPUCC_H
#define _LINUX_CLK_QCOM_NPUCC_H

#include <linux/types.h>

struct platform_device;
struct npucc;

#define NPUCC_LEVELS 6

bool npucc_valid_rates(unsigned int index, u32 core, u32 hm0, u32 hm1, u32 lmh, u32 dsp);
struct npucc *npucc_get(struct platform_device *pdev, void __iomem *base);
int npucc_enable(struct npucc *cc, unsigned int index);
int npucc_set_level(struct npucc *cc, unsigned int index);
void npucc_disable(struct npucc *cc);

#endif
