# SPDX-License-Identifier: GPL-2.0-only
sde_src := $(src)
subdir-ccflags-y += -I$(sde_src)/compat/include -I$(sde_src)/compat/include/uapi
subdir-ccflags-y += -I$(srctree)/include/uapi/drm -I$(srctree)/drivers/clk/qcom
subdir-ccflags-y += -include $(sde_src)/compat/compat.h -Wno-error
obj-y += msm/
obj-y += pll/
obj-y += compat/gdsc-regulator.o
