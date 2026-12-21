/* SPDX-License-Identifier: GPL-2.0-only */
/* ION kernel allocations on top of the DMA-BUF system heaps. */
#ifndef _SPECTRA_ION_KERNEL_H
#define _SPECTRA_ION_KERNEL_H

#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/err.h>
#include <linux/fcntl.h>
#include <linux/msm_ion.h>

static inline struct dma_buf *ion_alloc(size_t len, unsigned int heap_id_mask,
					unsigned int flags)
{
	struct dma_heap *heap;
	struct dma_buf *buf;

	/* No secure heaps: content protection has to fail, not get plain memory. */
	if (flags & ION_FLAG_SECURE)
		return ERR_PTR(-EOPNOTSUPP);

	heap = dma_heap_find(flags & ION_FLAG_CACHED ? "system" : "system-uncached");
	if (!heap)
		return ERR_PTR(-ENODEV);
	buf = dma_heap_buffer_alloc(heap, len, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	return buf;
}
#endif
