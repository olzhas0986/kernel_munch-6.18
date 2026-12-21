/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SDX55_ESOC_MDM_DBG_H
#define SDX55_ESOC_MDM_DBG_H

#include <linux/errno.h>

/* Ramdump capture is unavailable in the modem control port. */
static inline int sdx55_mdm_debug_capture(void)
{
	return -EOPNOTSUPP;
}

#endif
