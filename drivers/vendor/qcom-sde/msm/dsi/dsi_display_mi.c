/*
 * Copyright (c) 2019, The Linux Foundation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#undef pr_fmt
#define pr_fmt(fmt)	"mi-dsi-display:[%s] " fmt, __func__

#include <linux/list.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/err.h>

#include "msm_drv.h"
#include "sde_connector.h"
#include "msm_mmu.h"
#include "dsi_display.h"
#include "dsi_panel.h"
#include "dsi_panel_mi.h"
#include "dsi_ctrl.h"
#include "dsi_ctrl_hw.h"
#include "dsi_drm.h"
#include "dsi_clk.h"
#include "dsi_pwr.h"
#include "sde_dbg.h"
#include "dsi_parser.h"
#include "dsi_mi_feature.h"
#include "xiaomi_frame_stat.h"

#define to_dsi_bridge(x)     container_of((x), struct dsi_bridge, base)

static atomic64_t g_param = ATOMIC64_INIT(0);

static char oled_pmic_id_str[4] = {0};
static char oled_wp_info_str[32] = {0};
static bool wp_info_cmdline_flag;

static int __init
oled_pmic_id_setup(char *str)
{
	strscpy(oled_pmic_id_str, str);

	return 1;
}
__setup("androidboot.oled_pmic_id=", oled_pmic_id_setup);


static int __init
oled_wp_info_setup(char *str)
{
	strscpy(oled_wp_info_str, str);
	pr_info("androidboot.oled_wp=%s\n", oled_wp_info_str);
	wp_info_cmdline_flag = 1;
	return 1;
}
__setup("androidboot.oled_wp=", oled_wp_info_setup);

static int dsi_display_set_disp_param(struct drm_connector *connector,
			u32 param_type)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;
	int ret = 0;

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge =  to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	atomic64_set(&g_param, param_type);
	if (sde_kms_is_suspend_blocked(display->drm_dev) &&
		dsi_panel_is_need_tx_cmd(param_type)) {
		pr_err("sde_kms is suspended, skip to set_disp_param\n");
		return -EBUSY;
	}

	ret = dsi_panel_set_disp_param(display->panel, param_type);

	return ret;
}

static ssize_t dsi_display_read_oled_pmic_id(struct drm_connector *connector,
			char *buf)
{
	return snprintf(buf, PAGE_SIZE, "%s\n", oled_pmic_id_str);
}

static ssize_t dsi_display_read_panel_info(struct drm_connector *connector,
			char *buf)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;
	char *pname = NULL;
	ssize_t ret = 0;

	pname = dsi_display_get_cmdline_panel_info();
	if (pname) {
		ret = snprintf(buf, PAGE_SIZE, "panel_name=%s\n", pname);
		kfree(pname);
	} else {
		if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
			pr_err("Invalid connector/encoder/bridge ptr\n");
			return -EINVAL;
		}

		c_bridge =  to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
		display = c_bridge->display;
		if (!display || !display->panel) {
			pr_err("Invalid display/panel ptr\n");
			return -EINVAL;
		}

		if (display->name) {
			/* find the last occurrence of a character in a string */
			pname = strrchr(display->name, ',');
			if (pname && *pname)
				ret = snprintf(buf, PAGE_SIZE, "panel_name=%s\n", ++pname);
			else
				ret = snprintf(buf, PAGE_SIZE, "panel_name=%s\n", display->name);
		} else {
			ret = snprintf(buf, PAGE_SIZE, "panel_name=%s\n", "null");
		}
	}

	return ret;
}

static ssize_t dsi_display_read_wp_info(struct drm_connector *connector,
			char *buf)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;

	if (wp_info_cmdline_flag)
		return snprintf(buf, PAGE_SIZE, "%s\n", oled_wp_info_str);

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge = to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	return dsi_panel_read_wp_info(display->panel, buf);
}

static ssize_t dsi_display_read_dynamic_fps(struct drm_connector *connector,
			char *buf)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;
	struct dsi_display_mode *cur_mode = NULL;
	ssize_t ret = 0;

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge =  to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	mutex_lock(&display->display_lock);
	cur_mode = display->panel->cur_mode;
	if (cur_mode)
		ret = snprintf(buf, PAGE_SIZE, "%d\n", cur_mode->timing.refresh_rate);
	else
		ret = snprintf(buf, PAGE_SIZE, "%s\n", "null");

	mutex_unlock(&display->display_lock);

	return ret;
}

static int dsi_display_set_doze_brightness(struct drm_connector *connector,
			int doze_brightness)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge =  to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	return dsi_panel_set_doze_brightness(display->panel, doze_brightness, true);
}

static ssize_t dsi_display_get_doze_brightness(struct drm_connector *connector,
			char *buf)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge =  to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	return dsi_panel_get_doze_brightness(display->panel, buf);
}

int dsi_display_hbm_set_disp_param(struct drm_connector *connector,
				u32 op_code)
{
	int rc = 0;
	struct sde_connector *c_conn;

	c_conn = to_sde_connector(connector);

	pr_debug("%s fod hbm command:0x%x\n", __func__, op_code);

	if (op_code == DISPPARAM_HBM_FOD_ON) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_FOD_ON);
	} else if (op_code == DISPPARAM_HBM_FOD_OFF) {
		/* close HBM and restore DC */
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_FOD_OFF);
	} else if (op_code == DISPPARAM_DIMMING_OFF) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_DIMMING_OFF);
	} else if (op_code == DISPPARAM_HBM_BACKLIGHT_RESEND) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_BACKLIGHT_RESEND);
	}

	return rc;
}

static ssize_t dsi_display_fod_get(struct drm_connector *connector, char *buf)
{
	struct dsi_display *display = NULL;
	struct dsi_bridge *c_bridge = NULL;

	if (!connector || !connector->encoder || !drm_bridge_chain_get_first_bridge(connector->encoder)) {
		pr_err("Invalid connector/encoder/bridge ptr\n");
		return -EINVAL;
	}

	c_bridge = to_dsi_bridge(drm_bridge_chain_get_first_bridge(connector->encoder));
	display = c_bridge->display;
	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	return snprintf(buf, PAGE_SIZE, "%d\n", display->panel->mi_cfg.fod_ui_ready);
}

int dsi_display_esd_irq_ctrl(struct dsi_display *display,
		bool enable)
{
	int rc = 0;

	if (!display) {
		DSI_ERR("Invalid params\n");
		return -EINVAL;
	}

	mutex_lock(&display->display_lock);

	rc = dsi_panel_esd_irq_ctrl(display->panel, enable);
	if (rc)
		pr_err("[%s] failed to set esd irq, rc=%d\n",
				display->name, rc);

	mutex_unlock(&display->display_lock);

	return rc;
}

static int dsi_display_set_thermal_hbm_disabled(struct drm_connector *connector,
			bool thermal_hbm_disabled)
{
	struct sde_connector *c_conn = NULL;
	struct dsi_display *display = NULL;

	if (!connector) {
		pr_err("invalid argument\n");
		return -EINVAL;
	}

	c_conn = to_sde_connector(connector);
	if (!c_conn->display) {
		pr_err("invalid connector display\n");
		return -EINVAL;
	}

	if (c_conn->connector_type != DRM_MODE_CONNECTOR_DSI) {
		pr_err("unsupported connector (%s)\n", connector->name);
		return -EINVAL;
	}

	display = (struct dsi_display *)c_conn->display;
	return dsi_panel_set_thermal_hbm_disabled(display->panel, thermal_hbm_disabled);
}

static int dsi_display_get_thermal_hbm_disabled(struct drm_connector *connector,
			bool *thermal_hbm_disabled)
{
	struct sde_connector *c_conn = NULL;
	struct dsi_display *display = NULL;

	if (!connector) {
		pr_err("invalid argument\n");
		return -EINVAL;
	}

	c_conn = to_sde_connector(connector);
	if (!c_conn->display) {
		pr_err("invalid connector display\n");
		return -EINVAL;
	}

	if (c_conn->connector_type != DRM_MODE_CONNECTOR_DSI) {
		pr_err("unsupported connector (%s)\n", connector->name);
		return -EINVAL;
	}

	display = (struct dsi_display *)c_conn->display;
	return dsi_panel_get_thermal_hbm_disabled(display->panel, thermal_hbm_disabled);
}

static ssize_t dsi_display_get_hw_vsync_info(struct drm_connector *connector,
			char *buf)
{
	struct sde_connector *c_conn = NULL;
	struct dsi_display *display = NULL;

	if (!connector) {
		pr_err("invalid argument\n");
		return -EINVAL;
	}

	c_conn = to_sde_connector(connector);
	if (!c_conn->display) {
		pr_err("invalid connector display\n");
		return -EINVAL;
	}

	if (c_conn->connector_type != DRM_MODE_CONNECTOR_DSI) {
		pr_err("unsupported connector (%s)\n", connector->name);
		return -EINVAL;
	}

	display = (struct dsi_display *)c_conn->display;

	return calc_hw_vsync_info(display->panel, buf);
}

/* Downstream userspace looks for these files on cardN-DSI-M. */
static struct msm_drm_private *mi_drm_private(struct device *dev)
{
	struct drm_connector *conn = dev_get_drvdata(dev);

	return conn->dev->dev_private;
}

static ssize_t complete_commit_time_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	struct msm_drm_private *priv = mi_drm_private(dev);

	return sysfs_emit(buf, "%lld\n", READ_ONCE(priv->complete_commit_time));
}
static DEVICE_ATTR_RO(complete_commit_time);

#define PCC_ROW(c) "pcc_cfg_" #c "_c=%d\npcc_cfg_" #c "_r=%d\n" \
		   "pcc_cfg_" #c "_g=%d\npcc_cfg_" #c "_b=%d\n"
#define PCC_FORMAT PCC_ROW(r) PCC_ROW(g) PCC_ROW(b)

static ssize_t disp_pcc_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct msm_drm_private *priv = mi_drm_private(dev);
	struct drm_msm_pcc v;

	mutex_lock(&priv->pcc_lock);
	v = priv->color_transform;
	mutex_unlock(&priv->pcc_lock);
	return sysfs_emit(buf, PCC_FORMAT,
			  v.r.c, v.r.r, v.r.g, v.r.b,
			  v.g.c, v.g.r, v.g.g, v.g.b,
			  v.b.c, v.b.r, v.b.g, v.b.b);
}

static ssize_t disp_pcc_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct msm_drm_private *priv = mi_drm_private(dev);
	struct drm_msm_pcc v = {};

	if (sscanf(buf, PCC_FORMAT,
		   &v.r.c, &v.r.r, &v.r.g, &v.r.b,
		   &v.g.c, &v.g.r, &v.g.g, &v.g.b,
		   &v.b.c, &v.b.r, &v.b.g, &v.b.b) != 12)
		return -EINVAL;
	mutex_lock(&priv->pcc_lock);
	priv->color_transform = v;
	mutex_unlock(&priv->pcc_lock);
	return count;
}
static DEVICE_ATTR_RW(disp_pcc);

static ssize_t disp_param_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	return sysfs_emit(buf, "0x%08X\n", (u32)atomic64_read(&g_param));
}

static ssize_t disp_param_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	u32 param;
	int ret = kstrtou32(buf, 16, &param);

	if (!ret)
		ret = dsi_display_set_disp_param(dev_get_drvdata(dev), param);
	return ret < 0 ? ret : count;
}
static DEVICE_ATTR_RW(disp_param);

static ssize_t doze_brightness_store(struct device *dev, struct device_attribute *attr,
				     const char *buf, size_t count)
{
	int level;
	int ret = kstrtoint(buf, 0, &level);

	if (!ret)
		ret = dsi_display_set_doze_brightness(dev_get_drvdata(dev), level);
	return ret < 0 ? ret : count;
}

static ssize_t thermal_hbm_disabled_store(struct device *dev, struct device_attribute *attr,
					  const char *buf, size_t count)
{
	bool disabled;
	int ret = kstrtobool(buf, &disabled);

	if (!ret)
		ret = dsi_display_set_thermal_hbm_disabled(dev_get_drvdata(dev), disabled);
	return ret < 0 ? ret : count;
}

static ssize_t thermal_hbm_disabled_show(struct device *dev, struct device_attribute *attr,
					 char *buf)
{
	bool disabled;
	int ret = dsi_display_get_thermal_hbm_disabled(dev_get_drvdata(dev), &disabled);

	return ret < 0 ? ret : sysfs_emit(buf, "%d\n", disabled);
}
static DEVICE_ATTR_RW(thermal_hbm_disabled);
static DEVICE_ATTR_RO(smart_fps_value);

static ssize_t doze_brightness_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_get_doze_brightness(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RW(doze_brightness);

static ssize_t panel_info_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_read_panel_info(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(panel_info);

static ssize_t oled_pmic_id_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_read_oled_pmic_id(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(oled_pmic_id);

static ssize_t dynamic_fps_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_read_dynamic_fps(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(dynamic_fps);

static ssize_t wp_info_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_read_wp_info(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(wp_info);

static ssize_t hw_vsync_info_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_get_hw_vsync_info(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(hw_vsync_info);

static ssize_t fod_ui_ready_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return dsi_display_fod_get(dev_get_drvdata(dev), buf);
}
static DEVICE_ATTR_RO(fod_ui_ready);

static struct attribute *dsi_mi_attrs[] = {
	&dev_attr_complete_commit_time.attr,
	&dev_attr_disp_pcc.attr,
	&dev_attr_disp_param.attr,
	&dev_attr_thermal_hbm_disabled.attr,
	&dev_attr_smart_fps_value.attr,
	&dev_attr_doze_brightness.attr,
	&dev_attr_panel_info.attr,
	&dev_attr_oled_pmic_id.attr,
	&dev_attr_dynamic_fps.attr,
	&dev_attr_wp_info.attr,
	&dev_attr_hw_vsync_info.attr,
	&dev_attr_fod_ui_ready.attr,
	NULL,
};

const struct attribute_group dsi_mi_attr_group = {
	.attrs = dsi_mi_attrs,
};
