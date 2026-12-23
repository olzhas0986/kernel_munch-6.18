// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2014-2020, The Linux Foundation. All rights reserved.
 *
 * Tells the sensor DSP when the system sleeps, and lets it wake the system.
 */
#include <linux/bits.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/soc/qcom/smem_state.h>
#include <linux/suspend.h>

#define AWAKE_BIT		BIT(12)
#define SLEEPSTATE_WAKE_MS	100

struct smp2p_sleepstate {
	struct qcom_smem_state *state;
	struct wakeup_source *ws;
	struct notifier_block nb;
};

static int smp2p_sleepstate_notify(struct notifier_block *nb, unsigned long event,
				   void *unused)
{
	struct smp2p_sleepstate *ss = container_of(nb, struct smp2p_sleepstate, nb);

	if (event == PM_SUSPEND_PREPARE)
		qcom_smem_state_update_bits(ss->state, AWAKE_BIT, 0);
	else if (event == PM_POST_SUSPEND)
		qcom_smem_state_update_bits(ss->state, AWAKE_BIT, AWAKE_BIT);

	return NOTIFY_DONE;
}

static irqreturn_t smp2p_sleepstate_irq(int irq, void *data)
{
	struct smp2p_sleepstate *ss = data;

	__pm_wakeup_event(ss->ws, SLEEPSTATE_WAKE_MS);
	return IRQ_HANDLED;
}

static int smp2p_sleepstate_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct smp2p_sleepstate *ss;
	unsigned int bit;
	int irq, ret;

	ss = devm_kzalloc(dev, sizeof(*ss), GFP_KERNEL);
	if (!ss)
		return -ENOMEM;

	ss->state = devm_qcom_smem_state_get(dev, NULL, &bit);
	if (IS_ERR(ss->state))
		return dev_err_probe(dev, PTR_ERR(ss->state), "no smem state\n");

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	ss->ws = wakeup_source_register(dev, "smp2p-sleepstate");
	if (!ss->ws)
		return -ENOMEM;

	ret = devm_request_threaded_irq(dev, irq, NULL, smp2p_sleepstate_irq,
					IRQF_ONESHOT | IRQF_TRIGGER_RISING,
					"smp2p_sleepstate", ss);
	if (ret)
		goto err_ws;

	qcom_smem_state_update_bits(ss->state, AWAKE_BIT, AWAKE_BIT);
	ss->nb.notifier_call = smp2p_sleepstate_notify;
	ss->nb.priority = INT_MAX;
	ret = register_pm_notifier(&ss->nb);
	if (ret)
		goto err_irq;

	return 0;

err_irq:
	devm_free_irq(dev, irq, ss);
err_ws:
	wakeup_source_unregister(ss->ws);
	return ret;
}

static const struct of_device_id smp2p_sleepstate_match[] = {
	{ .compatible = "qcom,smp2p-sleepstate" },
	{ }
};
MODULE_DEVICE_TABLE(of, smp2p_sleepstate_match);

static struct platform_driver smp2p_sleepstate_driver = {
	.probe = smp2p_sleepstate_probe,
	.driver = {
		.name = "smp2p_sleepstate",
		.of_match_table = smp2p_sleepstate_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(smp2p_sleepstate_driver);

MODULE_DESCRIPTION("Sleep state of the system for the sensor DSP");
MODULE_LICENSE("GPL");
