# SPDX-License-Identifier: GPL-2.0-only

ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_utils
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_req_mgr

obj-$(CONFIG_MUNCH_CAMERA) += cam_smmu_api.o
UBSAN_SANITIZE := n
