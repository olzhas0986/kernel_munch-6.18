// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2018-2019, The Linux Foundation. All rights reserved.
 */

#include <linux/dma-buf.h>
#include <linux/dma-map-ops.h>
#include <linux/dma-direction.h>
#include <linux/iommu.h>
#include <linux/msm_ion.h>
#include <linux/ion_kernel.h>
#include <linux/slab.h>
#include <linux/types.h>
#include "msm_cvp_core.h"
#include "msm_cvp_debug.h"
#include "msm_cvp_resources.h"


/*
 * msm-4.19 maps these buffers with DMA_ATTR_DELAYED_UNMAP: the device address
 * stays valid until the buffer is freed. The driver depends on that. A frame
 * takes no reference to a buffer that an earlier frame has mapped, so the
 * earlier frame unmaps it when it is done, while the firmware still reads it
 * for the later one.
 *
 * Keep the mappings, and remove one when nobody else holds its buffer.
 */
struct cvp_mapping {
	struct list_head list;
	struct cvp_dma_mapping_info info;
	unsigned int users;
};

static LIST_HEAD(cvp_mappings);
static DEFINE_MUTEX(cvp_mappings_lock);

static struct cvp_mapping *cvp_find_mapping(struct dma_buf *dbuf,
					    struct device *dev)
{
	struct cvp_mapping *map;

	list_for_each_entry(map, &cvp_mappings, list) {
		if (map->info.buf == dbuf && map->info.dev == dev)
			return map;
	}
	return NULL;
}

static void cvp_free_mappings(bool all)
{
	struct cvp_mapping *map, *tmp;

	list_for_each_entry_safe(map, tmp, &cvp_mappings, list) {
		struct cvp_dma_mapping_info *info = &map->info;

		/* One of the references to the buffer belongs to the mapping */
		if (map->users || (!all && file_count(info->buf->file) > 1))
			continue;

		list_del(&map->list);
		/* The CPU may have written to the buffer since the last frame */
		info->attach->dma_map_attrs |= DMA_ATTR_SKIP_CPU_SYNC;
		dma_buf_unmap_attachment_unlocked(info->attach, info->table,
						  DMA_BIDIRECTIONAL);
		dma_buf_detach(info->buf, info->attach);
		dma_buf_put(info->buf);
		kfree(map);
	}
}

/* Call it when there is no session that could use the buffers */
void msm_cvp_smem_free_mappings(void)
{
	mutex_lock(&cvp_mappings_lock);
	cvp_free_mappings(true);
	mutex_unlock(&cvp_mappings_lock);
}

static int msm_dma_get_device_address(struct dma_buf *dbuf, u32 align,
	dma_addr_t *iova, u32 *buffer_size, u32 flags, unsigned long ion_flags,
	u32 session_type, struct msm_cvp_platform_resources *res,
	struct cvp_dma_mapping_info *mapping_info)
{
	int rc = 0;
	struct dma_buf_attachment *attach;
	struct sg_table *table = NULL;
	struct context_bank_info *cb = NULL;
	struct cvp_mapping *map;

	if (!dbuf || !iova || !buffer_size || !mapping_info) {
		dprintk(CVP_ERR, "Invalid params: %pK, %pK, %pK, %pK\n",
			dbuf, iova, buffer_size, mapping_info);
		return -EINVAL;
	}

	if (flags & SMEM_SECURE)
		return -EOPNOTSUPP;
	if (!is_iommu_present(res))
		return -ENODEV;

	{
		cb = msm_cvp_smem_get_context_bank(
				session_type, (flags & SMEM_SECURE),
				res, ion_flags);
		if (!cb) {
			dprintk(CVP_ERR,
				"%s: Failed to get context bank device\n",
				 __func__);
			rc = -EIO;
			goto mem_map_failed;
		}

		/* Check if the dmabuf size matches expected size */
		if (dbuf->size < *buffer_size) {
			rc = -EINVAL;
			dprintk(CVP_ERR,
				"Size mismatch: Dmabuf size: %zu Expected Size: %u",
				dbuf->size, *buffer_size);
			msm_cvp_res_handle_fatal_hw_error(res,
					true);
			goto mem_buf_size_mismatch;
		}

		mutex_lock(&cvp_mappings_lock);
		cvp_free_mappings(false);
		map = cvp_find_mapping(dbuf, cb->dev);
		if (map) {
			table = map->info.table;
			if (flags & SMEM_CACHED)
				dma_sync_sgtable_for_device(cb->dev, table,
							    DMA_BIDIRECTIONAL);
			map->users++;
			*mapping_info = map->info;
			*iova = table->sgl->dma_address;
			*buffer_size = table->sgl->dma_length;
			mutex_unlock(&cvp_mappings_lock);
			return 0;
		}

		map = kzalloc(sizeof(*map), GFP_KERNEL);
		if (!map) {
			rc = -ENOMEM;
			goto mem_buf_attach_failed;
		}

		/* Prepare a dma buf for dma on the given device */
		attach = dma_buf_attach(dbuf, cb->dev);
		if (IS_ERR_OR_NULL(attach)) {
			rc = PTR_ERR(attach) ?: -ENOMEM;
			dprintk(CVP_ERR, "Failed to attach dmabuf\n");
			goto mem_buf_attach_failed;
		}

		/*
		 * Get the scatterlist for the given attachment
		 * Mapping of sg is taken care by map attachment
		 */
		table = dma_buf_map_attachment_unlocked(attach, DMA_BIDIRECTIONAL);
		if (IS_ERR_OR_NULL(table)) {
			rc = PTR_ERR(table) ?: -ENOMEM;
			dprintk(CVP_ERR, "Failed to map table\n");
			goto mem_map_table_failed;
		}

		/* debug trace's need to be updated later */
		trace_msm_cvp_smem_buffer_iommu_op_start("MAP", 0, 0,
			align, *iova, *buffer_size);

		if (table->nents == 1 && table->sgl &&
		    sg_dma_len(table->sgl) >= dbuf->size) {
			*iova = table->sgl->dma_address;
			*buffer_size = table->sgl->dma_length;
		} else {
			dprintk(CVP_ERR, "CVP needs a contiguous DMA mapping\n");
			rc = -ENOMEM;
			goto mem_map_sg_failed;
		}

		mapping_info->dev = cb->dev;
		mapping_info->domain = cb->domain;
		mapping_info->table = table;
		mapping_info->attach = attach;
		mapping_info->buf = dbuf;
		mapping_info->cb_info = (void *)cb;

		get_dma_buf(dbuf);
		map->info = *mapping_info;
		map->users = 1;
		list_add(&map->list, &cvp_mappings);
		mutex_unlock(&cvp_mappings_lock);

		trace_msm_cvp_smem_buffer_iommu_op_end("MAP", 0, 0,
			align, *iova, *buffer_size);
	}

	return 0;
mem_map_sg_failed:
	dma_buf_unmap_attachment_unlocked(attach, table, DMA_BIDIRECTIONAL);
mem_map_table_failed:
	dma_buf_detach(dbuf, attach);
mem_buf_attach_failed:
	kfree(map);
	mutex_unlock(&cvp_mappings_lock);
mem_buf_size_mismatch:
mem_map_failed:
	return rc;
}

static int msm_dma_put_device_address(u32 flags,
	struct cvp_dma_mapping_info *mapping_info)
{
	struct cvp_mapping *map;
	int rc = 0;

	if (!mapping_info) {
		dprintk(CVP_WARN, "Invalid mapping_info\n");
		return -EINVAL;
	}

	if (!mapping_info->dev || !mapping_info->table ||
		!mapping_info->buf || !mapping_info->attach ||
		!mapping_info->cb_info) {
		dprintk(CVP_WARN, "Invalid params\n");
		return -EINVAL;
	}

	trace_msm_cvp_smem_buffer_iommu_op_start("UNMAP", 0, 0, 0, 0, 0);
	mutex_lock(&cvp_mappings_lock);
	map = cvp_find_mapping(mapping_info->buf, mapping_info->dev);
	if (!WARN_ON(!map || !map->users)) {
		if (flags & SMEM_CACHED)
			dma_sync_sgtable_for_cpu(mapping_info->dev,
						 mapping_info->table,
						 DMA_BIDIRECTIONAL);
		map->users--;
	}
	mutex_unlock(&cvp_mappings_lock);
	trace_msm_cvp_smem_buffer_iommu_op_end("UNMAP", 0, 0, 0, 0, 0);

	mapping_info->dev = NULL;
	mapping_info->domain = NULL;
	mapping_info->table = NULL;
	mapping_info->attach = NULL;
	mapping_info->buf = NULL;
	mapping_info->cb_info = NULL;


	return rc;
}

struct dma_buf *msm_cvp_smem_get_dma_buf(int fd)
{
	struct dma_buf *dma_buf;

	dma_buf = dma_buf_get(fd);
	if (IS_ERR_OR_NULL(dma_buf)) {
		dprintk(CVP_ERR, "Failed to get dma_buf for %d, error %ld\n",
				fd, PTR_ERR(dma_buf));
		dma_buf = NULL;
	}

	return dma_buf;
}

void msm_cvp_smem_put_dma_buf(void *dma_buf)
{
	if (!dma_buf) {
		dprintk(CVP_ERR, "%s: NULL dma_buf\n", __func__);
		return;
	}

	dma_buf_put((struct dma_buf *)dma_buf);
}

int msm_cvp_smem_map_dma_buf(struct msm_cvp_inst *inst,
				struct msm_cvp_smem *smem)
{
	int rc = 0;

	dma_addr_t iova = 0;
	u32 temp = 0;
	u32 buffer_size = 0;
	u32 align = SZ_4K;
	struct dma_buf *dbuf;
	unsigned long ion_flags = 0;

	if (!inst || !smem) {
		dprintk(CVP_ERR, "%s: Invalid params: %pK %pK\n",
				__func__, inst, smem);
		return -EINVAL;
	}

	if (smem->refcount) {
		smem->refcount++;
		return rc;
	}

	if (smem->fd >= 0) {
		dbuf = msm_cvp_smem_get_dma_buf(smem->fd);
		if (!dbuf) {
			rc = -EINVAL;
			dprintk(CVP_ERR, "%s: Invalid fd=%d", __func__,
				smem->fd);
			return rc;
		}
		smem->dma_buf = dbuf;
	} else {
		dbuf = smem->dma_buf;
		get_dma_buf(dbuf);
	}

	rc = dma_buf_get_flags(dbuf, &ion_flags);
	if (rc) {
		dprintk(CVP_ERR, "Failed to get dma buf flags: %d\n", rc);
		goto exit;
	}
	if (ion_flags & ION_FLAG_CACHED)
		smem->flags |= SMEM_CACHED;

	if (ion_flags & ION_FLAG_SECURE)
		smem->flags |= SMEM_SECURE;

	buffer_size = smem->size;
	if (smem->offset >= dbuf->size ||
		buffer_size > dbuf->size - smem->offset) {
		dprintk(CVP_WARN, "%s: invalid offset %d or size %d\n",
			__func__, smem->offset, buffer_size);
		rc = -EINVAL;
		goto exit;
	}

	/* Ignore the buffer_type from user space. Only use ion flags */
	rc = msm_dma_get_device_address(dbuf, align, &iova, &buffer_size,
			smem->flags, ion_flags, inst->session_type,
			&(inst->core->resources), &smem->mapping_info);
	if (rc) {
		dprintk(CVP_ERR, "Failed to get device address: %d\n", rc);
		goto exit;
	}
	temp = (u32)iova;
	if ((dma_addr_t)temp != iova) {
		dprintk(CVP_ERR, "iova(%pa) truncated to %#x", &iova, temp);
		rc = -EINVAL;
		goto exit;
	}

	smem->device_addr = (u32)iova;
	smem->refcount++;

	return rc;
exit:
	dma_buf_put(dbuf);
	smem->device_addr = 0x0;
	smem->dma_buf = NULL;
	return rc;
}

int msm_cvp_smem_unmap_dma_buf(struct msm_cvp_inst *inst,
				struct msm_cvp_smem *smem)
{
	int rc = 0;

	if (!inst || !smem) {
		dprintk(CVP_ERR, "%s: Invalid params: %pK %pK\n",
				__func__, inst, smem);
		rc = -EINVAL;
		goto exit;
	}

	if (smem->refcount) {
		smem->refcount--;
	} else {
		dprintk(CVP_WARN,
			"unmap called while refcount is zero already\n");
		return -EINVAL;
	}

	if (smem->refcount)
		goto exit;

	rc = msm_dma_put_device_address(smem->flags, &smem->mapping_info);
	if (rc) {
		dprintk(CVP_ERR, "Failed to put device address: %d\n", rc);
		goto exit;
	}

	msm_cvp_smem_put_dma_buf(smem->dma_buf);

	smem->device_addr = 0x0;
	smem->dma_buf = NULL;

exit:
	return rc;
}

/* Kona secure ION used CP_NON_PIXEL for the firmware's private ARP. */
#define CVP_VMID_HLOS 3
#define CVP_VMID_CP_NON_PIXEL 11

static int cvp_arp_assign(struct page *pages, size_t size, bool secure)
{
	struct qcom_scm_vmperm dest = {
		.vmid = secure ? CVP_VMID_CP_NON_PIXEL : CVP_VMID_HLOS,
		.perm = secure ? QCOM_SCM_PERM_RW : QCOM_SCM_PERM_RWX,
	};
	u64 owners = BIT_ULL(secure ? CVP_VMID_HLOS : CVP_VMID_CP_NON_PIXEL);

	return qcom_scm_assign_mem(page_to_phys(pages), size, &owners, &dest, 1);
}

static int cvp_alloc_arp(struct msm_cvp_platform_resources *res,
			 u32 session_type, size_t size, struct msm_cvp_smem *mem)
{
	struct context_bank_info *cb;
	struct page *pages;
	dma_addr_t addr;
	int rc;

	cb = msm_cvp_smem_get_context_bank(session_type, true, res,
					  ION_FLAG_CP_NON_PIXEL);
	if (!cb || !cb->domain)
		return -ENODEV;

	pages = dma_alloc_contiguous(cb->dev, size, GFP_KERNEL);
	if (!pages)
		pages = alloc_pages(GFP_KERNEL | __GFP_NOWARN, get_order(size));
	if (!pages)
		return -ENOMEM;

	/* Flush the zeroed pages before relinquishing CPU ownership. */
	memset(page_address(pages), 0, size);
	addr = dma_map_page(cb->dev, pages, 0, size, DMA_BIDIRECTIONAL);
	if (dma_mapping_error(cb->dev, addr)) {
		rc = -EIO;
		goto free_pages;
	}
	if (addr < cb->addr_range.start ||
	    addr + size > (u64)cb->addr_range.start + cb->addr_range.size) {
		dev_err(cb->dev, "ARP IOVA outside CB window: %pad\n", &addr);
		rc = -ERANGE;
		goto unmap;
	}

	rc = cvp_arp_assign(pages, size, true);
	if (rc) {
		dev_err(cb->dev, "ARP assignment to CP_NON_PIXEL failed: %d\n", rc);
		goto unmap;
	}

	mem->arp_pages = pages;
	mem->mapping_info.dev = cb->dev;
	mem->device_addr = addr;
	mem->size = size;
	mem->flags = SMEM_UNCACHED | SMEM_SECURE | SMEM_NON_PIXEL;
	mem->buffer_type = ION_FLAG_SECURE | ION_FLAG_CP_NON_PIXEL;
	return 0;

unmap:
	dma_unmap_page(cb->dev, addr, size, DMA_BIDIRECTIONAL);
free_pages:
	dma_free_contiguous(cb->dev, pages, size);
	return rc;
}

static int cvp_free_arp(struct msm_cvp_smem *mem)
{
	struct device *dev = mem->mapping_info.dev;
	int rc;

	/* Remove the device mapping without touching CP-owned data. */
	dma_unmap_page_attrs(dev, mem->device_addr, mem->size, DMA_BIDIRECTIONAL,
			     DMA_ATTR_SKIP_CPU_SYNC);
	rc = cvp_arp_assign(mem->arp_pages, mem->size, false);
	if (rc) {
		dev_err(dev, "ARP reclaim failed (%d), withholding pages from allocator\n", rc);
		return rc;
	}

	memzero_explicit(page_address(mem->arp_pages), mem->size);
	dma_free_contiguous(dev, mem->arp_pages, mem->size);
	mem->arp_pages = NULL;
	mem->device_addr = 0;
	return 0;
}

static int alloc_dma_mem(size_t size, u32 align, u32 flags, int map_kernel,
	struct msm_cvp_platform_resources *res, u32 session_type,
	struct msm_cvp_smem *mem)
{
	dma_addr_t iova = 0;
	u32 buffer_size = 0;
	struct dma_heap *heap;
	const char *heap_name;
	unsigned long heap_mask;
	int rc = 0;
	int ion_flags = 0;
	struct dma_buf *dbuf = NULL;

	if (!res) {
		dprintk(CVP_ERR, "%s: NULL res\n", __func__);
		return -EINVAL;
	}

	align = ALIGN(align, SZ_4K);
	size = ALIGN(size, SZ_4K);

	if (flags & SMEM_SECURE) {
		if (map_kernel || flags != (SMEM_UNCACHED | SMEM_SECURE | SMEM_NON_PIXEL) ||
		    size != SZ_1M)
			return -EOPNOTSUPP;
		return cvp_alloc_arp(res, session_type, size, mem);
	}
	if ((flags & SMEM_ADSP) || !is_iommu_present(res)) {
		heap_name = "adsp";
		heap_mask = BIT(22);
	} else {
		heap_name = flags & SMEM_CACHED ? "system" : "system-uncached";
		heap_mask = ION_HEAP(ION_SYSTEM_HEAP_ID);
	}
	heap = dma_heap_find(heap_name);
	if (!heap)
		return -ENODEV;

	if (flags & SMEM_CACHED)
		ion_flags |= ION_FLAG_CACHED;

	if (flags & SMEM_NON_PIXEL)
		ion_flags |= ION_FLAG_CP_NON_PIXEL;

	trace_msm_cvp_smem_buffer_dma_op_start("ALLOC", (u32)ion_flags,
		heap_mask, size, align, flags, map_kernel);
	dbuf = dma_heap_buffer_alloc(heap, size, O_RDWR | O_CLOEXEC, 0);
	dma_heap_put(heap);
	if (IS_ERR_OR_NULL(dbuf)) {
		dprintk(CVP_ERR,
		"Failed to allocate shared memory = %zx bytes, %lx, %x\n",
		size, heap_mask, ion_flags);
		rc = -ENOMEM;
		goto fail_shared_mem_alloc;
	}
	trace_msm_cvp_smem_buffer_dma_op_end("ALLOC", (u32)ion_flags,
		heap_mask, size, align, flags, map_kernel);

	mem->flags = flags;
	mem->buffer_type = ion_flags;
	mem->offset = 0;
	mem->size = size;
	mem->dma_buf = dbuf;
	mem->kvaddr = NULL;

	rc = msm_dma_get_device_address(dbuf, align, &iova, &buffer_size, flags,
			ion_flags, session_type, res, &mem->mapping_info);
	if (rc) {
		dprintk(CVP_ERR, "Failed to get device address: %d\n",
			rc);
		goto fail_device_address;
	}
	mem->device_addr = (u32)iova;
	if ((dma_addr_t)mem->device_addr != iova) {
		dprintk(CVP_ERR, "iova(%pa) truncated to %#x",
			&iova, mem->device_addr);
		rc = -ERANGE;
		goto err_unmap;
	}

	if (map_kernel) {
		struct iosys_map map;

		rc = dma_buf_begin_cpu_access(dbuf, DMA_BIDIRECTIONAL);
		if (rc)
			goto err_unmap;
		rc = dma_buf_vmap_unlocked(dbuf, &map);
		if (rc)
			goto fail_map;
		if (map.is_iomem) {
			dma_buf_vunmap_unlocked(dbuf, &map);
			rc = -EOPNOTSUPP;
			goto fail_map;
		}
		mem->kvaddr = map.vaddr;
	}

	dprintk(CVP_DBG,
		"%s: dma_buf = %pK, device_addr = %x, size = %d, kvaddr = %pK, buffer_type = %#x, flags = %#x\n",
		__func__, mem->dma_buf, mem->device_addr, mem->size,
		mem->kvaddr, mem->buffer_type, mem->flags);
	return rc;

fail_map:
	if (map_kernel)
		dma_buf_end_cpu_access(dbuf, DMA_BIDIRECTIONAL);
err_unmap:
	msm_dma_put_device_address(mem->flags, &mem->mapping_info);
fail_device_address:
	dma_buf_put(dbuf);
fail_shared_mem_alloc:
	return rc;
}

static int free_dma_mem(struct msm_cvp_smem *mem)
{
	if (mem->arp_pages)
		return cvp_free_arp(mem);

	dprintk(CVP_DBG,
		"%s: dma_buf = %pK, device_addr = %x, size = %d, kvaddr = %pK, buffer_type = %#x\n",
		__func__, mem->dma_buf, mem->device_addr, mem->size,
		mem->kvaddr, mem->buffer_type);

	if (mem->device_addr) {
		msm_dma_put_device_address(mem->flags, &mem->mapping_info);
		mem->device_addr = 0x0;
	}

	if (mem->kvaddr) {
		struct iosys_map map = IOSYS_MAP_INIT_VADDR(mem->kvaddr);

		dma_buf_vunmap_unlocked(mem->dma_buf, &map);
		mem->kvaddr = NULL;
		dma_buf_end_cpu_access(mem->dma_buf, DMA_BIDIRECTIONAL);
	}

	if (mem->dma_buf) {
		trace_msm_cvp_smem_buffer_dma_op_start("FREE",
				(u32)mem->buffer_type, -1, mem->size, -1,
				mem->flags, -1);
		dma_buf_put(mem->dma_buf);
		mem->dma_buf = NULL;
		trace_msm_cvp_smem_buffer_dma_op_end(
			"FREE", (u32)mem->buffer_type,
			-1, mem->size, -1, mem->flags, -1);
	}

	return 0;
}

int msm_cvp_smem_alloc(size_t size, u32 align, u32 flags, int map_kernel,
	void *res, u32 session_type, struct msm_cvp_smem *smem)
{
	int rc = 0;

	if (!smem || !size) {
		dprintk(CVP_ERR, "%s: NULL smem or %d size\n",
			__func__, (u32)size);
		return -EINVAL;
	}

	rc = alloc_dma_mem(size, align, flags, map_kernel,
				(struct msm_cvp_platform_resources *)res,
				session_type, smem);

	return rc;
}

int msm_cvp_smem_free(struct msm_cvp_smem *smem)
{
	int rc = 0;

	if (!smem) {
		dprintk(CVP_ERR, "NULL smem passed\n");
		return -EINVAL;
	}
	rc = free_dma_mem(smem);

	return rc;
};

int msm_cvp_smem_cache_operations(struct dma_buf *dbuf,
	enum smem_cache_ops cache_op, unsigned long offset, unsigned long size)
{
	int rc = 0;
	enum dma_data_direction begin = DMA_BIDIRECTIONAL, end = DMA_BIDIRECTIONAL;
	unsigned long flags = 0;

	if (!dbuf) {
		dprintk(CVP_ERR, "%s: Invalid params\n", __func__);
		return -EINVAL;
	}

	/* Return if buffer doesn't support caching */
	rc = dma_buf_get_flags(dbuf, &flags);
	if (rc) {
		dprintk(CVP_ERR, "%s: dma_buf_get_flags failed, err %d\n",
			__func__, rc);
		return rc;
	} else if (!(flags & ION_FLAG_CACHED)) {
		return rc;
	}

	if (offset > dbuf->size || size > dbuf->size - offset)
		return -EINVAL;

	switch (cache_op) {
	case SMEM_CACHE_CLEAN:
	case SMEM_CACHE_CLEAN_INVALIDATE:
		break;
	case SMEM_CACHE_INVALIDATE:
		begin = DMA_TO_DEVICE;
		end = DMA_FROM_DEVICE;
		break;
	default:
		return -EINVAL;
	}

	/* System heaps implement whole-buffer sync only. The partial
	 * dma-buf helpers silently skip sync if the callbacks are absent.
	 */
	if (dbuf->ops->begin_cpu_access_partial &&
	    dbuf->ops->end_cpu_access_partial) {
		rc = dma_buf_begin_cpu_access_partial(dbuf, begin, offset, size);
		if (!rc)
			rc = dma_buf_end_cpu_access_partial(dbuf, end, offset, size);
	} else {
		rc = dma_buf_begin_cpu_access(dbuf, begin);
		if (!rc)
			rc = dma_buf_end_cpu_access(dbuf, end);
	}
	if (rc)
		pr_warn_ratelimited("msm_cvp: cache op %d failed: %d\n", cache_op, rc);

	return rc;
}

struct context_bank_info *msm_cvp_smem_get_context_bank(u32 session_type,
	bool is_secure, struct msm_cvp_platform_resources *res,
	unsigned long ion_flags)
{
	struct context_bank_info *cb = NULL, *match = NULL;
	char *search_str;
	char *non_secure_cb = "cvp_hlos";
	char *secure_nonpixel_cb = "cvp_sec_nonpixel";
	char *secure_pixel_cb = "cvp_sec_pixel";

	if (ion_flags & ION_FLAG_CP_PIXEL)
		search_str = secure_pixel_cb;
	else if (ion_flags & ION_FLAG_CP_NON_PIXEL)
		search_str = secure_nonpixel_cb;
	else
		search_str = non_secure_cb;

	list_for_each_entry(cb, &res->context_banks, list) {
		if (cb->is_secure == is_secure &&
			!strcmp(search_str, cb->name)) {
			match = cb;
			break;
		}
	}

	if (!match)
		dprintk(CVP_ERR,
			"%s: cb not found for buffer_type %lx, is_secure %d\n",
			__func__, ion_flags, is_secure);

	return match;
}
