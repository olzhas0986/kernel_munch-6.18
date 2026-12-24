// SPDX-License-Identifier: GPL-2.0-only
/*
 * FPC1020 fingerprint sensor
 *
 * The secure world talks to the sensor. This driver only switches the supply and
 * the reset line and reports the interrupt. The fingerprint HAL controls it with
 * the files in sysfs that it knows from msm-4.19.
 *
 * A phone has either this sensor or one from Goodix on the same two pins, and
 * the HAL may try both. So the pins are taken only while the HAL asks for them.
 *
 * Copyright (c) 2015 Fingerprint Cards AB <tech@fingerprints.com>
 * Copyright (C) 2022 Xiaomi, Inc.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/regulator/consumer.h>
#include <linux/string.h>
#include <linux/sysfs.h>

/* Time for the HAL to handle the interrupt before the phone may sleep again */
#define FPC1020_WAKE_MS	2000

struct fpc1020 {
	struct device *dev;
	struct regulator *vdd;

	struct mutex lock;		/* for the fields below */
	struct gpio_desc *irq_gpiod;	/* NULL if the interrupt is not taken */
	struct gpio_desc *reset_gpiod;	/* NULL if the sensor is off */
};

static irqreturn_t fpc1020_irq(int irq, void *data)
{
	struct fpc1020 *fpc = data;

	pm_wakeup_event(fpc->dev, FPC1020_WAKE_MS);
	sysfs_notify(&fpc->dev->kobj, NULL, "irq");

	return IRQ_HANDLED;
}

static int fpc1020_take_irq(struct fpc1020 *fpc)
{
	struct gpio_desc *gpiod;
	int irq, rc;

	if (fpc->irq_gpiod)
		return 0;

	gpiod = gpiod_get(fpc->dev, "irq", GPIOD_IN);
	if (IS_ERR(gpiod))
		return PTR_ERR(gpiod);

	irq = gpiod_to_irq(gpiod);
	rc = irq < 0 ? irq :
	     request_threaded_irq(irq, NULL, fpc1020_irq,
				  IRQF_TRIGGER_RISING | IRQF_ONESHOT,
				  dev_name(fpc->dev), fpc);
	if (rc) {
		gpiod_put(gpiod);
		return rc;
	}

	enable_irq_wake(irq);
	fpc->irq_gpiod = gpiod;

	return 0;
}

static void fpc1020_give_irq(struct fpc1020 *fpc)
{
	int irq;

	if (!fpc->irq_gpiod)
		return;

	irq = gpiod_to_irq(fpc->irq_gpiod);
	disable_irq_wake(irq);
	free_irq(irq, fpc);
	gpiod_put(fpc->irq_gpiod);
	fpc->irq_gpiod = NULL;
}

static int fpc1020_power_on(struct fpc1020 *fpc)
{
	struct gpio_desc *gpiod;
	int rc;

	if (fpc->reset_gpiod)
		return 0;

	/* In reset until the supply is up */
	gpiod = gpiod_get(fpc->dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(gpiod))
		return PTR_ERR(gpiod);

	rc = regulator_enable(fpc->vdd);
	if (rc) {
		gpiod_put(gpiod);
		return rc;
	}
	usleep_range(100, 1000);

	/* The reset pulse of msm-4.19 */
	gpiod_set_value_cansleep(gpiod, 0);
	usleep_range(100, 200);
	gpiod_set_value_cansleep(gpiod, 1);
	usleep_range(5000, 5100);
	gpiod_set_value_cansleep(gpiod, 0);
	usleep_range(5000, 5100);

	fpc->reset_gpiod = gpiod;

	return 0;
}

static void fpc1020_power_off(struct fpc1020 *fpc)
{
	if (!fpc->reset_gpiod)
		return;

	gpiod_set_value_cansleep(fpc->reset_gpiod, 1);
	usleep_range(100, 1000);
	regulator_disable(fpc->vdd);
	gpiod_put(fpc->reset_gpiod);
	fpc->reset_gpiod = NULL;
}

/* Has nothing to do with a regulator any more: take or give back the pins */
static ssize_t request_vreg_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct fpc1020 *fpc = dev_get_drvdata(dev);
	int rc = 0;

	guard(mutex)(&fpc->lock);

	if (sysfs_streq(buf, "enable")) {
		rc = fpc1020_take_irq(fpc);
	} else if (sysfs_streq(buf, "disable")) {
		fpc1020_power_off(fpc);
		fpc1020_give_irq(fpc);
	} else {
		return -EINVAL;
	}

	return rc ?: count;
}
static DEVICE_ATTR_WO(request_vreg);

static ssize_t device_prepare_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct fpc1020 *fpc = dev_get_drvdata(dev);
	int rc = 0;

	guard(mutex)(&fpc->lock);

	if (sysfs_streq(buf, "enable"))
		rc = fpc1020_power_on(fpc);
	else if (sysfs_streq(buf, "disable"))
		fpc1020_power_off(fpc);
	else
		return -EINVAL;

	return rc ?: count;
}
static DEVICE_ATTR_WO(device_prepare);

/* The HAL polls this file and reads the level of the line from it */
static ssize_t irq_show(struct device *dev, struct device_attribute *attr,
			char *buf)
{
	struct fpc1020 *fpc = dev_get_drvdata(dev);
	int level = 0;

	guard(mutex)(&fpc->lock);

	if (fpc->irq_gpiod)
		level = gpiod_get_value_cansleep(fpc->irq_gpiod);

	return sysfs_emit(buf, "%d\n", level);
}

/* The HAL must be able to write here, but msm-4.19 does nothing with it either */
static ssize_t ignored_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	return count;
}
static DEVICE_ATTR(irq, 0600, irq_show, ignored_store);
static DEVICE_ATTR(power_cfg, 0200, NULL, ignored_store);
static DEVICE_ATTR(wakeup_enable, 0200, NULL, ignored_store);
static DEVICE_ATTR(fingerdown_wait, 0200, NULL, ignored_store);

static struct attribute *fpc1020_attrs[] = {
	&dev_attr_request_vreg.attr,
	&dev_attr_device_prepare.attr,
	&dev_attr_irq.attr,
	&dev_attr_power_cfg.attr,
	&dev_attr_wakeup_enable.attr,
	&dev_attr_fingerdown_wait.attr,
	NULL
};
ATTRIBUTE_GROUPS(fpc1020);

static int fpc1020_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct fpc1020 *fpc;
	int rc;

	fpc = devm_kzalloc(dev, sizeof(*fpc), GFP_KERNEL);
	if (!fpc)
		return -ENOMEM;

	fpc->dev = dev;
	platform_set_drvdata(pdev, fpc);

	fpc->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(fpc->vdd))
		return dev_err_probe(dev, PTR_ERR(fpc->vdd),
				     "failed to get the supply\n");

	rc = devm_mutex_init(dev, &fpc->lock);
	if (rc)
		return rc;

	return devm_device_init_wakeup(dev);
}

static void fpc1020_remove(struct platform_device *pdev)
{
	struct fpc1020 *fpc = platform_get_drvdata(pdev);

	fpc1020_power_off(fpc);
	fpc1020_give_irq(fpc);
}

static const struct of_device_id fpc1020_of_match[] = {
	{ .compatible = "fpc,fpc1020" },
	{}
};
MODULE_DEVICE_TABLE(of, fpc1020_of_match);

static struct platform_driver fpc1020_driver = {
	.driver = {
		.name = "fpc1020",
		.of_match_table = fpc1020_of_match,
		.dev_groups = fpc1020_groups,
	},
	.probe = fpc1020_probe,
	.remove = fpc1020_remove,
};
module_platform_driver(fpc1020_driver);

MODULE_DESCRIPTION("FPC1020 fingerprint sensor");
MODULE_LICENSE("GPL");
