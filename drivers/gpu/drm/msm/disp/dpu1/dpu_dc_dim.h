/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _DPU_DC_DIM_H_
#define _DPU_DC_DIM_H_

#include <drm/drm_crtc.h>

void dpu_dc_dim_set_device(struct drm_device *dev);
void dpu_dc_dim_apply(struct drm_crtc_state *state, struct drm_color_ctm *ctm);

#endif
