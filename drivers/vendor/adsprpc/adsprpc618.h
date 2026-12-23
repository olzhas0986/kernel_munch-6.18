/* 4.19 -> 6.18 compat for downstream adsprpc */
#ifndef __ADSPRPC618_H
#define __ADSPRPC618_H
#include <linux/version.h>
#include <linux/pm_qos.h>
#include <linux/timer.h>
#include <linux/string.h>

#define strlcpy strscpy
#define PDE_DATA pde_data

#undef PM_QOS_DEFAULT_VALUE
#define PM_QOS_DEFAULT_VALUE PM_QOS_CPU_LATENCY_DEFAULT_VALUE
#include <linux/dma-mapping.h>
#define DMA_ATTR_SKIP_ZEROING 0
#define DMA_ATTR_EXEC_MAPPING 0
#define DMA_ATTR_DELAYED_UNMAP 0
#define DMA_ATTR_FORCE_NON_COHERENT 0
#define DMA_ATTR_FORCE_COHERENT 0
#define DMA_ATTR_IOMMU_USE_UPSTREAM_HINT 0
#endif
