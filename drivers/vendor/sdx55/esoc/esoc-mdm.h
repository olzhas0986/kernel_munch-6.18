/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2013-2015, 2017-2018, The Linux Foundation. All rights reserved. */
#ifndef SDX55_ESOC_MDM_H
#define SDX55_ESOC_MDM_H

#include "esoc.h"

int sdx55_pon_reset(struct spmi_device *pon);
int sdx55_mdm_first_power_on(struct sdx55_esoc *esoc, bool reset);
int sdx55_mdm_power_down(struct sdx55_esoc *esoc);

#endif
