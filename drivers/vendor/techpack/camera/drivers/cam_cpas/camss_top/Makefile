# SPDX-License-Identifier: GPL-2.0-only

ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_utils
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_core
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_cpas/include
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_cpas

obj-$(CONFIG_MUNCH_CAMERA) += cam_camsstop_hw.o
UBSAN_SANITIZE := n
