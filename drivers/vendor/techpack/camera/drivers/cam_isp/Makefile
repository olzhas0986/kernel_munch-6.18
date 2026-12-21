# SPDX-License-Identifier: GPL-2.0-only

ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_core
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_isp/isp_hw_mgr/include
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_req_mgr
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_smmu/
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_sync
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_utils
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_cdm/

obj-$(CONFIG_MUNCH_CAMERA) += isp_hw_mgr/
obj-$(CONFIG_MUNCH_CAMERA) += cam_isp_dev.o cam_isp_context.o
UBSAN_SANITIZE := n
