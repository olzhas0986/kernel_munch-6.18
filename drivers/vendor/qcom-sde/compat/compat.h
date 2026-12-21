/* SPDX-License-Identifier: GPL-2.0-only */
#define CONFIG_DRM_MSM_DSI 1
#define CONFIG_DRM_SDE_WB 1
#define CONFIG_DRM_SDE_EXPO 1
#define CONFIG_DSI_PARSER 1
#include <drm/drmP.h>
#include <drm/drm_mipi_dsi.h>
#include "include/uapi/drm/msm_drm.h"
#define DRM_FORMAT_MOD_QCOM_DX fourcc_mod_code(QCOM, 0x2)
#define DRM_FORMAT_MOD_QCOM_TIGHT fourcc_mod_code(QCOM, 0x4)
#define DRM_FORMAT_MOD_QCOM_TILE fourcc_mod_code(QCOM, 0x8)
#define DRM_MODE_FLAG_SUPPORTS_RGB BIT(23)
#define DRM_MODE_FLAG_SUPPORTS_YUV BIT(24)
#define DRM_MODE_FLAG_VID_MODE_PANEL BIT(29)
#define DRM_MODE_FLAG_CMD_MODE_PANEL BIT(30)
#define DRM_MODE_FLAG_SEAMLESS BIT(31)
#define DRM_MODE_FB_SECURE BIT(2)
#define MIPI_DSI_MSG_UNICAST BIT(2)
#ifndef MIPI_DSI_MSG_LASTCOMMAND
#define MIPI_DSI_MSG_LASTCOMMAND BIT(3)
#endif
#define MIPI_DSI_MODE_VIDEO_BLLP BIT(12)
#define MIPI_DSI_MODE_VIDEO_EOF_BLLP BIT(13)

#define DRM_PANEL_EVENT_BLANK 1
#define DRM_PANEL_EARLY_EVENT_BLANK 2
enum {
	DRM_PANEL_BLANK_UNBLANK,
	DRM_PANEL_BLANK_POWERDOWN,
	DRM_PANEL_BLANK_LP,
	DRM_PANEL_BLANK_FPS_CHANGE,
};

struct drm_panel_notifier {
	int refresh_rate;
	void *data;
	u32 id;
};

#define drm_panel_notifier_register(panel, nb) \
	blocking_notifier_chain_register(&(panel)->nh, nb)
#define drm_panel_notifier_unregister(panel, nb) \
	blocking_notifier_chain_unregister(&(panel)->nh, nb)
#define drm_panel_notifier_call_chain(panel, ev, data) \
	blocking_notifier_call_chain(&(panel)->nh, ev, data)

#include <linux/input.h>
#include <linux/vmalloc.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/dma-resv.h>
#include <drm/drm_blend.h>
#include <drm/drm_gem_atomic_helper.h>

#define DRM_DEBUG_DRIVER_RATELIMITED DRM_DEBUG_DRIVER
#define DRM_UNLOCKED 0
#define drm_format_num_planes(fmt) (drm_format_info(fmt)->num_planes)
#define drm_format_plane_cpp(fmt, i) (drm_format_info(fmt)->cpp[i])
#define drm_format_horz_chroma_subsampling(fmt) (drm_format_info(fmt)->hsub)
#define drm_format_vert_chroma_subsampling(fmt) (drm_format_info(fmt)->vsub)
