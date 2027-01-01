// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2018-2019, The Linux Foundation. All rights reserved. */

/*
 * SM8250 v2. The sole consumer owns the power sequence. CCF registration,
 * unused-clock cleanup and debugfs can all read hardware, so the private
 * clocks and regmaps exist only between GDSC power up and power down.
 */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/clk/qcom-npucc.h>
#include <linux/iopoll.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <dt-bindings/power/qcom,rpmhpd.h>

#include "clk-alpha-pll.h"
#include "clk-branch.h"
#include "clk-rcg.h"
#include "common.h"

#define GDSCR		0x1004
#define XO_CBCR		0x1410
#define PWR_ON		BIT(31)
#define RETAIN_FF	BIT(11)
#define SW_COLLAPSE	BIT(0)
#define CLK_ARES	BIT(2)

enum { XO, CORE, HM0, HM1, LMH, DSP, NUM_ROOTS, NONE };
enum { TCXO, PLL1, CRC, GPLL, GPLL_DIV, Q6 };

static const struct freq_tbl cal_rates[] = {
	F(300000000, CRC, 1, 0, 0),
	F(406000000, CRC, 1, 0, 0),
	F(533000000, CRC, 1, 0, 0),
	F(730000000, CRC, 1, 0, 0),
	F(920000000, CRC, 1, 0, 0),
	F(1000000000, CRC, 1, 0, 0),
	{}
};

static const struct freq_tbl core_rates[] = {
	F(100000000, GPLL_DIV, 3, 0, 0),
	F(200000000, GPLL, 3, 0, 0),
	F(333333333, PLL1, 4.5, 0, 0),
	F(428571429, PLL1, 3.5, 0, 0),
	F(500000000, PLL1, 3, 0, 0),
	{}
};

static const struct freq_tbl lmh_rates[] = {
	F(100000000, GPLL_DIV, 3, 0, 0),
	F(200000000, GPLL, 3, 0, 0),
	F(214285714, PLL1, 7, 0, 0),
	F(300000000, PLL1, 5, 0, 0),
	{}
};

static const struct freq_tbl dsp_rates[] = {
	F(300000000, Q6, 1, 0, 0),
	F(400000000, Q6, 1, 0, 0),
	F(500000000, Q6, 1, 0, 0),
	F(660000000, Q6, 1, 0, 0),
	F(800000000, Q6, 1, 0, 0),
	{}
};

static const struct freq_tbl xo_rates[] = { F(19200000, TCXO, 1, 0, 0), {} };

static const struct parent_map parents[] = {
	{ TCXO, 0 }, { PLL1, 1 }, { CRC, 2 }, { GPLL, 4 }, { GPLL_DIV, 5 },
};
static const struct parent_map dsp_parents[] = { { TCXO, 0 }, { Q6, 2 } };

static const struct {
	const char *name;
	u16 cmd;
	const struct freq_tbl *rates;
	u8 last;
} roots[] = {
	[XO]   = { "npu_cc_xo_src", 0x1400, xo_rates, 0 },
	[CORE] = { "npu_cc_core_src", 0x1010, core_rates, 4 },
	[HM0]  = { "npu_cc_cal_hm0_src", 0x1100, cal_rates, 5 },
	[HM1]  = { "npu_cc_cal_hm1_src", 0x1140, cal_rates, 5 },
	[LMH]  = { "npu_cc_lmh_src", 0x1060, lmh_rates, 3 },
	[DSP]  = { "npu_dsp_core_src", 0x28, dsp_rates, 4 },
};

/* In the order of kona-npu.dtsi. External NoC clocks are voted via GCC. npu_cc_xo is not here. */
static const struct {
	const char *name;
	u16 reg;
	u8 parent;
	bool delay;
	bool reset;
} gates[] = {
	{ "npu_cc_core", 0x1030, CORE },
	{ "npu_cc_cal_hm0", 0x1110, HM0 },
	{ "npu_cc_cal_hm1", 0x1150, HM0 },
	{ "npu_cc_cal_hm0_cdc", 0x1098, HM0 },
	{ "npu_cc_cal_hm1_cdc", 0x10a4, HM0 },
	{ "npu_cc_noc_axi", 0x10b8, NONE },
	{ "npu_cc_noc_ahb", 0x10c0, NONE },
	{ "npu_cc_noc_dma", 0x10b0, NONE },
	{ "npu_cc_llm", 0x1074, LMH },
	{ "npu_cc_llm_xo", 0x1090, XO },
	{ "npu_cc_llm_temp", 0x10c8, NONE, true, true },
	{ "npu_cc_llm_curr", 0x10d4, NONE, true, true },
	{ "npu_cc_dl_llm", 0x1234, LMH },
	{ "npu_cc_isense", 0x1078, LMH },
	{ "npu_cc_dpm", 0x107c, LMH },
	{ "npu_cc_dpm_xo", 0x1094, XO },
	{ "npu_cc_dl_dpm", 0x1238, LMH },
	{ "npu_cc_rsc_xo", 0x10e0, XO },
	{ "npu_cc_dpm_temp", 0x10c4, NONE, true, true },
	{ "npu_cc_cal_hm0_dpm_ip", 0x109c, HM0 },
	{ "npu_cc_cal_hm1_dpm_ip", 0x10a8, HM0 },
	{ "npu_cc_s2p", 0x10cc, NONE, true },
	{ "npu_cc_bwmon", 0x10d8, XO },
	{ "npu_cc_cal_hm0_perf_cnt", 0x10a0, HM0 },
	{ "npu_cc_cal_hm1_perf_cnt", 0x10ac, HM0 },
	{ "npu_cc_bto_core", 0x10dc, XO },
};

static const struct pll_vco lucid_vco[] = { { 249600000, 2000000000, 0 } };
static const struct {
	const char *name;
	u32 l, alpha;
} plls[] = {
	{ "npu_cc_pll0", 0x1f, 0x4000 },
	{ "npu_cc_pll1", 0x4e, 0x2000 },
	{ "npu_q6ss_pll", 0xf, 0xa000 },
};

struct npucc {
	struct device *dev;
	void __iomem *base[3];
	struct regmap *map[3];
	struct clk_bulk_data supply[4];
	struct clk *gpll, *div;
	struct clk_alpha_pll pll[ARRAY_SIZE(plls)];
	struct clk_fixed_factor crc;
	struct clk_rcg2 root[NUM_ROOTS];
	struct clk_branch gate[ARRAY_SIZE(gates)];
	struct clk_hw *registered[ARRAY_SIZE(plls) + 1 + NUM_ROOTS + ARRAY_SIZE(gates)];
	unsigned int count, enabled;
	bool dsp_on, hm1_on;
};

static int register_hw(struct npucc *cc, struct clk_hw *hw, const char *name,
		       const struct clk_ops *ops, const struct clk_hw **parent,
		       unsigned int num)
{
	struct clk_init_data init = {
		.name = name,
		.ops = ops,
		.parent_hws = parent,
		.num_parents = num,
		.flags = ops == &clk_alpha_pll_lucid_ops || ops == &clk_branch2_ops ?
			 0 : CLK_SET_RATE_PARENT,
	};
	int ret;

	hw->init = &init;
	ret = clk_hw_register(NULL, hw);
	if (!ret)
		cc->registered[cc->count++] = hw;
	return ret;
}

static int register_sources(struct npucc *cc)
{
	const struct clk_hw *xo = __clk_get_hw(cc->supply[0].clk);
	const struct clk_hw *parent[] = {
		xo, &cc->pll[1].clkr.hw, &cc->pll[0].clkr.hw,
		__clk_get_hw(cc->gpll), __clk_get_hw(cc->div),
	};
	const struct clk_hw *cal[] = {
		xo, &cc->pll[1].clkr.hw, &cc->crc.hw,
		__clk_get_hw(cc->gpll), __clk_get_hw(cc->div),
	};
	const struct clk_hw *dsp[] = { xo, &cc->pll[2].clkr.hw };
	const struct clk_hw *pll0 = &cc->pll[0].clkr.hw;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(plls); i++) {
		struct clk_alpha_pll *pll = &cc->pll[i];
		struct alpha_pll_config config = {
			.l = plls[i].l,
			.alpha = plls[i].alpha,
			.config_ctl_val = 0x20485699,
			.config_ctl_hi_val = 0x2261,
			.config_ctl_hi1_val = 0x329a699c,
			.user_ctl_hi_val = 0x805,
		};

		pll->offset = i == 1 ? 0x400 : 0;
		pll->regs = clk_alpha_pll_regs[CLK_ALPHA_PLL_TYPE_LUCID];
		pll->vco_table = lucid_vco;
		pll->num_vco = ARRAY_SIZE(lucid_vco);
		pll->clkr.regmap = cc->map[i == 2 ? 2 : 0];
		/* Lucid programs CAL_L = 0x44. Both even outputs divide by 1. */
		clk_lucid_pll_configure(pll, pll->clkr.regmap, &config);
		if (i < 2) {
			u32 ctl;

			ret = regmap_read(pll->clkr.regmap, pll->offset + 0x0c, &ctl);
			if (ret || (ctl & GENMASK(11, 8)))
				return ret ?: -ERANGE;
		}
		ret = register_hw(cc, &pll->clkr.hw, plls[i].name,
				  &clk_alpha_pll_lucid_ops, &xo, 1);
		if (ret)
			return ret;
	}

	for (i = 0; i < 2; i++) {
		regmap_write(cc->map[0], 0x11a4 + i * 0x10, 0x15011);
		regmap_write(cc->map[0], 0x11a0 + i * 0x10, 0x800000);
	}
	cc->crc.mult = 1;
	cc->crc.div = 2;
	ret = register_hw(cc, &cc->crc.hw, "npu_cc_crc_div",
			  &clk_fixed_factor_ops, &pll0, 1);
	if (ret)
		return ret;

	for (i = 0; i < NUM_ROOTS; i++) {
		struct clk_rcg2 *r = &cc->root[i];

		r->clkr.regmap = cc->map[i == DSP];
		r->cmd_rcgr = roots[i].cmd;
		r->freq_tbl = roots[i].rates;
		r->hid_width = 5;
		r->hw_clk_ctrl = i != XO;
		r->parent_map = i == DSP ? dsp_parents : parents;
		ret = register_hw(cc, &r->clkr.hw, roots[i].name,
				  i == XO ? &clk_rcg2_ops : &clk_rcg2_shared_ops,
				  i == DSP ? dsp : i == HM0 || i == HM1 ? cal : parent,
				  i == DSP ? ARRAY_SIZE(dsp) : i == XO ? 1 : ARRAY_SIZE(parent));
		if (ret)
			return ret;
	}
	return 0;
}

/* kona-v2.dtsi expresses Core and LMH requests in whole MHz. */
bool npucc_valid_rates(unsigned int index, u32 core, u32 hm0, u32 hm1, u32 lmh, u32 dsp)
{
	return index < NPUCC_LEVELS && hm0 == hm1 && hm0 == cal_rates[index].freq &&
		core == rounddown(core_rates[min_t(u32, index, roots[CORE].last)].freq, 1000000) &&
		lmh == rounddown(lmh_rates[min_t(u32, index, roots[LMH].last)].freq, 1000000) &&
		dsp == dsp_rates[min_t(u32, index, roots[DSP].last)].freq;
}

static unsigned int cx_level(unsigned int index)
{
	/* Keep the Kona proxy TURBO floor, including during PLL calibration. */
	return index == 5 ? RPMH_REGULATOR_LEVEL_TURBO_L1 : RPMH_REGULATOR_LEVEL_TURBO;
}

int npucc_set_level(struct npucc *cc, unsigned int index)
{
	int i, ret;

	if (index >= NPUCC_LEVELS)
		return -EINVAL;
	if (index == 5) {
		ret = dev_pm_domain_set_performance_state(cc->dev, cx_level(index));
		if (ret)
			return ret;
	}

	/* HM0 and HM1 always use the same CRC output, with identical HID.
	 * Once both are enabled, a single PLL0 slew changes both together.
	 */
	for (i = CORE; i < NUM_ROOTS; i++) {
		unsigned long rate = roots[i].rates[min_t(u32, index, roots[i].last)].freq;
		struct clk *clk = cc->root[i].clkr.hw.clk;

		ret = clk_set_rate(clk, rate);
		if (ret)
			return ret;
		/* Allow fractional PLL rounding, never proceed on a stale rate. */
		if (abs_diff(clk_get_rate(clk), rate) > 1000) {
			dev_err(cc->dev, "%s: expected %lu Hz, got %lu Hz\n",
				roots[i].name, rate, clk_get_rate(clk));
			return -ERANGE;
		}
	}
	return dev_pm_domain_set_performance_state(cc->dev, cx_level(index));
}

static int switch_gdsc(struct npucc *cc, bool on)
{
	void __iomem *reg = cc->base[0] + GDSCR;
	u32 val = readl(reg);
	int ret;

	if (val == U32_MAX)
		return -EIO;
	if (on)
		val &= ~GENMASK(2, 0); /* SW_OVERRIDE, HW_CONTROL, SW_COLLAPSE */
	else
		val |= SW_COLLAPSE;
	writel(val, reg);
	ret = readl_poll_timeout(reg, val, !!(val & PWR_ON) == on, 1, 1500);
	if (ret)
		dev_err(cc->dev, "GDSC %s timeout %#x\n", on ? "on" : "off", val);
	else if (on)
		writel(val | RETAIN_FF, reg);
	udelay(1);
	return ret;
}

static int enable_gates(struct npucc *cc)
{
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(gates); i++) {
		struct clk_branch *b = &cc->gate[i];
		const struct clk_hw *p = NULL;

		/* Enable the companion RCG before the first CAL branch. */
		if (gates[i].parent == HM0 && !cc->hm1_on) {
			ret = clk_prepare_enable(cc->root[HM1].clkr.hw.clk);
			if (ret)
				return ret;
			cc->hm1_on = true;
		}
		if (gates[i].parent != NONE)
			p = &cc->root[gates[i].parent].clkr.hw;
		b->halt_reg = gates[i].reg;
		b->halt_check = gates[i].delay ? BRANCH_HALT_DELAY : BRANCH_HALT;
		b->clkr.enable_reg = gates[i].reg;
		b->clkr.enable_mask = BIT(0);
		b->clkr.regmap = cc->map[0];
		ret = register_hw(cc, &b->clkr.hw, gates[i].name, &clk_branch2_ops,
				  p ? &p : NULL, !!p);
		if (ret)
			return ret;
		if (gates[i].reset)
			regmap_update_bits(cc->map[0], gates[i].reg, CLK_ARES, 0);
		ret = clk_prepare_enable(b->clkr.hw.clk);
		if (ret) {
			/* branch2 may have set CLK_EN before a halt timeout. */
			clk_disable_regmap(&b->clkr.hw);
			if (gates[i].reset)
				regmap_update_bits(cc->map[0], gates[i].reg, CLK_ARES, CLK_ARES);
			return ret;
		}
		cc->enabled++;
	}
	ret = clk_prepare_enable(cc->root[DSP].clkr.hw.clk);
	cc->dsp_on = !ret;
	return ret;
}

void npucc_disable(struct npucc *cc)
{
	int i;

	if (cc->dsp_on)
		clk_disable_unprepare(cc->root[DSP].clkr.hw.clk);
	cc->dsp_on = false;
	while (cc->enabled) {
		i = --cc->enabled;
		clk_disable_unprepare(cc->gate[i].clkr.hw.clk);
		if (gates[i].reset)
			regmap_update_bits(cc->map[0], gates[i].reg, CLK_ARES, CLK_ARES);
	}
	if (cc->hm1_on)
		clk_disable_unprepare(cc->root[HM1].clkr.hw.clk);
	cc->hm1_on = false;
	while (cc->count)
		clk_hw_unregister(cc->registered[--cc->count]);
	for (i = 0; i < ARRAY_SIZE(cc->map); i++) {
		if (!IS_ERR_OR_NULL(cc->map[i]))
			regmap_exit(cc->map[i]);
		cc->map[i] = NULL;
	}
	if (switch_gdsc(cc, false))
		dev_err(cc->dev, "NPU GDSC did not collapse\n");
	clk_bulk_disable_unprepare(ARRAY_SIZE(cc->supply), cc->supply);
	if (dev_pm_domain_set_performance_state(cc->dev, 0))
		dev_err(cc->dev, "CX release failed\n");
	if (pm_runtime_put_sync_suspend(cc->dev) < 0)
		dev_err(cc->dev, "CX runtime suspend failed\n");
}

/* Do not let a debugfs register dump walk reserved or secure holes. */
static bool pll_precious(struct device *dev, unsigned int reg)
{
	return reg != 0x04; /* PLL L */
}

static bool dsp_precious(struct device *dev, unsigned int reg)
{
	return reg != 0x28; /* DSP CMD_RCGR */
}

int npucc_enable(struct npucc *cc, unsigned int index)
{
	static const struct regmap_config configs[] = {
		{ .name = "npucc", .reg_bits = 32, .val_bits = 32, .reg_stride = 4,
		  .precious_reg = pll_precious, .max_register = 0xa060, .fast_io = true },
		{ .name = "qdsp6ss", .reg_bits = 32, .val_bits = 32, .reg_stride = 4,
		  .precious_reg = dsp_precious, .max_register = 0x203c, .fast_io = true },
		{ .name = "qdsp6ss_pll", .reg_bits = 32, .val_bits = 32, .reg_stride = 4,
		  .precious_reg = pll_precious, .max_register = 0x50, .fast_io = true },
	};
	int ret, i;

	if (index >= NPUCC_LEVELS)
		return -EINVAL;
	ret = pm_runtime_resume_and_get(cc->dev);
	if (ret < 0)
		return ret;
	ret = dev_pm_domain_set_performance_state(cc->dev, cx_level(index));
	if (ret)
		goto suspend;
	ret = clk_bulk_prepare_enable(ARRAY_SIZE(cc->supply), cc->supply);
	if (ret)
		goto drop;
	dev_info(cc->dev, "NPUCC GDSC on, CX %u\n", cx_level(index));
	ret = switch_gdsc(cc, true);
	if (ret)
		goto disable;
	for (i = 0; i < ARRAY_SIZE(configs); i++) {
		cc->map[i] = regmap_init_mmio(cc->dev, cc->base[i], &configs[i]);
		if (IS_ERR(cc->map[i])) {
			ret = PTR_ERR(cc->map[i]);
			goto disable;
		}
	}
	/* Always on, as on Kona: without it the GDSC never completes a collapse. */
	qcom_branch_set_clk_en(cc->map[0], XO_CBCR);
	dev_info(cc->dev, "NPUCC programming PLLs and RCGs\n");
	ret = register_sources(cc);
	if (!ret)
		ret = npucc_set_level(cc, index);
	if (!ret) {
		dev_info(cc->dev, "NPUCC enabling branches, CAL %lu Hz\n",
			 clk_get_rate(cc->root[HM0].clkr.hw.clk));
		ret = enable_gates(cc);
	}
	if (!ret)
		return 0;
disable:
	dev_err(cc->dev, "NPUCC power-up failed: %d\n", ret);
	npucc_disable(cc);
	return ret;
drop:
	if (dev_pm_domain_set_performance_state(cc->dev, 0))
		dev_err(cc->dev, "CX release failed\n");
suspend:
	if (pm_runtime_put_sync_suspend(cc->dev) < 0)
		dev_err(cc->dev, "CX runtime suspend failed\n");
	return ret;
}

struct npucc *npucc_get(struct platform_device *pdev, void __iomem *base)
{
	struct device *dev = &pdev->dev;
	struct npucc *cc;
	int ret;

	if (!dev->pm_domain)
		return ERR_PTR(-ENODEV);
	cc = devm_kzalloc(dev, sizeof(*cc), GFP_KERNEL);
	if (!cc)
		return ERR_PTR(-ENOMEM);
	cc->dev = dev;
	cc->base[0] = base;
	cc->base[1] = devm_platform_ioremap_resource_byname(pdev, "qdsp6ss");
	cc->base[2] = devm_platform_ioremap_resource_byname(pdev, "qdsp6ss_pll");
	if (IS_ERR(cc->base[1]) || IS_ERR(cc->base[2]))
		return ERR_PTR(-EINVAL);
	cc->supply[0].id = "xo";
	cc->supply[1].id = "cfg";
	cc->supply[2].id = "axi";
	cc->supply[3].id = "dma";
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(cc->supply), cc->supply);
	if (ret)
		return ERR_PTR(ret);
	cc->gpll = devm_clk_get(dev, "gpll");
	if (IS_ERR(cc->gpll))
		return ERR_CAST(cc->gpll);
	cc->div = devm_clk_get(dev, "gpll-div");
	if (IS_ERR(cc->div))
		return ERR_CAST(cc->div);
	return cc;
}
