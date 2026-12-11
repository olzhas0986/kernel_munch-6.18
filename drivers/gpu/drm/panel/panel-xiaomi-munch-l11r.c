// SPDX-License-Identifier: GPL-2.0-only
/*
 * AMOLED panel of the Xiaomi POCO F4: 1080x2400, DSI command mode with Display
 * Stream Compression.
 *
 * The power sequence, the timings and the initialisation commands come from
 * dsi-panel-l11r-38-08-0a-dsc-cmd.dtsi in Xiaomi's kernel sources.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regulator/consumer.h>
#include <linux/string.h>

#include <drm/display/drm_dsc.h>
#include <drm/msm_dc_dim.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>

#define L11R_CMD_COMPRESSION_PPS	0x9e
#define L11R_MAX_BRIGHTNESS		2047

struct l11r {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_dsc_config dsc;
	struct gpio_desc *reset;
	struct drm_connector *connector;
	struct regulator_bulk_data *supplies;
	/* serialises the commands of the backlight and of mode switches */
	struct mutex lock;
	bool prepared;
};

static const struct regulator_bulk_data l11r_supplies[] = {
	{ .supply = "vddio" },
	{ .supply = "vci" },
};

static inline struct l11r *to_l11r(struct drm_panel *panel)
{
	return container_of(panel, struct l11r, panel);
}

static void l11r_reset(struct l11r *priv)
{
	gpiod_set_value_cansleep(priv->reset, 1);
	usleep_range(12000, 13000);
	gpiod_set_value_cansleep(priv->reset, 0);
	usleep_range(10000, 11000);
}

/*
 * MSM DSI derives the link rate from the pixel clock, and a command mode
 * frame goes out at the pace of the lines of the mode: vdisplay of vtotal
 * lines of a refresh period. Stock drives the link at 1100 Mbit/s a lane
 * (qcom,mdss-dsi-panel-clockrate) and sends a frame in well under a period,
 * which leaves time to start the next one after the previous is out; with
 * vtotal close to vdisplay that time was under a millisecond at 120 Hz.
 *
 * So the modes have a long vertical back porch, which the panel never sees:
 * at 120 Hz vtotal is 3200 and a frame goes out in 6.25 ms. With DSC at
 * 8 bpp a line takes 360 pixels plus the blanking on the link, and the
 * horizontal front porch keeps the link at stock rate:
 * (L11R_HTOTAL - 720) * 3200 * 120 * 24 / 4 lanes = 1088 Mbit/s.
 * vtotal * 1080 * 120 is the pixel rate the DPU has to keep up with, and
 * stays below its clock of 460 MHz.
 */
#define L11R_HFP	96
#define L11R_VBP	(3200 - 2408)
#define L11R_HTOTAL	(1080 + L11R_HFP + 8 + 8)

#define L11R_MODE(hz, vfp, vsw, vbp)						\
	{									\
		.clock = L11R_HTOTAL * (2400 + (vfp) + (vsw) + (vbp)) * (hz) / 1000, \
		.hdisplay = 1080,						\
		.hsync_start = 1080 + L11R_HFP,					\
		.hsync_end = 1080 + L11R_HFP + 8,				\
		.htotal = L11R_HTOTAL,						\
		.vdisplay = 2400,						\
		.vsync_start = 2400 + (vfp),					\
		.vsync_end = 2400 + (vfp) + (vsw),				\
		.vtotal = 2400 + (vfp) + (vsw) + (vbp),				\
		.width_mm = 70,							\
		.height_mm = 155,						\
	}

struct l11r_mode {
	struct drm_display_mode mode;
	u8 reg_60;
	/* how long the panel takes to go over to the rate, from the stock tree */
	unsigned int switch_ms;
};

/*
 * The panel refreshes at the rate register 0x60 selects, and takes its frames
 * over the link when it signals TE. Both modes have the pixel clock of 120 Hz,
 * so the link stays as it is and the panel can switch between them while it
 * is on; at 60 Hz the frame just has twice the lines. The vertical timings are
 * not sent to a command mode panel.
 */
static const struct l11r_mode l11r_modes[] = {
	{ .mode = L11R_MODE(60, 4, 4, L11R_VBP + 3200), .reg_60 = 0x00, .switch_ms = 17 },
	{ .mode = L11R_MODE(120, 4, 4, L11R_VBP), .reg_60 = 0x10 },
};

static const struct l11r_mode *l11r_find_mode(const struct drm_display_mode *mode)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(l11r_modes); i++)
		if (drm_mode_match(mode, &l11r_modes[i].mode,
				   DRM_MODE_MATCH_TIMINGS | DRM_MODE_MATCH_CLOCK))
			return &l11r_modes[i];

	return NULL;
}

static const struct l11r_mode *l11r_current_mode(struct l11r *priv)
{
	struct drm_connector *connector = priv->connector;
	const struct l11r_mode *mode;

	if (!connector || !connector->state || !connector->state->crtc)
		return &l11r_modes[0];

	mode = l11r_find_mode(&connector->state->crtc->state->mode);

	return mode ?: &l11r_modes[0];
}

static int l11r_init(struct l11r *priv)
{
	const struct l11r_mode *mode = l11r_current_mode(priv);
	struct mipi_dsi_multi_context ctx = { .dsi = priv->dsi };
	struct drm_dsc_picture_parameter_set pps;
	u8 pps_cmd[1 + sizeof(pps)];

	drm_dsc_pps_payload_pack(&pps, &priv->dsc);
	pps_cmd[0] = L11R_CMD_COMPRESSION_PPS;
	memcpy(&pps_cmd[1], &pps, sizeof(pps));

	priv->dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_write_seq_multi(&ctx, 0x11, 0x00);
	mipi_dsi_msleep(&ctx, 10);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x35, 0x00);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x9d, 0x01);
	mipi_dsi_dcs_write_buffer_multi(&ctx, pps_cmd, sizeof(pps_cmd));
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x2a, 0x00, 0x00, 0x04, 0x37);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x2b, 0x00, 0x00, 0x09, 0x5f);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb7, 0x4f);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x02);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xec, 0x00, 0xc0, 0xc3, 0x43);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x0d);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xec, 0x19);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x06);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xe4, 0xd0);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x36);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xd3, 0x0f);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf7, 0x03);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xe4, 0xa6, 0x75, 0xa3);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xe9, 0x11, 0x75, 0xa6, 0x75, 0xa3,
				     0x8d, 0x06, 0x20, 0x8c, 0xa2, 0x4e, 0x00,
				     0x32, 0x32);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xdf, 0x83, 0x00, 0x10);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xe6, 0x01);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x08);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xd4, 0x05);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x16);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xd1, 0x2e);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_msleep(&ctx, 90);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x06);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb7, 0x10);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x05);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb7, 0x93);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x53, 0x20);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x51, 0x00, 0x00);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0x29, 0x00);
	mipi_dsi_dcs_write_var_seq_multi(&ctx, 0x60, mode->reg_60);

	return ctx.accum_err;
}

static int l11r_prepare(struct drm_panel *panel)
{
	struct l11r *priv = to_l11r(panel);
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(l11r_supplies), priv->supplies);
	if (ret)
		return ret;
	usleep_range(10000, 11000);

	l11r_reset(priv);

	ret = l11r_init(priv);
	if (ret) {
		gpiod_set_value_cansleep(priv->reset, 1);
		regulator_bulk_disable(ARRAY_SIZE(l11r_supplies), priv->supplies);
		return ret;
	}

	priv->prepared = true;

	return 0;
}

static int l11r_disable(struct drm_panel *panel)
{
	struct l11r *priv = to_l11r(panel);
	struct mipi_dsi_multi_context ctx = { .dsi = priv->dsi };

	priv->dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	mipi_dsi_dcs_set_display_off_multi(&ctx);
	mipi_dsi_msleep(&ctx, 20);
	mipi_dsi_dcs_write_seq_multi(&ctx, MIPI_DCS_WRITE_CONTROL_DISPLAY, 0x20);
	mipi_dsi_dcs_enter_sleep_mode_multi(&ctx);
	mipi_dsi_msleep(&ctx, 120);

	return ctx.accum_err;
}

static int l11r_unprepare(struct drm_panel *panel)
{
	struct l11r *priv = to_l11r(panel);

	priv->prepared = false;
	gpiod_set_value_cansleep(priv->reset, 1);
	regulator_bulk_disable(ARRAY_SIZE(l11r_supplies), priv->supplies);

	return 0;
}

static int l11r_switch_mode(struct drm_panel *panel,
			    const struct drm_display_mode *drm_mode)
{
	struct l11r *priv = to_l11r(panel);
	struct mipi_dsi_multi_context ctx = { .dsi = priv->dsi };
	const struct l11r_mode *mode = l11r_find_mode(drm_mode);

	if (!mode)
		return -EINVAL;

	guard(mutex)(&priv->lock);

	/* qcom,mdss-dsi-timing-switch-command, sent in low power mode */
	mipi_dsi_dcs_write_var_seq_multi(&ctx, 0x60, mode->reg_60);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xb0, 0x16);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xd1, 0x2e);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq_multi(&ctx, 0xf0, 0xa5, 0xa5);
	if (mode->switch_ms)
		mipi_dsi_msleep(&ctx, mode->switch_ms);

	return ctx.accum_err;
}

static int l11r_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct l11r *priv = to_l11r(panel);
	struct drm_display_mode *mode;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(l11r_modes); i++) {
		mode = drm_mode_duplicate(connector->dev, &l11r_modes[i].mode);
		if (!mode)
			return -ENOMEM;

		mode->type = DRM_MODE_TYPE_DRIVER;
		if (!i)
			mode->type |= DRM_MODE_TYPE_PREFERRED;
		drm_mode_set_name(mode);
		drm_mode_probed_add(connector, mode);
	}

	connector->display_info.width_mm = l11r_modes[0].mode.width_mm;
	connector->display_info.height_mm = l11r_modes[0].mode.height_mm;
	priv->connector = connector;

	return ARRAY_SIZE(l11r_modes);
}

/* 6.18 has no devm_drm_panel_add() */
static void l11r_panel_remove(void *panel)
{
	drm_panel_remove(panel);
}

static const struct drm_panel_funcs l11r_panel_funcs = {
	.prepare = l11r_prepare,
	.disable = l11r_disable,
	.unprepare = l11r_unprepare,
	.switch_mode = l11r_switch_mode,
	.get_modes = l11r_get_modes,
};

static int l11r_bl_update_status(struct backlight_device *bl)
{
	struct mipi_dsi_device *dsi = bl_get_data(bl);
	struct l11r *priv = mipi_dsi_get_drvdata(dsi);
	int ret;

	/* drm_panel_enable() sets it again */
	if (!priv->prepared)
		return 0;

	guard(mutex)(&priv->lock);

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_set_display_brightness_large(dsi,
			msm_dc_dim_level(bl, backlight_get_brightness(bl)));
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	return ret < 0 ? ret : 0;
}

static const struct backlight_ops l11r_bl_ops = {
	.update_status = l11r_bl_update_status,
};

static int l11r_probe(struct mipi_dsi_device *dsi)
{
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = L11R_MAX_BRIGHTNESS / 2,
		.max_brightness = L11R_MAX_BRIGHTNESS,
		.scale = BACKLIGHT_SCALE_NON_LINEAR,
	};
	struct device *dev = &dsi->dev;
	struct l11r *priv;
	int ret;

	priv = devm_drm_panel_alloc(dev, struct l11r, panel, &l11r_panel_funcs,
				    DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(priv))
		return PTR_ERR(priv);

	ret = devm_mutex_init(dev, &priv->lock);
	if (ret)
		return ret;

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(l11r_supplies),
					    l11r_supplies, &priv->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	priv->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(priv->reset))
		return dev_err_probe(dev, PTR_ERR(priv->reset), "failed to get reset\n");

	priv->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, priv);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS;

	priv->dsc.dsc_version_major = 1;
	priv->dsc.dsc_version_minor = 1;
	priv->dsc.slice_height = 8;
	priv->dsc.slice_width = 540;
	priv->dsc.slice_count = 2;
	priv->dsc.bits_per_component = 8;
	priv->dsc.bits_per_pixel = 8 << 4; /* 4 fractional bits */
	priv->dsc.block_pred_enable = true;
	dsi->dsc = &priv->dsc;

	priv->panel.prepare_prev_first = true;
	/*
	 * Android's light HALs and the vendor init scripts look for the panel
	 * backlight under the name the downstream kernels give it.
	 */
	priv->panel.backlight = devm_backlight_device_register(dev, "panel0-backlight", dev,
							       dsi, &l11r_bl_ops, &props);
	if (IS_ERR(priv->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(priv->panel.backlight),
				     "failed to register backlight\n");

	drm_panel_add(&priv->panel);
	ret = devm_add_action_or_reset(dev, l11r_panel_remove, &priv->panel);
	if (ret)
		return ret;

	ret = devm_mipi_dsi_attach(dev, dsi);
	if (ret)
		return dev_err_probe(dev, ret, "failed to attach to the DSI host\n");

	return 0;
}

static const struct of_device_id l11r_of_match[] = {
	{ .compatible = "xiaomi,munch-l11r" },
	{ }
};
MODULE_DEVICE_TABLE(of, l11r_of_match);

static struct mipi_dsi_driver l11r_driver = {
	.probe = l11r_probe,
	.driver = {
		.name = "panel-xiaomi-munch-l11r",
		.of_match_table = l11r_of_match,
	},
};
module_mipi_dsi_driver(l11r_driver);

MODULE_DESCRIPTION("Xiaomi POCO F4 L11R AMOLED panel driver");
MODULE_LICENSE("GPL");
