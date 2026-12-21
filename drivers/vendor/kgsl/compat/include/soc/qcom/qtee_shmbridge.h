/* SPDX-License-Identifier: GPL-2.0-only */
/* No QTEE shared memory bridge: callers fall back to their own buffers. */
#ifndef _KGSL_QTEE_SHMBRIDGE_H
#define _KGSL_QTEE_SHMBRIDGE_H
#include <linux/errno.h>
#include <linux/types.h>
struct qtee_shm {
	phys_addr_t paddr;
	void *vaddr;
	size_t size;
};
static inline bool qtee_shmbridge_is_enabled(void) { return false; }
static inline int qtee_shmbridge_allocate_shm(size_t size, struct qtee_shm *shm) { return -EOPNOTSUPP; }
static inline void qtee_shmbridge_free_shm(struct qtee_shm *shm) { }
#endif
