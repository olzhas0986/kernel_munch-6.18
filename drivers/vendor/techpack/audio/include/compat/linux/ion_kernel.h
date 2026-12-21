/* munch 6.18: ion_alloc() on top of dma-buf heaps */
#ifndef _ION_KERNEL_H
#define _ION_KERNEL_H
#include <linux/dma-heap.h>
#include <linux/dma-buf.h>
#include <linux/err.h>
#include <linux/fcntl.h>

#define ION_HEAP(bit)			(1U << (bit))
#define ION_SYSTEM_HEAP_ID		25
#define ION_AUDIO_HEAP_ID		28
#define ION_ADSP_HEAP_ID		22
#define ION_SECURE_DISPLAY_HEAP_ID	10
#define ION_FLAG_CACHED			1
#define ION_FLAG_SECURE			(1U << 31)

static inline struct dma_buf *ion_alloc(size_t len, unsigned int heap_mask,
					unsigned int flags)
{
	struct dma_heap *heap;
	struct dma_buf *buf;
	const char *name = (heap_mask & ION_HEAP(ION_ADSP_HEAP_ID) ||
			    heap_mask & ION_HEAP(ION_AUDIO_HEAP_ID)) ? "adsp" :
			   (flags & ION_FLAG_CACHED) ? "system" : "system-uncached";

	heap = dma_heap_find(name);
	if (!heap)
		heap = dma_heap_find("system");
	if (!heap)
		return ERR_PTR(-ENODEV);
	buf = dma_heap_buffer_alloc(heap, len, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	return buf;
}
#endif
