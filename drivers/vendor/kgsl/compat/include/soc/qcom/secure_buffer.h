/* SPDX-License-Identifier: GPL-2.0-only */
/* Content protection (secure memory) is not offered: the hypervisor calls fail. */
#ifndef _KGSL_SECURE_BUFFER_H
#define _KGSL_SECURE_BUFFER_H
#include <linux/errno.h>
#include <linux/types.h>

#define PERM_READ		0x4
#define PERM_WRITE		0x2
#define PERM_EXEC		0x1
#define VMID_HLOS		0x3
#define VMID_CP_TOUCH		0x8
#define VMID_CP_BITSTREAM	0x9
#define VMID_CP_PIXEL		0xA
#define VMID_CP_NON_PIXEL	0xB
#define VMID_CP_CAMERA		0xD
#define VMID_CP_SEC_DISPLAY	0x11

struct sg_table;
static inline int hyp_assign_table(struct sg_table *table, u32 *source_vm_list,
				   int source_nelems, int *dest_vmids,
				   int *dest_perms, int dest_nelems)
{
	return -EOPNOTSUPP;
}
static inline int hyp_assign_phys(phys_addr_t addr, u64 size, u32 *source_vm_list,
				  int source_nelems, int *dest_vmids,
				  int *dest_perms, int dest_nelems)
{
	return -EOPNOTSUPP;
}
#endif
