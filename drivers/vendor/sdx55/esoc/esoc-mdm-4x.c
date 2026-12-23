// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2013-2019, The Linux Foundation. All rights reserved. */
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spmi.h>

#include "../ssr/subsystem_notif.h"
#include "esoc-mdm.h"
#include "mdm-dbg.h"

#define SDX55_STATUS_TIMEOUT_MS	120000

int sdx55_esoc_command(struct sdx55_esoc *esoc, enum esoc_cmd command)
{
	bool sbl_ready;
	int ret;

	lockdep_assert_held(&esoc->lock);
	if (esoc->dead)
		return -ENODEV;

	switch (command) {
	case ESOC_PWR_ON:
		sbl_ready = !esoc->powered && esoc->hook &&
			    esoc->hook->esoc_link_sbl_ready &&
			    esoc->hook->esoc_link_sbl_ready(esoc->hook->priv);
		/* Quiesce any probe-initiated MHI boot before PON resets the modem. */
		if (!sbl_ready && esoc->hook && esoc->hook->esoc_link_power_off)
			esoc->hook->esoc_link_power_off(esoc->hook->priv,
						      ESOC_HOOK_MDM_DOWN);
		esoc->status_high = false;
		return sdx55_mdm_first_power_on(esoc, !sbl_ready);
	case ESOC_PWR_OFF:
		return -EOPNOTSUPP;
	case ESOC_FORCE_PWR_OFF:
		cancel_delayed_work(&esoc->status_check);
		esoc->status_high = false;
		ret = sdx55_mdm_power_down(esoc);
		if (!ret)
			esoc->powered = false;
		return ret;
	case ESOC_RESET:
		cancel_delayed_work(&esoc->status_check);
		esoc->status_high = false;
		if (esoc->hook && esoc->hook->esoc_link_power_off)
			esoc->hook->esoc_link_power_off(esoc->hook->priv,
						      ESOC_HOOK_MDM_DOWN);
		ret = sdx55_pon_reset(esoc->pon);
		if (!ret && esoc->powered && esoc->hook && esoc->hook->esoc_link_power_on)
			ret = esoc->hook->esoc_link_power_on(esoc->hook->priv, 0);
		return ret;
	case ESOC_PREPARE_DEBUG:
		return gpiod_set_value_cansleep(esoc->ap_errfatal, 1);
	case ESOC_EXE_DEBUG:
		return sdx55_mdm_debug_capture();
	case ESOC_EXIT_DEBUG:
		return gpiod_set_value_cansleep(esoc->ap_errfatal, 0);
	default:
		return -EINVAL;
	}
}

int sdx55_esoc_notify(struct sdx55_esoc *esoc, enum esoc_notify notify)
{
	int status, ret;

	lockdep_assert_held(&esoc->lock);

	switch (notify) {
	case ESOC_IMG_XFER_DONE:
		status = gpiod_get_value_cansleep(esoc->mdm_status);
		if (status < 0)
			return status;
		if (!status && esoc->powered)
			mod_delayed_work(system_percpu_wq, &esoc->status_check,
					 msecs_to_jiffies(SDX55_STATUS_TIMEOUT_MS));
		return 0;
	case ESOC_BOOT_DONE:
		sdx55_ssr_event(esoc, ESOC_RUN_STATE);
		return 0;
	case ESOC_IMG_XFER_RETRY:
		ret = sdx55_esoc_command(esoc, ESOC_RESET);
		if (ret && esoc->boot_pending) {
			WRITE_ONCE(esoc->boot_result, ret);
			WRITE_ONCE(esoc->boot_pending, false);
			wake_up_all(&esoc->wait);
		}
		return ret;
	case ESOC_IMG_XFER_FAIL:
	case ESOC_BOOT_FAIL:
		sdx55_ssr_event(esoc, ESOC_INVALID_STATE);
		return 0;
	case ESOC_PON_RETRY:
		sdx55_ssr_event(esoc, ESOC_RETRY_PON_EVT);
		return 0;
	case ESOC_UPGRADE_AVAILABLE:
	case ESOC_DEBUG_DONE:
	case ESOC_DEBUG_FAIL:
		return 0;
	case ESOC_PRIMARY_CRASH:
		return gpiod_set_value_cansleep(esoc->ap_errfatal, 1);
	case ESOC_PRIMARY_REBOOT:
		if (esoc->hook && esoc->hook->esoc_link_power_off)
			esoc->hook->esoc_link_power_off(esoc->hook->priv,
						      ESOC_HOOK_MDM_DOWN);
		return sdx55_esoc_command(esoc, ESOC_FORCE_PWR_OFF);
	default:
		return -EINVAL;
	}
}

static void sdx55_status_check(struct work_struct *work)
{
	struct sdx55_esoc *esoc =
		container_of(to_delayed_work(work), struct sdx55_esoc, status_check);
	int status;

	mutex_lock(&esoc->lock);
	if (!esoc->dead && esoc->powered) {
		status = gpiod_get_value_cansleep(esoc->mdm_status);
		if (status <= 0)
			sdx55_ssr_event(esoc, ESOC_UNEXPECTED_RESET);
	}
	mutex_unlock(&esoc->lock);
}

static irqreturn_t sdx55_status_irq(int irq, void *data)
{
	struct sdx55_esoc *esoc = data;
	int status;

	mutex_lock(&esoc->lock);
	if (!esoc->dead && esoc->powered) {
		status = gpiod_get_value_cansleep(esoc->mdm_status);
		if (status > 0) {
			esoc->status_high = true;
			cancel_delayed_work(&esoc->status_check);
			if (esoc->hook && esoc->hook->esoc_link_power_on)
				esoc->hook->esoc_link_power_on(esoc->hook->priv, 0);
			sdx55_ssr_event(esoc, ESOC_BOOT_STATE);
		} else if (!status && esoc->status_high) {
			esoc->status_high = false;
			sdx55_ssr_event(esoc, ESOC_UNEXPECTED_RESET);
		}
	}
	mutex_unlock(&esoc->lock);
	return IRQ_HANDLED;
}

static irqreturn_t sdx55_errfatal_irq(int irq, void *data)
{
	struct sdx55_esoc *esoc = data;

	mutex_lock(&esoc->lock);
	/* The line also rises when we reset the modem, its status is low then. */
	if (!esoc->dead && esoc->powered &&
	    gpiod_get_value_cansleep(esoc->mdm_status) > 0)
		sdx55_ssr_event(esoc, ESOC_ERR_FATAL);
	mutex_unlock(&esoc->lock);
	return IRQ_HANDLED;
}

static int sdx55_request_gpio_irq(struct sdx55_esoc *esoc, struct gpio_desc *gpio,
				irq_handler_t handler, unsigned long flags,
				const char *name)
{
	int irq = gpiod_to_irq(gpio);

	if (irq < 0)
		return irq;

	return devm_request_threaded_irq(esoc->dev, irq, NULL, handler,
					IRQF_ONESHOT | flags, name, esoc);
}

static int sdx55_init_gpios(struct sdx55_esoc *esoc)
{
	struct device *dev = esoc->dev;
	int ret;

	esoc->ap_status = devm_gpiod_get(dev, "ap2mdm-status", GPIOD_OUT_LOW);
	if (IS_ERR(esoc->ap_status))
		return PTR_ERR(esoc->ap_status);
	esoc->ap_errfatal = devm_gpiod_get(dev, "ap2mdm-errfatal", GPIOD_OUT_LOW);
	if (IS_ERR(esoc->ap_errfatal))
		return PTR_ERR(esoc->ap_errfatal);
	esoc->mdm_status = devm_gpiod_get(dev, "mdm2ap-status", GPIOD_IN);
	if (IS_ERR(esoc->mdm_status))
		return PTR_ERR(esoc->mdm_status);
	esoc->mdm_errfatal = devm_gpiod_get(dev, "mdm2ap-errfatal", GPIOD_IN);
	if (IS_ERR(esoc->mdm_errfatal))
		return PTR_ERR(esoc->mdm_errfatal);

	ret = sdx55_request_gpio_irq(esoc, esoc->mdm_status, sdx55_status_irq,
				     IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
				     "sdx55-status");
	if (ret)
		return ret;

	return sdx55_request_gpio_irq(esoc, esoc->mdm_errfatal, sdx55_errfatal_irq,
				      IRQF_TRIGGER_RISING, "sdx55-errfatal");
}

static void sdx55_put_esoc(void *data)
{
	sdx55_esoc_put(data);
}

static void sdx55_put_pon(void *data)
{
	spmi_device_put(data);
}

static int sdx55_find_pon(struct sdx55_esoc *esoc)
{
	struct device *dev = esoc->dev;
	struct device_node *node;
	struct device_link *link;
	int ret;

	node = of_parse_phandle(dev->of_node, "qcom,modem-pon", 0);
	if (!node)
		return -EINVAL;

	if (!of_device_is_compatible(node, "qcom,sdx55-modem-pon")) {
		of_node_put(node);
		return -EINVAL;
	}

	esoc->pon = spmi_find_device_by_of_node(node);
	of_node_put(node);
	if (!esoc->pon)
		return -EPROBE_DEFER;

	ret = devm_add_action_or_reset(dev, sdx55_put_pon, esoc->pon);
	if (ret)
		return ret;

	link = device_link_add(dev, &esoc->pon->dev, DL_FLAG_AUTOREMOVE_CONSUMER);
	if (!link)
		return -EINVAL;

	if (READ_ONCE(link->status) != DL_STATE_CONSUMER_PROBE ||
	    !spmi_device_get_drvdata(esoc->pon))
		return -EPROBE_DEFER;

	return 0;
}

static int sdx55_mdm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sdx55_esoc *esoc;
	int ret;

	esoc = kzalloc(sizeof(*esoc), GFP_KERNEL);
	if (!esoc)
		return -ENOMEM;
	esoc->dev = dev;
	kref_init(&esoc->ref);
	mutex_init(&esoc->lock);
	init_waitqueue_head(&esoc->wait);
	INIT_KFIFO(esoc->requests);
	INIT_KFIFO(esoc->events);
	INIT_DELAYED_WORK(&esoc->status_check, sdx55_status_check);
	esoc->boot_fail_action = BOOT_FAIL_ACTION_NOP;
	esoc->boot_retries = 3;

	ret = devm_add_action_or_reset(dev, sdx55_put_esoc, esoc);
	if (ret)
		return ret;
	ret = of_property_read_string(dev->of_node, "qcom,mdm-link-info",
				      &esoc->link_info);
	if (ret)
		return dev_err_probe(dev, ret, "missing modem link information\n");
	ret = sdx55_find_pon(esoc);
	if (ret)
		return dev_err_probe(dev, ret, "modem PON is unavailable\n");
	ret = sdx55_init_gpios(esoc);
	if (ret)
		return dev_err_probe(dev, ret, "failed to acquire modem GPIOs\n");

	ret = sdx55_esoc_publish(esoc);
	if (ret)
		return ret;
	ret = sdx55_esoc_add_clink(esoc);
	if (ret)
		goto disconnect;
	ret = sdx55_ssr_register(esoc);
	if (ret)
		goto del_clink;
	ret = sdx55_esoc_register_dev(esoc);
	if (ret) {
		sdx55_esoc_disconnect(esoc);
		sdx55_ssr_unregister(esoc);
		goto del_clink;
	}

	platform_set_drvdata(pdev, esoc);
	return 0;

del_clink:
	sdx55_esoc_del_clink(esoc);
disconnect:
	sdx55_esoc_disconnect(esoc);
	sdx55_esoc_unpublish(esoc);
	cancel_delayed_work_sync(&esoc->status_check);
	return ret;
}

static void sdx55_mdm_remove(struct platform_device *pdev)
{
	struct sdx55_esoc *esoc = platform_get_drvdata(pdev);

	sdx55_esoc_disconnect(esoc);
	sdx55_esoc_unpublish(esoc);
	sdx55_esoc_unregister_dev(esoc);
	sdx55_ssr_unregister(esoc);
	sdx55_esoc_del_clink(esoc);
	cancel_delayed_work_sync(&esoc->status_check);
}

static const struct of_device_id sdx55_mdm_of_match[] = {
	{ .compatible = "qcom,ext-sdx55m" },
	{ }
};
MODULE_DEVICE_TABLE(of, sdx55_mdm_of_match);

static struct platform_driver sdx55_mdm_driver = {
	.probe = sdx55_mdm_probe,
	.remove = sdx55_mdm_remove,
	.driver = {
		.name = "sdx55-esoc",
		.of_match_table = sdx55_mdm_of_match,
	},
};
module_platform_driver(sdx55_mdm_driver);

MODULE_LICENSE("GPL");
