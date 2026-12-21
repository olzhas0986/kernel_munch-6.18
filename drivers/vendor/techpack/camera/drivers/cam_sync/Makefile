# SPDX-License-Identifier: GPL-2.0-only

ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_utils
ccflags-$(CONFIG_MSM_GLOBAL_SYNX) += -I$(srctree)/drivers/vendor/media/synx
ccflags-y += -I$(src)

obj-$(CONFIG_MUNCH_CAMERA) += cam_sync.o cam_sync_util.o
UBSAN_SANITIZE := n
