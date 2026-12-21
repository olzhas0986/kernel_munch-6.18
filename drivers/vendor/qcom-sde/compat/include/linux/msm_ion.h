/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SPECTRA_MSM_ION_H
#define _SPECTRA_MSM_ION_H

#include <linux/bits.h>

#define ION_HEAP(bit)			BIT(bit)
#define ION_FLAG_CACHED			BIT(0)
#define ION_FLAG_CP_CAMERA		BIT(21)
#define ION_FLAG_CP_CDSP		BIT(23)
#define ION_FLAG_SECURE			BIT(31)
#define ION_CAMERA_HEAP_ID		20
#define ION_SECURE_DISPLAY_HEAP_ID	10
#define ION_SYSTEM_HEAP_ID		25
#define ION_FLAG_CP_PIXEL BIT(19)
#define ION_FLAG_CP_SEC_DISPLAY BIT(25)
#define ION_FLAG_CP_CAMERA_PREVIEW BIT(27)
#endif
