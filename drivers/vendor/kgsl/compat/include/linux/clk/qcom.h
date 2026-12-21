/* SPDX-License-Identifier: GPL-2.0-only */
/* clk_set_flags() memory retention flags do not exist here. */
#ifndef _KGSL_CLK_QCOM_H
#define _KGSL_CLK_QCOM_H
#define CLKFLAG_RETAIN_PERIPH		0
#define CLKFLAG_NORETAIN_PERIPH		0
#define CLKFLAG_RETAIN_MEM		0
#define CLKFLAG_NORETAIN_MEM		0
#define clk_set_flags(clk, flags)	0
#endif
