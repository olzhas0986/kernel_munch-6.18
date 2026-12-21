/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SDX55_SUBSYSTEM_RESTART_H
#define SDX55_SUBSYSTEM_RESTART_H

#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>

struct sdx55_esoc;

struct sdx55_ssr {
	struct cdev cdev;
	struct device dev;
	struct device bus_dev;
	struct mutex lock;
	struct work_struct restart_work;
	unsigned int users;
	bool online;
};

int sdx55_ssr_register(struct sdx55_esoc *esoc);
void sdx55_ssr_unregister(struct sdx55_esoc *esoc);

#endif
