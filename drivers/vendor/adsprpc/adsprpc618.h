/* 4.19 -> 6.18 compat for downstream adsprpc */
#ifndef __ADSPRPC618_H
#define __ADSPRPC618_H
#include <linux/version.h>
#include <linux/pm_qos.h>
#include <linux/timer.h>
#include <linux/string.h>

#define strlcpy strscpy
#define PDE_DATA pde_data

/* pm_qos -> cpu_latency_qos */
#define PM_QOS_CPU_DMA_LATENCY 0
#undef PM_QOS_DEFAULT_VALUE
#define PM_QOS_DEFAULT_VALUE PM_QOS_CPU_LATENCY_DEFAULT_VALUE
#define pm_qos_add_request(req, cls, val) cpu_latency_qos_add_request(req, val)
#define pm_qos_update_request(req, val) cpu_latency_qos_update_request(req, val)
#define pm_qos_remove_request(req) cpu_latency_qos_remove_request(req)
#define pm_qos_request_active(req) cpu_latency_qos_request_active(req)
#include <linux/dma-mapping.h>
#define DMA_ATTR_SKIP_ZEROING 0
#define DMA_ATTR_EXEC_MAPPING 0
#define DMA_ATTR_DELAYED_UNMAP 0
#define DMA_ATTR_FORCE_NON_COHERENT 0
#define DMA_ATTR_FORCE_COHERENT 0
#define DMA_ATTR_IOMMU_USE_UPSTREAM_HINT 0
#endif
