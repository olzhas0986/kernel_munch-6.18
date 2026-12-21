# SPDX-License-Identifier: GPL-2.0-only
# msm-4.19 munch charge pumps
ccflags-y += -Wno-error -Wno-missing-prototypes -Wno-missing-declarations \
	     -Wno-format -Wno-unused-variable \
	     -Wno-misleading-indentation
obj-$(CONFIG_BQ2597X_CHARGE_PUMP_STANDALONE_MUNCH) += bq2597x_charger_munch.o \
	pd_policy_manager_munch.o cp_qc30_munch.o ln8000_charger_munch.o
