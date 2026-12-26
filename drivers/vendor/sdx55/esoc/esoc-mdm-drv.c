// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2013-2019, The Linux Foundation. All rights reserved. */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>

#include "esoc.h"
#include "esoc-mdm.h"

#define SDX55_BOOT_TIMEOUT	(120 * HZ)
/* As msm-4.19: the time a crashed modem gets before the reset */
#define SDX55_STATUS_LOW_MS	3000
#define SDX55_CRASH_DELAY_MS	3000
#define SDX55_LINK_RETRIES	3

/* A modem that does not get to the end of its crash handling needs a reset. */
static void sdx55_mdm_wait_status_low(struct sdx55_esoc *esoc)
{
	int status;

	if (read_poll_timeout(gpiod_get_value_cansleep, status, status <= 0,
			      10 * USEC_PER_MSEC, SDX55_STATUS_LOW_MS * USEC_PER_MSEC,
			      false, esoc->mdm_status)) {
		dev_warn(esoc->dev, "the modem still reports to run, resetting it\n");
		sdx55_pon_reset(esoc->pon);
	}
}

/*
 * With @restart the only reset is the one of the start that follows. The modem
 * may not take its boot loader after two resets in a row.
 */
static int sdx55_mdm_stop_locked(struct sdx55_esoc *esoc, unsigned int flags,
				 bool restart)
{
	bool crash = flags & ESOC_HOOK_MDM_CRASH;
	int ret = 0;

	lockdep_assert_held(&esoc->lock);
	if (!esoc->powered)
		return 0;

	if (crash) {
		if (esoc->hook && esoc->hook->esoc_link_mdm_crash)
			esoc->hook->esoc_link_mdm_crash(esoc->hook->priv);
		sdx55_mdm_wait_status_low(esoc);
		if (esoc->req_engine &&
		    sdx55_esoc_queue_request(esoc, ESOC_REQ_CRASH_SHUTDOWN))
			dev_warn(esoc->dev, "could not queue modem shutdown request\n");
	}
	if (esoc->hook && esoc->hook->esoc_link_power_off)
		esoc->hook->esoc_link_power_off(esoc->hook->priv, flags);

	if (restart) {
		cancel_delayed_work(&esoc->status_check);
		esoc->status_high = false;
		esoc->powered = false;
	} else {
		ret = sdx55_esoc_command(esoc, ESOC_FORCE_PWR_OFF);
	}
	if (crash)
		return sdx55_esoc_command(esoc, ESOC_PREPARE_DEBUG) ?: ret;
	if (!restart && esoc->req_engine &&
	    sdx55_esoc_queue_request(esoc, ESOC_REQ_SHUTDOWN))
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
		ret = sdx55_mdm_stop_locked(esoc, flags, flags & ESOC_HOOK_MDM_CRASH);
	}
	mutex_unlock(&esoc->lock);

	/* The modem saves its state now. The start clears AP2MDM_ERRFATAL. */
	if (!ret && (flags & ESOC_HOOK_MDM_CRASH))
		msleep(SDX55_CRASH_DELAY_MS);
	return ret;
}

/*
 * The boot loader did not start over the link: once more, before the modem
 * helper gives up its wait for the device of the boot loader.
 */
static int sdx55_mdm_restart_link(struct sdx55_esoc *esoc, unsigned int flags)
{
	int ret;

	dev_warn(esoc->dev, "the modem did not take its boot loader, one more reset\n");
	WRITE_ONCE(esoc->link_failed, false);
	if (!esoc->hook)
		return -ENODEV;
	esoc->hook->esoc_link_power_off(esoc->hook->priv, ESOC_HOOK_MDM_CRASH);
	ret = sdx55_pon_reset(esoc->pon);
	if (ret)
		return ret;
	msleep(150);
	return esoc->hook->esoc_link_power_on(esoc->hook->priv, flags);
}

int sdx55_mdm_powerup(struct sdx55_esoc *esoc, unsigned int flags)
{
	enum esoc_boot_fail_action action;
	unsigned int remaining, link_retries = SDX55_LINK_RETRIES;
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
		WRITE_ONCE(esoc->link_failed, false);
		ret = sdx55_esoc_command(esoc, ESOC_PWR_ON);
		if (!ret && esoc->hook && esoc->hook->esoc_link_power_on)
			ret = esoc->hook->esoc_link_power_on(esoc->hook->priv, flags);
		if (ret) {
			WRITE_ONCE(esoc->boot_pending, false);
			if (!esoc->dead) {
				stop_ret = sdx55_mdm_stop_locked(esoc, ESOC_HOOK_MDM_DOWN,
								 false);
				if (stop_ret)
					dev_err(esoc->dev, "boot cleanup failed: %d\n", stop_ret);
			}
			break;
		}

wait_boot:
		mutex_unlock(&esoc->lock);
		waited = wait_event_interruptible_timeout(esoc->wait,
				READ_ONCE(esoc->dead) || !READ_ONCE(esoc->boot_pending) ||
				(link_retries && READ_ONCE(esoc->link_failed)),
				SDX55_BOOT_TIMEOUT);
		mutex_lock(&esoc->lock);

		if (esoc->dead) {
			ret = -ENODEV;
			break;
		}
		if (waited > 0 && esoc->boot_pending) {
			link_retries--;
			if (!sdx55_mdm_restart_link(esoc, flags))
				goto wait_boot;
			esoc->boot_result = -EIO;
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

		/* A cold reset is a reset before the one of the next start. */
		stop_ret = sdx55_mdm_stop_locked(esoc, ESOC_HOOK_MDM_DOWN,
				retry && action != BOOT_FAIL_ACTION_COLD_RESET &&
				action != BOOT_FAIL_ACTION_S3_RESET);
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
