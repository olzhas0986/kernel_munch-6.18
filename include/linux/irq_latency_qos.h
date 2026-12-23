/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_IRQ_LATENCY_QOS_H
#define _LINUX_IRQ_LATENCY_QOS_H

#include <linux/cpu.h>
#include <linux/cpumask.h>
#include <linux/irq.h>
#include <linux/pm_qos.h>

/*
 * Idle latency limit for the CPU that takes an interrupt, what
 * PM_QOS_REQ_AFFINE_IRQ was in msm-4.19. cpu_latency_qos_*() would keep all
 * CPUs out of their deep idle states and wake them up at every change.
 *
 * The callers serialize the calls, which may sleep. The limit does not follow
 * the interrupt by itself, the CPU is looked up each time the limit gets set.
 */
struct irq_latency_qos {
	struct dev_pm_qos_request req;
};

static inline void irq_latency_qos_clear(struct irq_latency_qos *qos)
{
	if (dev_pm_qos_request_active(&qos->req))
		dev_pm_qos_remove_request(&qos->req);
}

static inline void irq_latency_qos_set(struct irq_latency_qos *qos, int irq,
				       s32 latency_us)
{
	const struct cpumask *mask = irq_get_effective_affinity_mask(irq);
	struct device *cpu = mask ? get_cpu_device(cpumask_first(mask)) : NULL;

	if (cpu && qos->req.dev == cpu) {
		dev_pm_qos_update_request(&qos->req, latency_us);
		return;
	}

	irq_latency_qos_clear(qos);
	if (cpu)
		dev_pm_qos_add_request(cpu, &qos->req, DEV_PM_QOS_RESUME_LATENCY,
				       latency_us);
}

#endif
