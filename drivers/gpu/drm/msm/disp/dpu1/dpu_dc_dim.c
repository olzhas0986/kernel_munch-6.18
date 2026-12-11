// SPDX-License-Identifier: GPL-2.0-only
/*
 * "DC dimming" of an OLED panel that dims with PWM: below a threshold the panel stays at the
 * threshold and the picture is darkened instead, through the colour matrix of the DSPP.
 *
 * The brightness model and the sysfs file are those of the dim layer exposure driver of the
 * downstream kernels (Copyright (C) 2019 Devries <therkduan@gmail.com>).
 */

#include <linux/backlight.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include <drm/drm_atomic.h>
#include <drm/drm_drv.h>
#include <drm/drm_encoder.h>
#include <drm/drm_modeset_lock.h>
#include <drm/msm_dc_dim.h>

#include "dpu_dc_dim.h"

#define DC_DIM_THRESHOLD	440

/* backlight level to the opacity of the black laid over the picture */
static const struct {
	u16 level;
	u8 alpha;
} dc_dim_lut[] = {
	{   0, 0xff }, {   2, 0xd7 }, {  20, 0xb9 }, {  35, 0xaa }, {  50, 0x9b },
	{  65, 0x8c }, {  80, 0x7d }, {  90, 0x78 }, { 100, 0x73 }, { 120, 0x6c },
	{ 140, 0x64 }, { 160, 0x5a }, { 180, 0x50 }, { 200, 0x46 }, { 240, 0x32 },
	{ 270, 0x28 }, { 360, 0x1e }, { 440, 0x00 },
};

static bool dc_dim_enabled;
static u8 dc_dim_alpha;
static struct backlight_device *dc_dim_bl;
static struct drm_device *dc_dim_drm;

static u8 dc_dim_alpha_of(u32 level)
{
	int i, a, b;

	for (i = 1; i < ARRAY_SIZE(dc_dim_lut) - 1; i++)
		if (dc_dim_lut[i].level >= level)
			break;

	a = dc_dim_lut[i - 1].alpha;
	b = dc_dim_lut[i].alpha;

	return a + (b - a) * (int)(level - dc_dim_lut[i - 1].level) /
		   (dc_dim_lut[i].level - dc_dim_lut[i - 1].level);
}

static bool dc_dim_is_panel(struct drm_device *dev, u32 encoder_mask)
{
	struct drm_encoder *encoder;

	drm_for_each_encoder_mask(encoder, dev, encoder_mask)
		if (encoder->encoder_type == DRM_MODE_ENCODER_DSI)
			return true;

	return false;
}

/* darken the matrix that is about to be programmed, entries are sign-magnitude S31.32 */
void dpu_dc_dim_apply(struct drm_crtc_state *state, struct drm_color_ctm *ctm)
{
	u8 alpha = READ_ONCE(dc_dim_alpha);
	int i;

	if (!alpha || !dc_dim_is_panel(state->crtc->dev, state->encoder_mask))
		return;

	for (i = 0; i < ARRAY_SIZE(ctm->matrix); i++) {
		u64 sign = ctm->matrix[i] & BIT_ULL(63);
		u64 magnitude = ctm->matrix[i] & ~BIT_ULL(63);

		ctm->matrix[i] = sign | div_u64(magnitude * (255 - alpha), 255);
	}
}

/* commit the colour blocks again, the screen may be static */
static void dc_dim_commit(struct work_struct *work)
{
	struct drm_device *dev = dc_dim_drm;
	struct drm_modeset_acquire_ctx ctx;
	struct drm_atomic_state *state;
	struct drm_crtc_state *crtc_state;
	struct drm_crtc *crtc;
	int ret;

	if (!dev)
		return;

	DRM_MODESET_LOCK_ALL_BEGIN(dev, ctx, 0, ret);

	state = drm_atomic_state_alloc(dev);
	if (!state) {
		ret = -ENOMEM;
	} else {
		state->acquire_ctx = &ctx;
		ret = 0;
		drm_for_each_crtc(crtc, dev) {
			if (!crtc->state->active || !crtc->state->ctm ||
			    !dc_dim_is_panel(dev, crtc->state->encoder_mask))
				continue;
			crtc_state = drm_atomic_get_crtc_state(state, crtc);
			if (IS_ERR(crtc_state)) {
				ret = PTR_ERR(crtc_state);
				break;
			}
			crtc_state->color_mgmt_changed = true;
		}
		if (!ret)
			ret = drm_atomic_commit(state);
		drm_atomic_state_put(state);
	}

	DRM_MODESET_LOCK_ALL_END(dev, ctx, ret);

	if (ret)
		pr_warn_ratelimited("dc dimming: commit failed: %d\n", ret);
}
static DECLARE_WORK(dc_dim_work, dc_dim_commit);

/**
 * msm_dc_dim_level() - Split a brightness into the panel's part and the picture's
 * @bl: the backlight of the panel
 * @level: the wanted brightness
 *
 * Return: the level to program into the panel.
 */
u32 msm_dc_dim_level(struct backlight_device *bl, u32 level)
{
	u8 alpha = 0;
	u32 panel = level;

	dc_dim_bl = bl;
	if (dc_dim_enabled && level && level < DC_DIM_THRESHOLD) {
		alpha = dc_dim_alpha_of(level);
		panel = DC_DIM_THRESHOLD;
	}

	if (alpha != READ_ONCE(dc_dim_alpha)) {
		WRITE_ONCE(dc_dim_alpha, alpha);
		schedule_work(&dc_dim_work);
	}

	return panel;
}
EXPORT_SYMBOL_GPL(msm_dc_dim_level);

void dpu_dc_dim_set_device(struct drm_device *dev)
{
	dc_dim_drm = dev;
}

static ssize_t dimlayer_exposure_show(struct device *dev, struct device_attribute *attr,
				      char *buf)
{
	return sysfs_emit(buf, "%d\n", dc_dim_enabled);
}

static ssize_t dimlayer_exposure_store(struct device *dev, struct device_attribute *attr,
				       const char *buf, size_t count)
{
	bool on;
	int ret = kstrtobool(buf, &on);

	if (ret)
		return ret;

	dc_dim_enabled = on;
	if (dc_dim_bl)
		backlight_update_status(dc_dim_bl);

	return count;
}
static DEVICE_ATTR_RW(dimlayer_exposure);

static struct attribute *dc_dim_attrs[] = {
	&dev_attr_dimlayer_exposure.attr,
	NULL
};
ATTRIBUTE_GROUPS(dc_dim);

static const struct of_device_id dc_dim_of_match[] = {
	{ .compatible = "qcom,dsi-display-primary" },
	{}
};

static int dc_dim_probe(struct platform_device *pdev)
{
	return 0;
}

static struct platform_driver dc_dim_driver = {
	.probe = dc_dim_probe,
	.driver = {
		.name = "dc-dim",
		.of_match_table = dc_dim_of_match,
		.dev_groups = dc_dim_groups,
	},
};

static int __init dc_dim_init(void)
{
	return platform_driver_register(&dc_dim_driver);
}
late_initcall(dc_dim_init);
