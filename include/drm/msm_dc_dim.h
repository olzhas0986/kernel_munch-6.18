/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _DRM_MSM_DC_DIM_H_
#define _DRM_MSM_DC_DIM_H_

#include <linux/types.h>

struct backlight_device;

#if IS_ENABLED(CONFIG_DRM_MSM_DPU)
u32 msm_dc_dim_level(struct backlight_device *bl, u32 level);
#else
static inline u32 msm_dc_dim_level(struct backlight_device *bl, u32 level)
{
	return level;
}
#endif

#endif
