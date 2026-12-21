// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2013-2019, The Linux Foundation. All rights reserved. */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/jiffies.h>

#include "esoc.h"

#define SDX55_BOOT_TIMEOUT	(120 * HZ)

static int sdx55_mdm_stop_locked(struct sdx55_esoc *esoc, unsigned int flags)
{
	int ret;

	lockdep_assert_held(&esoc->lock);
	if (!esoc->powered)
		return 0;

	if (esoc->hook) {
		if ((flags & ESOC_HOOK_MDM_CRASH) && esoc->hook->esoc_link_mdm_crash)
			esoc->hook->esoc_link_mdm_crash(esoc->hook->priv);
		if (esoc->hook->esoc_link_power_off)
			esoc->hook->esoc_link_power_off(esoc->hook->priv, flags);
	}

	ret = sdx55_esoc_command(esoc, ESOC_FORCE_PWR_OFF);
	if (esoc->req_engine && sdx55_esoc_queue_request(esoc, ESOC_REQ_SHUTDOWN))
		dev_warn(esoc->dev, "could not queue modem shutdown request\n");
	return ret;
}

int sdx55_mdm_shutdown(struct sdx55_esoc *esoc, unsigned int flags)
{
	int ret;

	mutex_lock(&esoc->lock);
	ret = sdx55_esoc_command(esoc, ESOC_PWR_OFF);
	if (ret == -EOPNOTSUPP) {
		dev_dbg(esoc->dev, "graceful shutdown unavailable, using warm reset\n");
		ret = sdx55_mdm_stop_locked(esoc, flags);
	}
	mutex_unlock(&esoc->lock);
	return ret;
}

int sdx55_mdm_powerup(struct sdx55_esoc *esoc, unsigned int flags)
{
	enum esoc_boot_fail_action action;
	unsigned int remaining;
	long waited;
	int ret, stop_ret;
	bool retry, retryable;

	waited = wait_event_interruptible_timeout(esoc->wait,
			READ_ONCE(esoc->dead) || READ_ONCE(esoc->req_engine),
			SDX55_BOOT_TIMEOUT);
	if (waited <= 0)
		return waited ?: -ETIMEDOUT;

	mutex_lock(&esoc->lock);
	remaining = esoc->boot_retries;

	for (;;) {
		if (esoc->dead || !esoc->req_engine) {
			ret = esoc->dead ? -ENODEV : -ENOTCONN;
			break;
		}

		WRITE_ONCE(esoc->boot_pending, true);
		esoc->boot_result = -EINPROGRESS;
		esoc->boot_may_retry = false;
		ret = sdx55_esoc_command(esoc, ESOC_PWR_ON);
		if (!ret && esoc->hook && esoc->hook->esoc_link_power_on)
			ret = esoc->hook->esoc_link_power_on(esoc->hook->priv, flags);
		if (ret) {
			WRITE_ONCE(esoc->boot_pending, false);
			if (!esoc->dead) {
				stop_ret = sdx55_mdm_stop_locked(esoc, ESOC_HOOK_MDM_DOWN);
				if (stop_ret)
					dev_err(esoc->dev, "boot cleanup failed: %d\n", stop_ret);
			}
			break;
		}

		mutex_unlock(&esoc->lock);
		waited = wait_event_interruptible_timeout(esoc->wait,
				READ_ONCE(esoc->dead) || !READ_ONCE(esoc->boot_pending),
				SDX55_BOOT_TIMEOUT);
		mutex_lock(&esoc->lock);

		if (esoc->dead) {
			ret = -ENODEV;
			break;
		}
		WRITE_ONCE(esoc->boot_pending, false);
		ret = waited > 0 ? esoc->boot_result : (waited ?: -ETIMEDOUT);
		if (!ret)
			break;

		action = esoc->boot_fail_action;
		retryable = !waited || esoc->boot_may_retry;
		retry = remaining && retryable && (ret == -EAGAIN ||
			action == BOOT_FAIL_ACTION_RETRY ||
			action == BOOT_FAIL_ACTION_COLD_RESET ||
			action == BOOT_FAIL_ACTION_S3_RESET);
		if (!retry && retryable && action == BOOT_FAIL_ACTION_NOP)
			break;

		stop_ret = sdx55_mdm_stop_locked(esoc, ESOC_HOOK_MDM_DOWN);
		if (stop_ret) {
			dev_err(esoc->dev, "boot cleanup failed: %d\n", stop_ret);
			if (retryable)
				ret = stop_ret;
			break;
		}
		if (!retry)
			break;

		remaining--;
		if (action == BOOT_FAIL_ACTION_S3_RESET)
			msleep(1000);
	}
	mutex_unlock(&esoc->lock);

	return ret;
}
