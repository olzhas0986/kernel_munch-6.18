/* SPDX-License-Identifier: ISC */
/*
 * Force-included into qcacld-3.0 / qca-wifi-host-cmn (LineageOS sm8250,
 * 5.2.022.12B, written for 4.19): kernel APIs renamed or removed by 6.18.
 */
#ifndef _QCACLD_COMPAT618_H
#define _QCACLD_COMPAT618_H

#include <linux/version.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/proc_fs.h>
#include <linux/netdevice.h>
#include <linux/rtc.h>
#include <linux/kthread.h>
#include <linux/pm_qos.h>

#define strlcpy(d, s, n)		strscpy(d, s, n)
#define del_timer(t)			timer_delete(t)
#define del_timer_sync(t)		timer_delete_sync(t)
#define destroy_timer_on_stack(t)	timer_destroy_on_stack(t)
#ifndef from_timer
#define from_timer(var, cb, field)	timer_container_of(var, cb, field)
#endif
#define PDE_DATA(inode)			pde_data(inode)
#define netif_rx_ni(skb)		netif_rx(skb)
#define rtc_time_to_tm(t, tm)		rtc_time64_to_tm(t, tm)
#define complete_and_exit(c, code)	kthread_complete_and_exit(c, code)
#define PM_QOS_CPU_DMA_LAT_DEFAULT_VALUE PM_QOS_DEFAULT_VALUE

#include <linux/dma-mapping.h>
#define pci_set_dma_mask(p, m)		dma_set_mask(&(p)->dev, m)
#define pci_set_consistent_dma_mask(p, m) dma_set_coherent_mask(&(p)->dev, m)

/* cpu_latency_qos has no notifiers since 5.7: runtime-PM QoS hook becomes a no-op */
#define PM_QOS_CPU_DMA_LATENCY		0
#define pm_qos_add_notifier(c, n)	({ (void)(n); 0; })
#define pm_qos_remove_notifier(c, n)	({ (void)(n); 0; })

/* 6.18 warns when an enabled NAPI is deleted; disable it first if needed */
static inline void qca618_napi_del(struct napi_struct *n)
{
	if (test_bit(NAPI_STATE_LISTED, &n->state) &&
	    !test_bit(NAPI_STATE_SCHED, &n->state))
		napi_disable(n);
	netif_napi_del(n);
}

#include <net/gro.h>
/* GRO_DROP is gone since 5.12; napi_gro_receive() never returns it */
#define GRO_DROP			((gro_result_t)0x7f)

/*
 * Since 5.4 GRO collects finished packets in a list and passes them on when it
 * has eight, or when the NAPI poll ends. The RX threads of this driver have no
 * poll: pass the packets on at once, as on 4.19.
 */
static inline gro_result_t qca618_napi_gro_receive(struct napi_struct *n,
						   struct sk_buff *skb)
{
	gro_result_t ret = napi_gro_receive(n, skb);

	gro_normal_list(&n->gro);
	return ret;
}
#define napi_gro_receive(n, skb)	qca618_napi_gro_receive(n, skb)
#define napi_gro_flush(n, old)		gro_flush_normal(&(n)->gro, old)

#endif
