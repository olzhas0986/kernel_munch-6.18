/* SPDX-License-Identifier: GPL-2.0-only */
/* The msm-4.19 additions to drivers/leds/leds.h */
#ifndef _VENDOR_LEDS_H
#define _VENDOR_LEDS_H

#include <linux/leds.h>
#include <linux/leds-qpnp-flash.h>
#include <linux/slab.h>
#include <linux/string.h>

/* The LED that names this trigger as its default one */
static inline struct led_classdev *trigger_to_lcdev(struct led_trigger *trig)
{
	struct led_classdev *led_cdev, *found = NULL;

	rcu_read_lock();
	list_for_each_entry_rcu(led_cdev, &trig->led_cdevs, trig_list) {
		if (led_cdev->default_trigger &&
		    !strcmp(led_cdev->default_trigger, trig->name)) {
			found = led_cdev;
			break;
		}
	}
	rcu_read_unlock();
	return found;
}

#endif
