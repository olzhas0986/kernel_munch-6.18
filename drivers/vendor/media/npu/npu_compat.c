// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2018-2021, The Linux Foundation. All rights reserved.
 * Kona NPU integration with upstream power, interconnect and PAS APIs.
 */
#include <linux/dma-mapping.h>
#include <linux/elf.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/iommu.h>
#include <linux/of_reserved_mem.h>
#include <linux/pm_runtime.h>
#include <linux/rpmsg/qcom_glink.h>
#include <linux/soc/qcom/mdt_loader.h>

#include "npu_common.h"

#define NPU_PAS_ID 23

static void release_qmp(void *data)
{
	qmp_put(data);
}

int npu_compat_init(struct npu_device *n)
{
	struct device *dev = &n->pdev->dev;
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	int ret;

	if (!domain || !iommu_is_dma_domain(domain))
		return -ENODEV;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	if (n->cc_io.size < SZ_64K || n->core_io.size < SZ_64K ||
	    n->tcm_io.size < SZ_128K || n->tcm_io.phy_addr > U32_MAX - SZ_128K)
		return -EINVAL;
	n->clocks = npucc_get(n->pdev, n->cc_io.base);
	if (IS_ERR(n->clocks))
		return PTR_ERR(n->clocks);
	/* Preserve the 28 columns of the downstream v2 power level table. */
	n->core_clk_num = 28;
	strscpy(n->core_clks[2].clk_name, "cal_hm0_clk");
	n->bwctrl.config = devm_of_icc_get(dev, "config");
	if (IS_ERR_OR_NULL(n->bwctrl.config))
		return n->bwctrl.config ? PTR_ERR(n->bwctrl.config) : -ENODEV;
	n->bwctrl.memory = devm_of_icc_get(dev, "memory");
	if (IS_ERR_OR_NULL(n->bwctrl.memory))
		return n->bwctrl.memory ? PTR_ERR(n->bwctrl.memory) : -ENODEV;
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	n->qmp = qmp_get(dev);
	if (IS_ERR(n->qmp))
		return PTR_ERR(n->qmp);
	return devm_add_action_or_reset(dev, release_qmp, n->qmp);
}

int npu_notify_aop(struct npu_device *n, bool on)
{
	int ret = qmp_send(n->qmp, "{class: bcm, res: npu_on, val: %d}", on);

	if (ret) {
		NPU_ERR("AOP npu_on %d failed: %d\n", on, ret);
		if (qmp_send(n->qmp, "{class: bcm, res: npu_on, val: 0}"))
			NPU_ERR("AOP release failed\n");
	}
	return ret;
}

int npu_set_bw(struct npu_device *n, int ib, int ab)
{
	struct npu_bwctrl *bw = &n->bwctrl;
	int ret = 0;

	lockdep_assert_held(&n->dev_lock);
	/* A concurrent sysfs pwr vote already holds both paths across PAS shutdown. */
	if (n->pwrctrl.pwr_vote_num)
		return 0;
	if (ib) {
		ret = icc_set_bw(bw->config, MBps_to_icc(1), MBps_to_icc(ib));
		if (!ret)
			ret = icc_set_bw(bw->memory, MBps_to_icc(ab), MBps_to_icc(ib));
		if (!ret)
			return 0;
	}
	if (icc_set_bw(bw->memory, 0, 0) && icc_set_bw(bw->memory, 0, 0))
		NPU_ERR("DDR release failed\n");
	if (icc_set_bw(bw->config, 0, 0) && icc_set_bw(bw->config, 0, 0))
		NPU_ERR("CNOC release failed\n");
	return ret;
}

/* kona.dtsi npu_staticmap_mon replaces the optional downstream devbw votes. */
int npu_change_clocks(struct npu_device *n, unsigned int index, bool initial)
{
	static const u32 mhz[NPUCC_LEVELS] = { 451, 768, 1555, 1804, 2092, 2736 };
	bool up;
	int ret;

	if (index >= ARRAY_SIZE(mhz))
		return -EINVAL;
	up = initial || n->pwrctrl.pwrlevels[index].pwr_level > n->pwrctrl.active_pwrlevel;
	if (up) {
		ret = icc_set_bw(n->bwctrl.memory, MBps_to_icc(100), MBps_to_icc(4 * mhz[index]));
		if (ret)
			return ret;
	}
	ret = initial ? npucc_enable(n->clocks, index) : npucc_set_level(n->clocks, index);
	if (ret)
		return ret;
	if (!up && icc_set_bw(n->bwctrl.memory, MBps_to_icc(100), MBps_to_icc(4 * mhz[index])))
		NPU_WARN("DDR vote remained high\n");
	return 0;
}

/* Limit metadata to Kona's packed split MDT before passing it to the loader. */
static bool npu_mdt_valid(const struct firmware *fw, struct resource *mem)
{
	const struct elf32_hdr *eh = (const void *)fw->data;
	const struct elf32_phdr *ph;
	unsigned int i;

	if (fw->size < sizeof(*eh) || eh->e_ident[EI_CLASS] != ELFCLASS32 ||
	    eh->e_ident[EI_DATA] != ELFDATA2LSB || eh->e_machine != EM_HEXAGON ||
	    eh->e_phoff != sizeof(*eh) || eh->e_phnum < 3 || eh->e_phnum > 100 ||
	    eh->e_entry != mem->start || qcom_mdt_get_size(fw) != resource_size(mem))
		return false;
	ph = (const void *)(fw->data + eh->e_phoff);
	if (ph[0].p_filesz != sizeof(*eh) + eh->e_phnum * sizeof(*ph) ||
	    ph[1].p_filesz != fw->size - ph[0].p_filesz ||
	    (ph[1].p_flags & QCOM_MDT_TYPE_MASK) != QCOM_MDT_TYPE_HASH)
		return false;
	for (i = 2; i < eh->e_phnum; i++) {
		if (ph[i].p_type != PT_LOAD || ph[i].p_filesz > ph[i].p_memsz ||
		    (ph[i].p_flags & QCOM_MDT_TYPE_MASK) == QCOM_MDT_TYPE_HASH ||
		    ph[i].p_paddr < mem->start ||
		    (u64)ph[i].p_paddr + ph[i].p_memsz > mem->end + 1)
			return false;
	}
	return true;
}

static int pas_stop(struct npu_device *n)
{
	int ret = qcom_scm_pas_shutdown(NPU_PAS_ID);

	if (ret) {
		NPU_ERR("PAS 23 shutdown failed: %d\n", ret);
		n->pas_failed = true;
	}
	return ret;
}

static int boot(struct npu_device *n, const struct firmware *fw, const char *name,
		struct resource *mem)
{
	struct qcom_scm_pas_metadata meta = {};
	void *dst;
	int ret;

	dst = memremap(mem->start, resource_size(mem), MEMREMAP_WC);
	if (!dst)
		return -ENOMEM;
	dev_info(&n->pdev->dev, "PAS 23 loading %s\n", name);
	ret = qcom_mdt_pas_init(&n->pdev->dev, fw, name, NPU_PAS_ID, mem->start, &meta);
	if (!ret)
		ret = qcom_mdt_load_no_init(&n->pdev->dev, fw, name, dst, mem->start,
					    resource_size(mem), NULL);
	/* Publish all WC segment writes to PAS before releasing reset. */
	wmb();
	memunmap(dst);
	if (!ret) {
		dev_info(&n->pdev->dev, "PAS 23 auth and reset\n");
		ret = qcom_scm_pas_auth_and_reset(NPU_PAS_ID);
	}
	if (ret && meta.ptr)
		pas_stop(n);
	qcom_scm_pas_metadata_release(&meta);
	return ret > 0 ? -EIO : ret;
}

void *subsystem_get_local(struct npu_device *n)
{
	struct npu_host_ctx *ctx = &n->host_ctx;
	struct device *dev = &n->pdev->dev;
	const struct firmware *fw;
	const char *name;
	struct device_node *edge;
	struct resource mem;
	int ret;

	lockdep_assert_held(&ctx->lock);
	if (n->pas_failed || READ_ONCE(n->shutting_down) || !qcom_scm_is_available())
		return ERR_PTR(-ENODEV);
	ret = of_reserved_mem_region_to_resource(dev->of_node, 0, &mem);
	if (ret)
		return ERR_PTR(ret);
	ret = of_property_read_string(dev->of_node, "firmware-name", &name);
	if (ret)
		return ERR_PTR(ret);
	ret = request_firmware(&fw, name, dev);
	if (ret) {
		dev_err(dev, "firmware %s unavailable: %d\n", name, ret);
		return ERR_PTR(ret);
	}
	if (!npu_mdt_valid(fw, &mem)) {
		NPU_ERR("invalid split MDT or npu_mem\n");
		ret = -EINVAL;
		goto out;
	}

	ret = ctx->nb.notifier_call(&ctx->nb, SUBSYS_BEFORE_POWERUP, NULL);
	if (ret)
		goto out;
	ret = boot(n, fw, name, &mem);
	if (ret) {
		npu_disable_sys_cache(n);
		npu_disable_core_power(n);
		npu_notify_aop(n, false);
		goto out;
	}
	ctx->nb.notifier_call(&ctx->nb, SUBSYS_AFTER_POWERUP, NULL);
	edge = of_get_child_by_name(dev->of_node, "glink-edge");
	if (edge) {
		n->glink = qcom_glink_smem_register(dev, edge);
		of_node_put(edge);
		if (IS_ERR(n->glink)) {
			dev_warn(dev, "GLINK unavailable: %pe\n", n->glink);
			n->glink = NULL;
		}
	}
	/* Replay SMP2P publication if it preceded the boot request. */
	queue_work(ctx->wq, &ctx->bridge_mbox_work);
out:
	release_firmware(fw);
	return ret ? ERR_PTR(ret) : n;
}

void subsystem_put_local(void *handle)
{
	struct npu_device *n = handle;
	struct npu_host_ctx *ctx;

	if (IS_ERR_OR_NULL(n))
		return;
	ctx = &n->host_ctx;
	lockdep_assert_held(&ctx->lock);
	if (n->glink) {
		qcom_glink_smem_unregister(n->glink);
		n->glink = NULL;
	}
	ctx->nb.notifier_call(&ctx->nb, SUBSYS_BEFORE_SHUTDOWN, NULL);
	pas_stop(n);
	ctx->nb.notifier_call(&ctx->nb, SUBSYS_AFTER_SHUTDOWN, NULL);
	ctx->subsystem_handle = NULL;
}

int npu_subsystem_restart(struct npu_device *n)
{
	void *handle;

	if (!n)
		return -ENODEV;
	subsystem_put_local(n);
	handle = subsystem_get_local(n);
	if (IS_ERR(handle))
		return PTR_ERR(handle);
	n->host_ctx.subsystem_handle = handle;
	return 0;
}
