# SPDX-License-Identifier: GPL-2.0-only
# msm-4.19 munch USB PD stack
ccflags-y += -I$(src)/compat -Wno-error -Wno-missing-prototypes \
	     -Wno-missing-declarations -Wno-format -Wno-unused-variable \
	     -Wno-misleading-indentation
obj-$(CONFIG_USB_PD_POLICY_MUNCH)	+= policy_engine_munch.o
obj-$(CONFIG_QPNP_USB_PDPHY)		+= qpnp-pdphy.o
