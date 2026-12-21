# SPDX-License-Identifier: GPL-2.0-only
# msm-4.19 munch charging stack
obj-$(CONFIG_QPNP_SMB5_MUNCH)	+= qpnp-revid.o of_batterydata.o pmic-voter.o \
				   storm-watch.o schgm-flash.o battery.o \
				   step-chg-jeita-munch.o smb5-lib-munch.o \
				   qpnp-smb5-munch.o
obj-$(CONFIG_FUEL_GAUGE_BQ27Z561_MUNCH)	+= bq27z561_fg_munch.o

# msm-4.19 code: keep its warnings from failing the build
ccflags-y += -Wno-error -Wno-missing-prototypes -Wno-missing-declarations \
	     -Wno-format -Wno-misleading-indentation \
	     -Wno-unused-variable
