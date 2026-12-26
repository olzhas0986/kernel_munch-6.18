/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2013-2015, 2017-2018, The Linux Foundation. All rights reserved. */
#ifndef SDX55_ESOC_H
#define SDX55_ESOC_H

#include <linux/kfifo.h>
#include <linux/kref.h>
#include <linux/mutex.h>
#include <linux/wait.h>

#include "../ssr/subsystem_restart.h"
#include "esoc_client.h"

struct gpio_desc;
struct spmi_device;

struct sdx55_esoc {
	struct device *dev;
	struct kref ref;
	/* Serialize command, event and client hook state. */
	struct mutex lock;
	wait_queue_head_t wait;
	struct device clink;
	struct cdev cdev;
	struct device chrdev;
	struct sdx55_ssr ssr;
	struct spmi_device *pon;
	struct gpio_desc *ap_status;
	struct gpio_desc *ap_errfatal;
	struct gpio_desc *mdm_status;
	struct gpio_desc *mdm_errfatal;
	struct sdx55_esoc_client_hook *hook;
	const char *link_info;
	struct file *req_engine;
	DECLARE_KFIFO(requests, u32, 8);
	DECLARE_KFIFO(events, u32, 4);
	struct delayed_work status_check;
	bool dead;
	bool powered;
	bool status_high;
	bool boot_pending;
	bool boot_may_retry;
	bool link_failed;
	int boot_result;
	enum esoc_boot_fail_action boot_fail_action;
	unsigned int boot_retries;
};

void sdx55_esoc_put(struct sdx55_esoc *esoc);
void sdx55_esoc_disconnect(struct sdx55_esoc *esoc);
int sdx55_esoc_publish(struct sdx55_esoc *esoc);
void sdx55_esoc_unpublish(struct sdx55_esoc *esoc);
int sdx55_esoc_add_clink(struct sdx55_esoc *esoc);
void sdx55_esoc_del_clink(struct sdx55_esoc *esoc);
int sdx55_esoc_register_dev(struct sdx55_esoc *esoc);
void sdx55_esoc_unregister_dev(struct sdx55_esoc *esoc);
int sdx55_esoc_queue_request(struct sdx55_esoc *esoc, enum esoc_req request);
int sdx55_esoc_command(struct sdx55_esoc *esoc, enum esoc_cmd command);
int sdx55_esoc_notify(struct sdx55_esoc *esoc, enum esoc_notify notify);
int sdx55_mdm_powerup(struct sdx55_esoc *esoc, unsigned int flags);
int sdx55_mdm_shutdown(struct sdx55_esoc *esoc, unsigned int flags);

#endif
