// SPDX-License-Identifier: GPL-2.0-only
#include <linux/firmware/qcom/qcom_tzmem.h>
#include <linux/iosys-map.h>
#include <linux/of_reserved_mem.h>
#include "ion.h"

bool qcom_scm_is_available(void);
static struct qcom_tzmem_pool *qsee_pool;
int qcom_scm_munch_call(u32 id, u32 info, const u64 *args, u64 *out, bool no_retry);

int scm_call2(u32 id, struct scm_desc *d)
{
	return qcom_scm_munch_call(id, d->arginfo, d->args, d->ret, false);
}

int scm_call2_noretry(u32 id, struct scm_desc *d)
{
	return qcom_scm_munch_call(id, d->arginfo, d->args, d->ret, true);
}

int qtee_shmbridge_allocate_shm(size_t size, struct qtee_shm *shm)
{
	shm->vaddr = qcom_tzmem_alloc(qsee_pool, size, GFP_KERNEL);
	if (!shm->vaddr)
		return -ENOMEM;
	shm->paddr = qcom_tzmem_to_phys(shm->vaddr);
	shm->size = size;
	return 0;
}

void qtee_shmbridge_free_shm(struct qtee_shm *shm)
{
	if (shm->vaddr)
		qcom_tzmem_free(shm->vaddr);
	shm->vaddr = NULL;
}

/* Stock DT disables legacy MSM bus voting. */
#define msm_bus_scale_client_update_request(client, mode) (-EOPNOTSUPP)
#define msm_bus_scale_register_client(data) 0
#define msm_bus_scale_unregister_client(client) do {} while (0)
#define dmac_flush_range(a,b) dcache_clean_inval_poc((unsigned long)(a), (unsigned long)(b))

#ifdef CONFIG_COMPAT
static void __user *compat_alloc_user_space(size_t len)
{
	unsigned long sp = compat_user_stack_pointer();
	void __user *ptr;

	if (len > sp)
		return NULL;
	ptr = (void __user *)round_down(sp - len, 16);
	return access_ok(ptr, len) ? ptr : NULL;
}

static int copy_in_user(void __user *dst, const void __user *src, size_t len)
{
	u8 buf[128];

	if (len > sizeof(buf) || copy_from_user(buf, src, len))
		return -EFAULT;
	return copy_to_user(dst, buf, len) ? -EFAULT : 0;
}
#endif
