/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SDX55_SUBSYSTEM_NOTIF_H
#define SDX55_SUBSYSTEM_NOTIF_H

#include "../esoc/esoc_ctrl.h"

struct sdx55_esoc;

void sdx55_ssr_event(struct sdx55_esoc *esoc, enum esoc_evt event);

#endif
