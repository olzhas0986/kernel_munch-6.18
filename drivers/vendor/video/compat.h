/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/platform_device.h>
#include <linux/videodev2.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/interconnect.h>
#include <linux/dma-heap.h>
#include <linux/iommu.h>
#include <linux/compat.h>
#include "vidc-abi.h"
#define SMEM_IMAGE_VERSION_TABLE 469

#include <linux/dma-map-ops.h>
#include <linux/iosys-map.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#define ION_FLAG_CACHED BIT(0)
#define ION_FLAG_SECURE BIT(31)

static inline int of_fdt_get_ddrtype(void)
{
	struct device_node *np = of_find_node_by_type(NULL, "memory");
	u32 type = 8; /* munch LPDDR5 */

	of_property_read_u32(np, "ddr_device_type", &type);
	of_node_put(np);
	return type;
}
