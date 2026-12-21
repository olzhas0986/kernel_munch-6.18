// SPDX-License-Identifier: GPL-2.0-only
/*
 * The GPU zap shader through the MDT loader and the secure world, in place of the
 * subsystem_get("a650_zap") of the downstream PIL: same as zap_shader_load_mdt()
 * of drm/msm. The DT has a "zap-shader" child with "memory-region" and
 * "firmware-name" under the kgsl node.
 */
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/remoteproc.h>
#include <linux/soc/qcom/mdt_loader.h>
#include "../kgsl_compat_zap.h"

int kgsl_zap_shader_load(struct device *dev, u32 pasid)
{
	const struct firmware *fw;
	const char *fwname = NULL;
	struct device_node *np;
	struct resource r;
	phys_addr_t mem_phys;
	ssize_t mem_size;
	void *mem_region = NULL;
	int ret;

	np = of_get_child_by_name(dev->of_node, "zap-shader");
	if (!np || !of_device_is_available(np))
		return -ENODEV;

	ret = of_reserved_mem_region_to_resource(np, 0, &r);
	if (ret)
		goto put;
	mem_phys = r.start;

	ret = of_property_read_string_index(np, "firmware-name", 0, &fwname);
	if (ret)
		goto put;

	ret = request_firmware_direct(&fw, fwname, dev);
	if (ret) {
		dev_err(dev, "Unable to load %s\n", fwname);
		goto put;
	}

	mem_size = qcom_mdt_get_size(fw);
	if (mem_size < 0) {
		ret = mem_size;
		goto out;
	}
	if (mem_size > resource_size(&r)) {
		dev_err(dev, "memory region is too small to load the MDT\n");
		ret = -E2BIG;
		goto out;
	}

	mem_region = memremap(mem_phys, mem_size, MEMREMAP_WC);
	if (!mem_region) {
		ret = -ENOMEM;
		goto out;
	}

	ret = qcom_mdt_load(dev, fw, fwname, pasid, mem_region, mem_phys, mem_size, NULL);
	if (ret)
		goto out;

	ret = qcom_scm_pas_auth_and_reset(pasid);
	if (ret)
		dev_err(dev, "Unable to authorize the zap shader: %d\n", ret);
out:
	if (mem_region)
		memunmap(mem_region);
	release_firmware(fw);
put:
	of_node_put(np);
	return ret;
}
