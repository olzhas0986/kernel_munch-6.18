UBSAN_SANITIZE := n
# SPDX-License-Identifier: GPL-2.0-only

obj-$(CONFIG_CNSS2) += cnss2.o

ccflags-y += -I$(srctree)/drivers/vendor/wlan/cnss_utils/
ccflags-y += -I$(srctree)/drivers/vendor/wlan/cnss2/compat/include
ccflags-y += -include $(srctree)/drivers/vendor/wlan/cnss2/compat/cnss_compat.h
# 4.19 code: keep -Werror for real errors, not for 4.19-era warnings
ccflags-y += -Wno-error=missing-prototypes -Wno-error=format
cnss2-y := main.o
cnss2-y += bus.o
cnss2-y += debug.o
cnss2-y += pci.o
cnss2-y += power.o
cnss2-y += genl.o
cnss2-y += compat/msm_pcie.o
cnss2-$(CONFIG_CNSS2_QMI) += qmi.o coexistence_service_v01.o ip_multimedia_subsystem_private_service_v01.o
