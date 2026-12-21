# SPDX-License-Identifier: GPL-2.0-only
obj-$(CONFIG_TOUCHSCREEN_FOCALTECH_3658U) += focaltech_touch.o
focaltech_touch-y := focaltech_core.o focaltech_ex_mode.o focaltech_gesture.o \
		     focaltech_spi.o focaltech_point_report_check.o tp_common.o
ccflags-y += -DCONFIG_TOUCHSCREEN_COMMON
ccflags-y += -I$(srctree)/drivers/vendor/qcom-sde/compat/include
