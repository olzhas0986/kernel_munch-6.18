# SPDX-License-Identifier: GPL-2.0-only

ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/include/uapi
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_core
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_cpas/include
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_req_mgr
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_sensor_module/cam_cci
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_sensor_module/cam_res_mgr
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_sensor_module/cam_sensor_io
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_sensor_module/cam_sensor_utils
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_smmu
ccflags-y += -I$(srctree)/drivers/vendor/techpack/camera/drivers/cam_utils

obj-$(CONFIG_MUNCH_CAMERA) += cam_flash_dev.o cam_flash_core.o cam_flash_soc.o
UBSAN_SANITIZE := n
