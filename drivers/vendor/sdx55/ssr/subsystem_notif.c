// SPDX-License-Identifier: GPL-2.0-only
#include "../esoc/esoc.h"
#include "subsystem_notif.h"

void sdx55_ssr_event(struct sdx55_esoc *esoc, enum esoc_evt event)
{
	int result = 0;

	lockdep_assert_held(&esoc->lock);

	switch (event) {
	case ESOC_REQ_ENG_OFF:
		result = -ENOTCONN;
		break;
	case ESOC_INVALID_STATE:
		result = -EIO;
		break;
	case ESOC_RETRY_PON_EVT:
		result = -EAGAIN;
		break;
	case ESOC_ERR_FATAL:
	case ESOC_UNEXPECTED_RESET:
		result = -EIO;
		if (!esoc->boot_pending)
			schedule_work(&esoc->ssr.restart_work);
		break;
	default:
		break;
	}

	if (esoc->boot_pending && (result || event == ESOC_RUN_STATE)) {
		esoc->boot_may_retry = result == -EAGAIN || result == -EIO;
		WRITE_ONCE(esoc->boot_result, result);
		WRITE_ONCE(esoc->boot_pending, false);
	}

	if (esoc->req_engine && !kfifo_put(&esoc->events, event))
		dev_dbg(esoc->dev, "ESOC event queue full, dropped event %u\n", event);

	wake_up_all(&esoc->wait);
}
