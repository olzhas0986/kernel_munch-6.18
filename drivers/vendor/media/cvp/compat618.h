/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/of.h>
#include <linux/compat.h>
#include <linux/interconnect.h>
#include <linux/iommu.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/platform_device.h>
#define SMEM_IMAGE_VERSION_TABLE 469
#define ION_FLAG_CP_PIXEL BIT(19)
#define ION_FLAG_CP_NON_PIXEL BIT(20)
