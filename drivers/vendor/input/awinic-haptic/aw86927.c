/*
 * aw86927.c
 *
 *
 *
 * Copyright (c) 2021 AWINIC Technology CO., LTD
 *
 * Author: <chelvming@awinic.com.cn>
 *
 * This program is free software; you can redistribute  it and/or modify it
 * under  the terms of  the GNU General  Public License as published by the
 * Free Software Foundation;  either version 2 of the  License, or (at your
 * option) any later version.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/i2c.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/debugfs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/syscalls.h>
#include <linux/power_supply.h>
#include <linux/vmalloc.h>
#include <linux/pm_qos.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/control.h>
#include <sound/soc.h>
#include "aw_haptic.h"
#include "aw86927.h"
#include "aw_config.h"

#define AW86927_BROADCAST_ADDR			(0x00)
#define AW86927_LEFT_CHIP_ADDR			(0x5A)
#define AW86927_RIGHT_CHIP_ADDR			(0x5B)

static int aw86927_ram_update(struct aw86927 *aw86927);
static int aw86927_haptic_ram_vbat_comp(struct aw86927 *aw86927, bool flag);
static int aw86927_haptic_play_mode(struct aw86927 *aw86927,
				    unsigned char play_mode);
static void aw86927_haptic_play_go(struct aw86927 *aw86927);
static int aw86927_set_base_addr(struct aw86927 *aw86927);
static int aw86927_haptic_stop(struct aw86927 *aw86927);
static int aw86927_haptic_vbat_mode_config(struct aw86927 *aw86927,
					   unsigned char flag);
/******************************************************
 *
 * variable
 *
 ******************************************************/
static struct pm_qos_request pm_qos_req_vb;
static struct aw86927_container *aw86927_rtp;

/******************************************************
 *
 * i2c write/read
 *
 ******************************************************/
static int aw86927_i2c_write(struct aw86927 *aw86927,
			    unsigned char reg_addr, unsigned char reg_data)
{
	int ret = -1;
	unsigned char cnt = 0;

	while (cnt < AW_I2C_RETRIES) {
		ret =
		    i2c_smbus_write_byte_data(aw86927->i2c, reg_addr, reg_data);
		if (ret < 0) {
			aw_err("%s: i2c_write cnt=%d error=%d\n", __func__, cnt,
			       ret);
		} else {
			break;
		}
		cnt++;
		msleep(AW_I2C_RETRY_DELAY);
	}

	return ret;
}

static int aw86927_i2c_read(struct aw86927 *aw86927,
			   unsigned char reg_addr, unsigned char *reg_data)
{
	int ret = -1;
	unsigned char cnt = 0;

	while (cnt < AW_I2C_RETRIES) {
		ret = i2c_smbus_read_byte_data(aw86927->i2c, reg_addr);
		if (ret < 0) {
			aw_err("%s: i2c_read cnt=%d error=%d\n", __func__, cnt,
			       ret);
		} else {
			*reg_data = ret;
			break;
		}
		cnt++;
		msleep(AW_I2C_RETRY_DELAY);
	}

	return ret;
}

static int aw86927_i2c_write_bits(struct aw86927 *aw86927,
				 unsigned char reg_addr, unsigned int mask,
				 unsigned char reg_data)
{
	unsigned char reg_val = 0;

	aw86927_i2c_read(aw86927, reg_addr, &reg_val);
	reg_val &= mask;
	reg_val |= (reg_data & (~mask));
	aw86927_i2c_write(aw86927, reg_addr, reg_val);

	return 0;
}

static int aw86927_i2c_writes(struct aw86927 *aw86927,
			      unsigned char reg_addr, unsigned char *buf,
			      unsigned int len)
{
	int ret = -1;
	unsigned char *data;

	data = kmalloc(len + 1, GFP_KERNEL);

	data[0] = reg_addr;
	memcpy(&data[1], buf, len);

	ret = i2c_master_send(aw86927->i2c, data, len + 1);
	if (ret < 0)
		aw_err("%s: i2c master send error\n", __func__);

	kfree(data);

	return ret;
}

static int aw86927_i2c_reads(struct aw86927 *aw86927, unsigned char reg_addr,
		      unsigned char *buf, unsigned int len)
{
	int ret;
	struct i2c_msg msg[] = {
		[0] = {
			.addr = aw86927->i2c->addr,
			.flags = 0,
			.len = sizeof(uint8_t),
			.buf = &reg_addr,
			},
		[1] = {
			.addr = aw86927->i2c->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
			},
	};

	ret = i2c_transfer(aw86927->i2c->adapter, msg, ARRAY_SIZE(msg));
	if (ret < 0) {
		aw_err("%s: transfer failed.", __func__);
		return ret;
	} else if (ret != 2) {
		aw_err("%s: transfer failed(size error).", __func__);
		return -ENXIO;
	}

	return ret;
}

static void aw86927_select_edge_int_mode(struct aw86927 *aw86927)
{
	aw_info("%s enter!\n", __func__);
	/* edge int mode */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
			       AW86927_BIT_SYSCTRL4_INT_MODE_MASK,
			       AW86927_BIT_SYSCTRL4_INT_MODE_EDGE);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
			       AW86927_BIT_SYSCTRL4_INT_EDGE_MODE_MASK,
			       AW86927_BIT_SYSCTRL4_INT_EDGE_MODE_POS);
}

static int aw86927_is_enter_standby(struct aw86927 *aw86927)
{
	int ret = -1;
	unsigned char reg_val = 0;

	aw_dbg("%s enter!\n", __func__);
	ret = aw86927_i2c_read(aw86927, AW86927_REG_GLBRD5, &reg_val);
	aw_dbg("%s glb_state = 0x%02x!\n", __func__, reg_val);
	if (ret < 0)
		return ret;
	if (reg_val == AW86927_BIT_GLBRD5_STATE_STANDBY)
		ret = 0;
	return ret;
}

static void aw86927_force_enter_standby(struct aw86927 *aw86927)
{
	aw_info("%s enter!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL3,
		AW86927_BIT_SYSCTRL3_STANDBY_MASK,
		AW86927_BIT_SYSCTRL3_STANDBY_ON);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL3,
		AW86927_BIT_SYSCTRL3_STANDBY_MASK,
		AW86927_BIT_SYSCTRL3_STANDBY_OFF);

}

static int aw86927_haptic_wait_enter_standby(struct aw86927 *aw86927,
					     unsigned int cnt)
{
	int ret = 0;

	aw_dbg("%s enter!\n", __func__);
	while (cnt) {
		ret = aw86927_is_enter_standby(aw86927);
		if (!ret) {
			aw_info("%s: entered standby!\n", __func__);
			break;
		}
		cnt--;
		aw_info("%s: wait for standby\n", __func__);

		usleep_range(2000, 2500);
	}
	if (!cnt)
		ret = -1;
	return ret;
}

static void aw86927_haptic_auto_break_mode(struct aw86927 *aw86927, bool flag)
{
	aw_info("%s enter!\n", __func__);
	if (flag) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
			       AW86927_BIT_PLAYCFG3_BRK_EN_MASK,
			       AW86927_BIT_PLAYCFG3_BRK_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
			       AW86927_BIT_PLAYCFG3_BRK_EN_MASK,
			       AW86927_BIT_PLAYCFG3_BRK_DISABLE);
	}
}

static int aw86927_haptic_read_lra_f0(struct aw86927 *aw86927)
{
	int ret = 0;
	unsigned char reg_val = 0;
	unsigned int f0_reg = 0;
	unsigned long f0_tmp = 0;

	aw_info("%s enter\n", __func__);
	/* F_LRA_F0_H */
	ret = aw86927_i2c_read(aw86927, AW86927_REG_CONTCFG14, &reg_val);
	f0_reg = (f0_reg | reg_val) << 8;
	/* F_LRA_F0_L */
	ret = aw86927_i2c_read(aw86927, AW86927_REG_CONTCFG15, &reg_val);
	f0_reg |= (reg_val << 0);
	if (!f0_reg) {
		aw_err("%s didn't get lra f0 because f0_reg value is 0!\n",
			__func__);
		aw86927->f0_cali_status = false;
		return ret;
	}
	aw86927->f0_cali_status = true;
	f0_tmp = 384000 * 10 / f0_reg;
	aw86927->f0 = (unsigned int)f0_tmp;
	aw_info("%s lra_f0=%d\n", __func__, aw86927->f0);

	return ret;
}

static void aw86927_haptic_f0_detect(struct aw86927 *aw86927, bool flag)
{
	aw_info("%s enter!\n", __func__);
	if (flag) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG1,
			       AW86927_BIT_CONTCFG1_EN_F0_DET_MASK,
			       AW86927_BIT_CONTCFG1_F0_DET_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG1,
			       AW86927_BIT_CONTCFG1_EN_F0_DET_MASK,
			       AW86927_BIT_CONTCFG1_F0_DET_DISABLE);
	}
}

static void aw86927_haptic_trig1_param_init(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);

	aw86927->trig[0].trig_level = aw86927->info.trig_config[0];
	aw86927->trig[0].trig_polar = aw86927->info.trig_config[1];
	aw86927->trig[0].pos_enable = aw86927->info.trig_config[2];
	aw86927->trig[0].pos_sequence = aw86927->info.trig_config[3];
	aw86927->trig[0].neg_enable = aw86927->info.trig_config[4];
	aw86927->trig[0].neg_sequence = aw86927->info.trig_config[5];
	aw86927->trig[0].trig_brk = aw86927->info.trig_config[6];
	aw86927->trig[0].trig_bst = aw86927->info.trig_config[7];
}

static void aw86927_haptic_trig2_param_init(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);

	aw86927->trig[1].trig_level = aw86927->info.trig_config[8 + 0];
	aw86927->trig[1].trig_polar = aw86927->info.trig_config[8 + 1];
	aw86927->trig[1].pos_enable = aw86927->info.trig_config[8 + 2];
	aw86927->trig[1].pos_sequence = aw86927->info.trig_config[8 + 3];
	aw86927->trig[1].neg_enable = aw86927->info.trig_config[8 + 4];
	aw86927->trig[1].neg_sequence = aw86927->info.trig_config[8 + 5];
	aw86927->trig[1].trig_brk = aw86927->info.trig_config[8 + 6];
	aw86927->trig[1].trig_bst = aw86927->info.trig_config[8 + 7];
}

static void aw86927_haptic_trig3_param_init(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);
	aw86927->trig[2].trig_level = aw86927->info.trig_config[16 + 0];
	aw86927->trig[2].trig_polar = aw86927->info.trig_config[16 + 1];
	aw86927->trig[2].pos_enable = aw86927->info.trig_config[16 + 2];
	aw86927->trig[2].pos_sequence = aw86927->info.trig_config[16 + 3];
	aw86927->trig[2].neg_enable = aw86927->info.trig_config[16 + 4];
	aw86927->trig[2].neg_sequence = aw86927->info.trig_config[16 + 5];
	aw86927->trig[2].trig_brk = aw86927->info.trig_config[16 + 6];
	aw86927->trig[2].trig_bst = aw86927->info.trig_config[16 + 7];
}

static void aw86927_haptic_trig1_param_config(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);
	if (aw86927->trig[0].trig_level) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_MODE_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_MODE_LEVEL);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_MODE_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_MODE_EDGE);
	}
	if (aw86927->trig[0].trig_polar) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_POLAR_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_POLAR_NEG);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_POLAR_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_POLAR_POS);
	}
	if (aw86927->trig[0].pos_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG1,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG1,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[0].neg_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG4,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG4,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[0].pos_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG1,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[0].pos_sequence);
	}
	if (aw86927->trig[0].neg_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG4,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[0].neg_sequence);
	}
	if (aw86927->trig[0].trig_brk) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				AW86927_BIT_TRGCFG7_TRG1_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG7_TRG1_AUTO_BRK_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				AW86927_BIT_TRGCFG7_TRG1_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG7_TRG1_AUTO_BRK_DISABLE);
	}
	if (aw86927->trig[0].trig_bst) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_BST_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_BST_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG1_BST_MASK,
				       AW86927_BIT_TRGCFG7_TRG1_BST_DISABLE);
	}
}

static void aw86927_haptic_trig2_param_config(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);
	if (aw86927->trig[1].trig_level) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_MODE_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_MODE_LEVEL);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_MODE_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_MODE_EDGE);
	}
	if (aw86927->trig[1].trig_polar) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_POLAR_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_POLAR_NEG);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_POLAR_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_POLAR_POS);
	}
	if (aw86927->trig[1].pos_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG2,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG2,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[1].neg_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG5,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG5,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[1].pos_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG2,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[1].pos_sequence);
	}
	if (aw86927->trig[1].neg_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG5,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[1].neg_sequence);
	}
	if (aw86927->trig[1].trig_brk) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				AW86927_BIT_TRGCFG7_TRG2_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG7_TRG2_AUTO_BRK_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				AW86927_BIT_TRGCFG7_TRG2_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG7_TRG2_AUTO_BRK_DISABLE);
	}
	if (aw86927->trig[1].trig_bst) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_BST_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_BST_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG7,
				       AW86927_BIT_TRGCFG7_TRG2_BST_MASK,
				       AW86927_BIT_TRGCFG7_TRG2_BST_DISABLE);
	}
}

static void aw86927_haptic_trig3_param_config(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);
	if (aw86927->trig[2].trig_level) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_MODE_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_MODE_LEVEL);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_MODE_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_MODE_EDGE);
	}
	if (aw86927->trig[2].trig_polar) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_POLAR_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_POLAR_NEG);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_POLAR_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_POLAR_POS);
	}
	if (aw86927->trig[2].pos_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG3,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG3,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[2].neg_enable) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG6,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG6,
				       AW86927_BIT_TRG_ENABLE_MASK,
				       AW86927_BIT_TRG_DISABLE);
	}
	if (aw86927->trig[2].pos_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG3,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[2].pos_sequence);
	}
	if (aw86927->trig[2].neg_sequence) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG6,
				       AW86927_BIT_TRG_SEQ_MASK,
				       aw86927->trig[2].neg_sequence);
	}
	if (aw86927->trig[2].trig_brk) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				AW86927_BIT_TRGCFG8_TRG3_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG8_TRG3_AUTO_BRK_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				AW86927_BIT_TRGCFG8_TRG3_AUTO_BRK_MASK,
				AW86927_BIT_TRGCFG8_TRG3_AUTO_BRK_DISABLE);
	}
	if (aw86927->trig[2].trig_bst) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_BST_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_BST_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_TRGCFG8,
				       AW86927_BIT_TRGCFG8_TRG3_BST_MASK,
				       AW86927_BIT_TRGCFG8_TRG3_BST_DISABLE);
	}
}

static void aw86927_haptic_set_rtp_aei(struct aw86927 *aw86927, bool flag)
{
	aw_dbg("%s enter!\n", __func__);
	if (flag) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
				       AW86927_BIT_SYSINTM_FF_AEM_MASK,
				       AW86927_BIT_SYSINTM_FF_AEM_ON);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
				       AW86927_BIT_SYSINTM_FF_AEM_MASK,
				       AW86927_BIT_SYSINTM_FF_AEM_OFF);
	}
}

static unsigned char aw86927_haptic_rtp_get_fifo_afs(struct aw86927 *aw86927)
{
	unsigned char ret = 0;
	unsigned char reg_val = 0;

	aw_dbg("%s enter!\n", __func__);
	aw86927->i2c->addr = (u16)AW86927_LEFT_CHIP_ADDR;
	aw86927_i2c_read(aw86927, AW86927_REG_SYSST, &reg_val);
	reg_val &= AW86927_BIT_SYSST_FF_AFS;
	ret = reg_val >> 3;
	return ret;
}

static int aw86927_set_fifo_addr(struct aw86927 *aw86927)
{
	unsigned int base_addr = 0;
	unsigned int ae_addr_h = 0;
	unsigned int ae_addr_l = 0;
	unsigned int af_addr_h = 0;
	unsigned int af_addr_l = 0;

	aw_info("%s enter!\n", __func__);
	base_addr = aw86927->ram.base_addr;
	ae_addr_h = ((base_addr >> 1) >> 4) & 0xF0;
	ae_addr_l = (base_addr >> 1) & 0x00FF;

	af_addr_h = ((base_addr - (base_addr >> 2)) >> 8) & 0x0F;
	af_addr_l = (base_addr - (base_addr >> 2)) & 0x00FF;
	/* FIFO_AEH */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_RTPCFG3,
			AW86927_BIT_RTPCFG3_FIFO_AEH_MASK,
			(unsigned char)ae_addr_h);
	/* FIFO AEL */
	aw86927_i2c_write(aw86927, AW86927_REG_RTPCFG4,
			(unsigned char)ae_addr_l);
	/* FIFO_AFH */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_RTPCFG3,
			AW86927_BIT_RTPCFG3_FIFO_AFH_MASK,
			(unsigned char)af_addr_h);
	/* FIFO_AFL */
	aw86927_i2c_write(aw86927, AW86927_REG_RTPCFG5,
			(unsigned char)af_addr_l);
	return 0;
}

static int aw86927_get_fifo_addr(struct aw86927 *aw86927)
{
	unsigned int temp = 0;
	unsigned char reg_val = 0;

/*
*	unsigned int temp
*	HIGH<byte4 byte3 byte2 byte1>LOW
*	|_ _ _ _AF-12BIT_ _ _ _AE-12BIT|
*/

	aw_info("%s enter!\n", __func__);
	aw86927_i2c_read(aw86927, AW86927_REG_RTPCFG3, &reg_val);
	temp = ((reg_val & 0x0f) << 24) | ((reg_val & 0xf0) << 4);
	aw86927_i2c_read(aw86927, AW86927_REG_RTPCFG4, &reg_val);
	temp = temp | reg_val;
	aw_info("%s: almost_empty_threshold = %d\n", __func__,
		    (unsigned short)temp);
	aw86927_i2c_read(aw86927, AW86927_REG_RTPCFG5, &reg_val);
	temp = temp | (reg_val << 16);
	aw_info("%s: almost_full_threshold = %d\n", __func__,
		    temp >> 16);
	return 0;
}

static int aw86927_write_ram_data(struct aw86927 *aw86927,
				  struct aw86927_container *aw86927_cont)
{
	int i = 0;
	int len = 0;

	aw_info("%s enter!\n", __func__);
	i = aw86927->ram.ram_shift;
	aw86927_set_base_addr(aw86927);
	while(i < aw86927_cont->len) {
		if((aw86927_cont->len - i) < AW_RAMDATA_WR_BUFFER_SIZE)
			len = aw86927_cont->len - i;
		else
			len = AW_RAMDATA_WR_BUFFER_SIZE;
		aw86927_i2c_writes(aw86927, AW86927_REG_RAMDATA,
				   &aw86927_cont->data[i], len);
		i += len;
	}
	return 0;
}

static int aw86927_read_ram_data(struct aw86927 *aw86927,
				 unsigned char *reg_val)
{
	aw_dbg("%s enter!\n", __func__);
	aw86927_i2c_read(aw86927, AW86927_REG_RAMDATA, reg_val);
	return 0;
}

static int aw86927_set_base_addr(struct aw86927 *aw86927)
{
	int ret = -1;

	aw_info("%s enter!\n", __func__);
	if (!aw86927->ram.base_addr) {
		aw_err("%s:aw86927 ram base addr is error\n", __func__);
		return ret;
	}
	/* rtp */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_RTPCFG1, /*ADDRH*/
			AW86927_BIT_RTPCFG1_BASE_ADDR_H_MASK,
			(unsigned char)(aw86927->ram.base_addr >> 8));
	aw86927_i2c_write(aw86927, AW86927_REG_RTPCFG2, /*ADDRL*/
			(unsigned char)(aw86927->ram.base_addr & 0x00ff));
	/* ram */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_RAMADDRH,
			AW86927_BIT_RAMADDRH_MASK,
			(unsigned char)(aw86927->ram.base_addr >> 8));
	aw86927_i2c_write(aw86927, AW86927_REG_RAMADDRL,
			(unsigned char)(aw86927->ram.base_addr & 0x00ff));
	return 0;
}

static void aw86927_haptic_raminit(struct aw86927 *aw86927, bool flag)
{
	aw_info("%s enter!\n", __func__);
	if (flag) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL3,
				       AW86927_BIT_SYSCTRL3_EN_RAMINIT_MASK,
				       AW86927_BIT_SYSCTRL3_EN_RAMINIT_ON);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL3,
				       AW86927_BIT_SYSCTRL3_EN_RAMINIT_MASK,
				       AW86927_BIT_SYSCTRL3_EN_RAMINIT_OFF);
	}
}

#ifdef AW_CHECK_RAM_DATA
static int aw86927_check_ram_data(struct aw86927 *aw86927,
				  unsigned char *cont_data,
				  unsigned char *ram_data,
				  unsigned int len)
{
	int i = 0;

	for (i = 0; i < len; i++) {
		if (ram_data[i] != cont_data[i]) {
			aw_err("%s: check ramdata error, addr=0x%04x, ram_data=0x%02x, file_data=0x%02x\n",
			       __func__, i, ram_data[i], cont_data[i]);
			return -ERANGE;
		}
	}
	return 0;
}
#endif

static int aw86927_haptic_cont_play(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);

	/* work mode */
	aw86927_haptic_play_mode(aw86927, AW86927_CONT_MODE);

	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG6,
			       AW86927_BIT_CONTCFG6_TRACK_EN_MASK,
			       AW86927_BIT_CONTCFG6_TRACK_ENABLE);
	/* f0 driver level */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG6,
			       AW86927_BIT_CONTCFG6_DRV1_LVL_MASK,
			       aw86927->info.cont_drv1_lvl);
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG7,
			  aw86927->info.cont_drv2_lvl);
	/* DRV1_TIME */
	/* aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG8, 0xFF); */
	/* DRV2_TIME */
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG9, 0xFF);
	/* cont play go */
	aw86927_haptic_play_go(aw86927);
	return 0;
}

void aw86927_interrupt_setup(struct aw86927 *aw86927)
{
	unsigned char reg_val = 0;

	aw_info("%s enter\n", __func__);

	aw86927_i2c_read(aw86927, AW86927_REG_SYSINT, &reg_val);

	aw_info("%s: reg SYSINT=0x%02X\n", __func__, reg_val);
	/* edge mode */
	aw86927_select_edge_int_mode(aw86927);
	/* int enable */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
				AW86927_BIT_SYSINTM_BST_SCPM_MASK,
				AW86927_BIT_SYSINTM_BST_SCPM_ON);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
			       AW86927_BIT_SYSINTM_BST_OVPM_MASK,
			       AW86927_BIT_SYSINTM_BST_OVPM_OFF);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
			       AW86927_BIT_SYSINTM_UVLM_MASK,
			       AW86927_BIT_SYSINTM_UVLM_ON);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
			       AW86927_BIT_SYSINTM_OCDM_MASK,
			       AW86927_BIT_SYSINTM_OCDM_ON);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSINTM,
			       AW86927_BIT_SYSINTM_OTM_MASK,
			       AW86927_BIT_SYSINTM_OTM_ON);
}

static void aw86927_interrupt_clear(struct aw86927 *aw86927)
{
	unsigned char reg_val = 0;

	aw_dbg("%s enter\n", __func__);
	aw86927_i2c_read(aw86927, AW86927_REG_SYSINT, &reg_val);
	aw_dbg("%s: reg SYSINT=0x%02X\n", __func__, reg_val);
}

static int aw86927_get_irq_state(struct aw86927 *aw86927)
{
	unsigned char reg_val = 0;
	int ret = 0;

	aw_dbg("%s enter!\n", __func__);
	ret = aw86927_i2c_read(aw86927, AW86927_REG_SYSINT, &reg_val);
	aw_dbg("%s: reg SYSINT=0x%02X\n", __func__, reg_val);
	if (ret < 0)
		return ret;
	if (reg_val & AW86927_BIT_SYSINT_BST_OVPI) {
		aw_err("%s chip ov int error\n", __func__);
		ret = AW86927_SYSINT_ERROR;
	}
	if (reg_val & AW86927_BIT_SYSINT_UVLI) {
		aw_err("%s chip uvlo int error\n", __func__);
		ret = AW86927_SYSINT_ERROR;
	}
	if (reg_val & AW86927_BIT_SYSINT_OCDI) {
		aw_err("%s chip over current int error\n",
			   __func__);
		ret = AW86927_SYSINT_ERROR;
	}
	if (reg_val & AW86927_BIT_SYSINT_OTI) {
		aw_err("%s chip over temperature int error\n",
			   __func__);
		ret = AW86927_SYSINT_ERROR;
	}
	if (reg_val & AW86927_BIT_SYSINT_DONEI) {
		aw_info("%s chip playback done\n", __func__);
		ret = AW86927_SYSINT_ERROR;
	}
	if (reg_val & AW86927_BIT_SYSINT_FF_AEI) {
		aw_info("%s aw86927 rtp fifo almost empty\n", __func__);
		ret |= AW86927_SYSINT_FF_AEI;
	}
	if (reg_val & AW86927_BIT_SYSINT_FF_AFI) {
		aw_info("%s aw86927 rtp fifo almost full\n", __func__);
		ret |= AW86927_SYSINT_FF_AFI;
	}
	return ret;
}

static int aw86927_haptic_read_cont_f0(struct aw86927 *aw86927)
{
	int ret = 0;
	unsigned char reg_val = 0;
	unsigned int f0_reg = 0;
	unsigned long f0_tmp = 0;

	aw_info("%s enter\n", __func__);
	ret = aw86927_i2c_read(aw86927, AW86927_REG_CONTCFG16, &reg_val);
	f0_reg = (f0_reg | reg_val) << 8;
	ret = aw86927_i2c_read(aw86927, AW86927_REG_CONTCFG17, &reg_val);
	f0_reg |= (reg_val << 0);
	if (!f0_reg) {
		aw_err("%s didn't get cont f0 because f0_reg value is 0!\n",
			__func__);
		aw86927->cont_f0 = aw86927->info.f0_pre;
		return ret;
	}
	f0_tmp = 384000 * 10 / f0_reg;
	aw86927->cont_f0 = (unsigned int)f0_tmp;
	aw_info("%s cont_f0=%d\n", __func__,
		    aw86927->cont_f0);
	return ret;
}

static int aw86927_haptic_cont_get_f0(struct aw86927 *aw86927)
{
	int ret = 0;
	unsigned char reg_val = 0;
	unsigned char brk_en_default = 0;
	unsigned char d2s_gain_default = 0;

	aw_info("%s enter\n", __func__);
	aw86927->f0 = aw86927->info.f0_pre;
	/* enter standby mode */
	aw86927_haptic_stop(aw86927);
	/* config max d2s_gain */
	aw86927_i2c_read(aw86927, AW86927_REG_DETCFG2, &reg_val);
	d2s_gain_default = reg_val & AW86927_BIT_DETCFG2_D2S_GAIN;
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG2,
		   AW86927_BIT_DETCFG2_D2S_GAIN_MASK,
		   AW86927_BIT_DETCFG2_D2S_GAIN_40);
	aw86927_haptic_vbat_mode_config(aw86927, AW86927_VBAT_HW_ADJUST_MODE);
	/* f0 calibrate work mode */
	aw86927_haptic_play_mode(aw86927, AW86927_CONT_MODE);
	/* enable f0 detect */
	aw86927_haptic_f0_detect(aw86927, true);
	/* cont config */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG6,
			       AW86927_BIT_CONTCFG6_TRACK_EN_MASK,
			       AW86927_BIT_CONTCFG6_TRACK_ENABLE);
	/* enable auto break */
	aw86927_i2c_read(aw86927, AW86927_REG_PLAYCFG3, &reg_val);
	brk_en_default = 0x04 & reg_val;
	aw86927_haptic_auto_break_mode(aw86927, true);

	/* f0 driver level */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG6,
			       AW86927_BIT_CONTCFG6_DRV1_LVL_MASK,
			       aw86927->info.cont_drv1_lvl);
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG7,
			  aw86927->info.cont_drv2_lvl);
	/* DRV1_TIME */
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG8,
			  aw86927->info.cont_drv1_time);
	/* DRV2_TIME */
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG9,
			  aw86927->info.cont_drv2_time);
	/* TRACK_MARGIN */
	if (!aw86927->info.cont_track_margin) {
		aw_err("%s aw86927->info.cont_track_margin = 0!\n",
			   __func__);
	} else {
		aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG11,
				  (unsigned char)aw86927->
				  info.cont_track_margin);
	}
	/* DRV_WIDTH */
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG3,
			  aw86927->info.cont_drv_width);

	/* cont play go */
	aw86927_haptic_play_go(aw86927);
	usleep_range(20000, 20500);
	/* 300ms */
	ret = aw86927_haptic_wait_enter_standby(aw86927, 1000);
	if (!ret) {
		aw86927_haptic_read_lra_f0(aw86927);
		aw86927_haptic_read_cont_f0(aw86927);
	} else {
		aw_err("%s enter standby mode failed, stop reading f0!\n",
			__func__);
	}
	aw86927_haptic_vbat_mode_config(aw86927, AW86927_VBAT_SW_ADJUST_MODE);
	/* restore d2s_gain config */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG2,
			       AW86927_BIT_DETCFG2_D2S_GAIN_MASK,
			       d2s_gain_default);
	/* restore default config */
	aw86927_haptic_f0_detect(aw86927, false);
	/* recover auto break config */
	if (brk_en_default)
		aw86927_haptic_auto_break_mode(aw86927, true);
	else
		aw86927_haptic_auto_break_mode(aw86927, false);

	return ret;
}

static void aw86927_haptic_upload_lra(struct aw86927 *aw86927,
				      unsigned int flag)
{
	unsigned char reg_val;

	aw_dbg("%s enter!\n", __func__);

	/* Unlock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_UNLOCK);
	switch (flag) {
	case AW86927_WRITE_ZERO:
		aw_info("%s write zero to trim_lra!\n", __func__);
		reg_val = 0x00;
		break;
	case AW86927_F0_CALI:
		aw_info("%s write f0_calib_data to trim_lra = 0x%02X\n",
			__func__, aw86927->f0_calib_data);
		reg_val = (char)aw86927->f0_calib_data &
			   AW86927_BIT_ANACFG20_TRIM_LRA;
		break;
	case AW86927_OSC_CALI:
		aw_info("%s write lra_calib_data to trim_lra = 0x%02X\n",
			__func__, aw86927->lra_calib_data);
		reg_val = (char)aw86927->lra_calib_data &
			   AW86927_BIT_ANACFG20_TRIM_LRA;
		break;
	default:
		reg_val = 0x00;
		break;
	}
	aw86927_i2c_write(aw86927, AW86927_REG_ANACFG20, reg_val);
	/* Lock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_LOCK);
}

static int aw86927_haptic_get_vbat(struct aw86927 *aw86927)
{
	unsigned char reg_val = 0;
	unsigned int vbat_code = 0;

	aw_info("%s enter!\n", __func__);
	aw86927_haptic_stop(aw86927);
	aw86927_haptic_raminit(aw86927, true);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG2,
			       AW86927_BIT_DETCFG2_DET_SEQ0_MASK,
			       AW86927_BIT_DETCFG2_DET_SEQ0_VBAT);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG1,
			       AW86927_BIT_DETCFG1_DET_GO_MASK,
			       AW86927_BIT_DETCFG1_DET_GO_DET_SEQ0);
	usleep_range(3000, 3500);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG1,
			       AW86927_BIT_DETCFG1_DET_GO_MASK,
			       AW86927_BIT_DETCFG1_DET_GO_NA);

	aw86927_i2c_read(aw86927, AW86927_REG_DETRD1, &reg_val);
	vbat_code = ((reg_val & 0x03) * 256);
	aw86927_i2c_read(aw86927, AW86927_REG_DETRD2, &reg_val);
	vbat_code = vbat_code + reg_val;
	aw86927->vbat = 5 * 1215 * vbat_code / 1024;
	if (aw86927->vbat > AW_VBAT_MAX) {
		aw86927->vbat = AW_VBAT_MAX;
		aw_info("%s vbat max limit = %dmV\n",
			    __func__, aw86927->vbat);
	}
	if (aw86927->vbat < AW_VBAT_MIN) {
		aw86927->vbat = AW_VBAT_MIN;
		aw_info("%s vbat min limit = %dmV\n",
			    __func__, aw86927->vbat);
	}
	aw_info("%s aw86927->vbat=%dmV, vbat_code=0x%02X\n",
		    __func__, aw86927->vbat, vbat_code);
	aw86927_haptic_raminit(aw86927, false);
	return 0;
}

static void aw86927_vibrate_params_init(struct aw86927 *aw86927)
{
	unsigned char i = 0;
	unsigned char reg_val = 0;

	aw_info("%s enter!\n", __func__);
	aw86927->activate_mode = aw86927->info.mode;
	aw86927->ram_vbat_comp = AW86927_RAM_VBAT_COMP_ENABLE;
	aw86927_i2c_read(aw86927, AW86927_REG_WAVCFG1, &reg_val);
	aw86927->index = reg_val & 0x7F;
	aw86927_i2c_read(aw86927, AW86927_REG_PLAYCFG2, &reg_val);
	aw86927->gain = reg_val & 0xFF;
	aw_info("%s aw86927->gain =0x%02X\n",
		    __func__, aw86927->gain);
	aw86927_i2c_read(aw86927, AW86927_REG_PLAYCFG1, &reg_val);
	if (aw86927->info.bst_vol_default > 0)
		aw86927->vmax = aw86927->info.bst_vol_default;
	else
		aw86927->vmax = reg_val &
				  AW86927_BIT_PLAYCFG1_BST_VOUT_VREFSET;

	for (i = 0; i < AW86927_SEQUENCER_SIZE; i++) {
		aw86927_i2c_read(aw86927, AW86927_REG_WAVCFG1 + i,
				       &reg_val);
		aw86927->seq[i] = reg_val;
	}

}

static enum hrtimer_restart qti_hap_stop_timer(struct hrtimer *timer)
{
	struct aw86927 *aw86927 = container_of(timer, struct aw86927,
					     stop_timer);
	int rc;

	aw_info("%s enter\n", __func__);
	aw86927->play.length_us = 0;
	rc = aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG4,
			  AW86927_BIT_PLAYCFG4_STOP_ON);
	if (rc < 0)
		aw_err("Stop playing failed, rc=%d\n", rc);

	return HRTIMER_NORESTART;
}

static enum hrtimer_restart qti_hap_disable_timer(struct hrtimer *timer)
{
	struct aw86927 *aw86927 = container_of(timer, struct aw86927,
					     hap_disable_timer);
	int rc;

	aw_info("%s enter\n", __func__);
	rc = aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG4,
			  AW86927_BIT_PLAYCFG4_STOP_ON);
	if (rc < 0)
		aw_err("Disable haptics module failed, rc=%d\n",
			rc);

	return HRTIMER_NORESTART;
}

static void aw86927_haptic_misc_para_init(struct aw86927 *aw86927)
{
	aw_info("%s enter!\n", __func__);

	aw86927->f0_cali_status = true;
	aw86927->rtp_routine_on = 0;
	aw86927->rtp_num_max = awinic_rtp_name_len;
	hrtimer_setup(&aw86927->stop_timer, qti_hap_stop_timer, CLOCK_MONOTONIC,
		      HRTIMER_MODE_REL);
	hrtimer_setup(&aw86927->hap_disable_timer, qti_hap_disable_timer, CLOCK_MONOTONIC,
		      HRTIMER_MODE_REL);
	/* Unlock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_UNLOCK);

	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG1,
			       AW86927_BIT_DETCFG1_VBAT_REF_MASK,
			       AW86927_BIT_DETCFG1_VBAT_REF_4P2V);

	aw86927_i2c_write(aw86927, AW86927_REG_ANACFG11,
			  AW86927_BIT_ANACFG11_INIT_VAL);

	aw86927_i2c_write(aw86927, AW86927_REG_SYSCTRL5,
			  AW86927_BIR_SYSCTRL5_INIT_VAL);

	/* Close boost skip */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_ANACFG12,
			       AW86927_BIT_ANACFG12_BST_SKIP_MASK,
			       AW86927_BIT_ANACFG12_BST_SKIP_SHUTDOWN);

	/* Open adaptive ipeak current limiting */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_ANACFG15,
			       AW86927_BIT_ANACFG15_BST_PEAK_MODE_MASK,
			       AW86927_BIT_ANACFG15_BST_PEAK_BACK);

	aw86927_i2c_write_bits(aw86927, AW86927_REG_ANACFG16,
			       AW86927_BIT_ANACFG16_BST_SRC_MASK,
			       AW86927_BIT_ANACFG16_BST_SRC_3NS);

	aw86927_i2c_write(aw86927, AW86927_REG_PWMCFG1,
			  AW86927_BIT_PWMCFG1_INIT_VAL);

	/* brk_bst_md */
	if (!aw86927->info.brk_bst_md)
		aw_err("%s aw86927->info.brk_bst_md = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG1,
			       AW86927_BIT_CONTCFG1_BRK_BST_MD_MASK,
			       (aw86927->info.brk_bst_md << 6));
	/* cont_brk_time */
	if (!aw86927->info.cont_brk_time)
		aw_err("%s aw86927->info.cont_brk_time = 0!\n", __func__);
	aw86927_i2c_write(aw86927, AW86927_REG_CONTCFG10,
			  aw86927->info.cont_brk_time);
	/* cont_tset */
	if (!aw86927->info.cont_tset)
		aw_err("%s aw86927->info.cont_tset = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG13,
			       AW86927_BIT_CONTCFG13_TSET_MASK,
			       (aw86927->info.cont_tset << 4));
	/* cont_bemf_set */
	if (!aw86927->info.cont_bemf_set)
		aw_err("%s aw86927->info.cont_bemf_set = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG13,
			       AW86927_BIT_CONTCFG13_BEME_SET_MASK,
			       aw86927->info.cont_bemf_set);
	/* cont_bst_brk_gain */
	if (!aw86927->info.cont_bst_brk_gain)
		aw_err("%s aw86927->info.cont_bst_brk_gain = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG5,
			       AW86927_BIT_CONTCFG5_BST_BRK_GAIN_MASK,
			       aw86927->info.cont_bst_brk_gain << 4);
	/* cont_brk_gain */
	if (!aw86927->info.cont_brk_gain)
		aw_err("%s aw86927->info.cont_brk_gain = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_CONTCFG5,
			       AW86927_BIT_CONTCFG5_BRK_GAIN_MASK,
			       aw86927->info.cont_brk_gain);
	/* d2s_gain */
	if (!aw86927->info.d2s_gain)
		aw_err("%s aw86927->info.d2s_gain = 0!\n", __func__);
	aw86927_i2c_write_bits(aw86927, AW86927_REG_DETCFG2,
			       AW86927_BIT_DETCFG2_D2S_GAIN_MASK,
			       aw86927->info.d2s_gain);
	/* Lock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_LOCK);
	/* GAIN_BYPASS config */
	aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
			  AW86927_BIT_SYSCTRL4_GAIN_BYPASS_MASK,
			  AW86927_BIT_SYSCTRL4_GAIN_CHANGEABLE);
}

static int aw86927_haptic_set_bst_peak_cur(struct aw86927 *aw86927,
					   unsigned char peak_cur)
{
	aw_info("%s enter!\n", __func__);

	/* Unlock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_UNLOCK);
	if (peak_cur > AW86927_BSTCFG_PEAKCUR_LIMIT)
		peak_cur = AW86927_BSTCFG_PEAKCUR_LIMIT;
	aw86927_i2c_write_bits(aw86927, AW86927_REG_ANACFG13,
			      AW86927_BIT_ANACFG13_PEAKCUR_MASK, peak_cur);
	/* Lock register */
	aw86927_i2c_write(aw86927, AW86927_REG_TMCFG,
			  AW86927_BIT_TMCFG_TM_LOCK);

	return 0;
}

static int aw86927_haptic_vbat_mode_config(struct aw86927 *aw86927,
					   unsigned char flag)
{
	aw_info("%s enter!\n", __func__);
	if (flag == AW86927_VBAT_HW_ADJUST_MODE) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_VBATCTRL,
				       AW86927_BIT_VBATCTRL_VBAT_MODE_MASK,
				       AW86927_BIT_VBATCTRL_VBAT_MODE_HW);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_VBATCTRL,
				       AW86927_BIT_VBATCTRL_VBAT_MODE_MASK,
				       AW86927_BIT_VBATCTRL_VBAT_MODE_SW);
	}
	return 0;
}

static int aw86927_trig_config(struct aw86927 *aw86927)
{

	aw86927_haptic_trig1_param_init(aw86927);
	aw86927_haptic_trig1_param_config(aw86927);
	aw86927_haptic_trig2_param_init(aw86927);
	aw86927_haptic_trig3_param_init(aw86927);
	aw86927_haptic_trig2_param_config(aw86927);
	aw86927_haptic_trig3_param_config(aw86927);
	return 0;
}

static void aw86927_haptic_bst_mode_config(struct aw86927 *aw86927,
					   unsigned char mode)
{
	aw_info("%s enter!\n", __func__);
	aw86927->bst_mode = mode;
	switch (mode) {
	case AW86927_BST_MODE:
		aw_info("%s haptic bst mode = bst\n",
			    __func__);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG1,
				       AW86927_BIT_PLAYCFG1_BST_MODE_MASK,
				       AW86927_BIT_PLAYCFG1_BST_MODE);
		break;
	case AW86927_BST_MODE_BYPASS:
		aw_info("%s haptic bst mode = bypass\n",
			    __func__);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG1,
				       AW86927_BIT_PLAYCFG1_BST_MODE_MASK,
				       AW86927_BIT_PLAYCFG1_BST_MODE_BYPASS);
		break;
	default:
		aw_err("%s: bst = %d error",
			   __func__, mode);
		break;
	}
}

static int aw86927_haptic_set_bst_vol(struct aw86927 *aw86927,
				      unsigned char bst_vol)
{
	aw_dbg("%s enter!\n", __func__);
	if (bst_vol > AW86927_BIT_PLAYCFG1_BST_VOUT_10P5V)
		bst_vol = AW86927_BIT_PLAYCFG1_BST_VOUT_10P5V;
	if (bst_vol < AW86927_BIT_PLAYCFG1_BST_VOUT_6V)
		bst_vol = AW86927_BIT_PLAYCFG1_BST_VOUT_6V;
	aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG1,
			       AW86927_BIT_PLAYCFG1_BST_VOUT_VREFSET_MASK,
			       bst_vol);
	return 0;
}

static int aw86927_haptic_set_pwm(struct aw86927 *aw86927, unsigned char mode)
{
	aw_info("%s enter!\n", __func__);
	switch (mode) {
	case AW86927_PWM_48K:
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
				       AW86927_BIT_SYSCTRL4_WAVDAT_MODE_MASK,
				       AW86927_BIT_SYSCTRL4_WAVDAT_48K);
		break;
	case AW86927_PWM_24K:
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
				       AW86927_BIT_SYSCTRL4_WAVDAT_MODE_MASK,
				       AW86927_BIT_SYSCTRL4_WAVDAT_24K);
		break;
	case AW86927_PWM_12K:
		aw86927_i2c_write_bits(aw86927, AW86927_REG_SYSCTRL4,
				       AW86927_BIT_SYSCTRL4_WAVDAT_MODE_MASK,
				       AW86927_BIT_SYSCTRL4_WAVDAT_12K);
		break;
	default:
		break;
	}
	return 0;
}

static int aw86927_haptic_swicth_motor_protect_config(struct aw86927 *aw86927,
						      unsigned char addr,
						      unsigned char val)
{
	aw_info("%s enter\n", __func__);
	if (addr == 1) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG2,
				       AW86927_BIT_PWMCFG2_PRCT_MODE_MASK,
				       AW86927_BIT_PWMCFG2_PRCT_MODE_VALID);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG1,
				       AW86927_BIT_PWMCFG1_PRC_EN_MASK,
				       AW86927_BIT_PWMCFG1_PRC_ENABLE);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG3,
				       AW86927_BIT_PWMCFG3_PR_EN_MASK,
				       AW86927_BIT_PWMCFG3_PR_ENABLE);
	} else if (addr == 0) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG2,
				       AW86927_BIT_PWMCFG2_PRCT_MODE_MASK,
				       AW86927_BIT_PWMCFG2_PRCT_MODE_INVALID);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG1,
				       AW86927_BIT_PWMCFG1_PRC_EN_MASK,
				       AW86927_BIT_PWMCFG1_PRC_DISABLE);
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG3,
				       AW86927_BIT_PWMCFG3_PR_EN_MASK,
				       AW86927_BIT_PWMCFG3_PR_DISABLE);
	} else if (addr == AW86927_REG_PWMCFG1) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG1,
				       AW86927_BIT_PWMCFG1_PRCTIME_MASK, val);
	} else if (addr == AW86927_REG_PWMCFG3) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PWMCFG3,
				       AW86927_BIT_PWMCFG3_PRLVL_MASK, val);
	} else if (addr == AW86927_REG_PWMCFG4) {
		aw86927_i2c_write(aw86927, AW86927_REG_PWMCFG4, val);
	}
	return 0;
}

static int aw86927_haptic_auto_bst_enable(struct aw86927 *aw86927,
					  unsigned char flag)
{

	aw86927->auto_boost = flag;

	aw_info("%s enter\n", __func__);
	if (flag) {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_AUTO_BST_MASK,
				       AW86927_BIT_PLAYCFG3_AUTO_BST_ENABLE);
	} else {
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_AUTO_BST_MASK,
				       AW86927_BIT_PLAYCFG3_AUTO_BST_DISABLE);
	}
	return 0;
}

static void aw86927_haptic_set_gain(struct aw86927 *aw86927, unsigned char gain)
{
	unsigned char comp_gain = 0;

	aw_dbg("%s enter!\n", __func__);
	if (aw86927->ram_vbat_comp == AW86927_RAM_VBAT_COMP_ENABLE) {
		aw86927_haptic_get_vbat(aw86927);
		comp_gain = gain * AW_VBAT_REFER / aw86927->vbat;
		if (comp_gain >
		    (128 * AW_VBAT_REFER / AW_VBAT_MIN)) {
			comp_gain = 128 * AW_VBAT_REFER / AW_VBAT_MIN;
			aw_dbg("%s comp gain limit is %d\n", __func__,
				comp_gain);
		}
		aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG2, comp_gain);
	} else {
		aw_dbg("%s: disable compsensation, vbat=%d, vbat_min=%d, vbat_ref=%d",
			 __func__, aw86927->vbat, AW_VBAT_MIN, AW_VBAT_REFER);
		aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG2, gain);
	}

}

static int aw86927_haptic_set_wav_seq(struct aw86927 *aw86927,
				      unsigned char wav, unsigned char seq)
{
	aw_info("%s enter!\n", __func__);
	aw86927_i2c_write(aw86927, AW86927_REG_WAVCFG1 + wav, seq);
	return 0;
}

static int aw86927_haptic_set_wav_loop(struct aw86927 *aw86927,
					unsigned char wav, unsigned char loop)
{
	unsigned char tmp = 0;

	aw_info("%s enter!\n", __func__);
	if (wav % 2) {
		tmp = loop << 0;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_WAVCFG9 + (wav / 2),
				       AW86927_BIT_WAVLOOP_SEQ_EVEN_MASK, tmp);
	} else {
		tmp = loop << 4;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_WAVCFG9 + (wav / 2),
				       AW86927_BIT_WAVLOOP_SEQ_ODD_MASK, tmp);
	}
	return 0;
}

static int aw86927_haptic_get_glb_state(struct aw86927 *aw86927,
					unsigned char *state)
{
	aw_dbg("%s enter!\n", __func__);
	aw86927_i2c_read(aw86927, AW86927_REG_GLBRD5, state);
	return 0;
}

static void aw86927_haptic_play_go(struct aw86927 *aw86927)
{
	aw_dbg("%s enter!\n", __func__);
	aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG4,
				AW86927_BIT_PLAYCFG4_GO_ON);
}

static void aw86927_haptic_set_repeat_wav_seq(struct aw86927 *aw86927,
					      unsigned char seq)
{
	aw_info("%s enter!\n", __func__);
	aw86927_haptic_set_wav_seq(aw86927, 0x00, seq);
	aw86927_haptic_set_wav_loop(aw86927, 0x00,
				    AW86927_BIT_WAVLOOP_INIFINITELY);
}

static int aw86927_haptic_play_mode(struct aw86927 *aw86927,
				    unsigned char play_mode)
{
	aw_dbg("%s enter!\n", __func__);

	switch (play_mode) {
	case AW86927_STANDBY_MODE:
		aw_info("%s: enter standby mode\n", __func__);
		aw86927->play_mode = AW86927_STANDBY_MODE;
		aw86927_haptic_stop(aw86927);
		break;
	case AW86927_RAM_MODE:
		aw_info("%s: enter ram mode\n", __func__);
		aw86927->play_mode = AW86927_RAM_MODE;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_MASK,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_RAM);
		/* bst mode */
		aw86927_haptic_bst_mode_config(aw86927,
					      AW86927_BST_MODE);
		break;
	case AW86927_RAM_LOOP_MODE:
		aw_info("%s: enter ram loop mode\n",
			    __func__);
		aw86927->play_mode = AW86927_RAM_LOOP_MODE;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_MASK,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_RAM);
		/* bst mode */
		aw86927_haptic_bst_mode_config(aw86927,
					      AW86927_BST_MODE_BYPASS);
		break;
	case AW86927_RTP_MODE:
		aw_info("%s: enter rtp mode\n", __func__);
		aw86927->play_mode = AW86927_RTP_MODE;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_MASK,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_RTP);
		/* bst mode */
		aw86927_haptic_bst_mode_config(aw86927,
					       AW86927_BST_MODE);
		break;
	case AW86927_TRIG_MODE:
		aw_info("%s: enter trig mode\n", __func__);
		aw86927->play_mode = AW86927_TRIG_MODE;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_MASK,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_RAM);
		break;
	case AW86927_CONT_MODE:
		aw_info("%s: enter cont mode\n", __func__);
		aw86927->play_mode = AW86927_CONT_MODE;
		aw86927_i2c_write_bits(aw86927, AW86927_REG_PLAYCFG3,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_MASK,
				       AW86927_BIT_PLAYCFG3_PLAY_MODE_CONT);
		/* bst mode */
		aw86927_haptic_bst_mode_config(aw86927,
					       AW86927_BST_MODE_BYPASS);
		break;
	default:
		aw_err("%s: play mode %d error",
			   __func__, play_mode);
		break;
	}
	return 0;
}

static int aw86927_haptic_stop(struct aw86927 *aw86927)
{
	int ret = 0;

	aw_info("%s enter\n", __func__);
	aw86927->play_mode = AW86927_STANDBY_MODE;

	aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG4,
			  AW86927_BIT_PLAYCFG4_STOP_ON);
	ret = aw86927_haptic_wait_enter_standby(aw86927, 40);

	if (ret < 0) {
		aw_err("%s force to enter standby mode!\n",
			   __func__);
		aw86927_force_enter_standby(aw86927);
	}
	return 0;
}

static int aw86927_haptic_get_ram_number(struct aw86927 *aw86927)
{
	unsigned char i = 0;
	unsigned char reg_val = 0;
	unsigned char ram_data[3];
	unsigned int first_wave_addr = 0;

	aw_info("%s enter!\n", __func__);
	if (!aw86927->ram_init) {
		aw_err("%s: ram init faild, ram_num = 0!\n", __func__);
		return -EPERM;
	}

	mutex_lock(&aw86927->lock);
	/* RAMINIT Enable */
	aw86927_haptic_raminit(aw86927, true);
	aw86927_haptic_stop(aw86927);
	aw86927_set_base_addr(aw86927);
	for (i = 0; i < 3; i++) {
		aw86927_read_ram_data(aw86927, &reg_val);
		ram_data[i] = reg_val;
	}
	first_wave_addr = (ram_data[1] << 8 | ram_data[2]);
	aw86927->ram.ram_num =
			(first_wave_addr - aw86927->ram.base_addr - 1) / 4;
	aw_info("%s: ram_version = 0x%02x\n", __func__, ram_data[0]);
	aw_info("%s: first waveform addr = 0x%04x\n", __func__,
		first_wave_addr);
	aw_info("%s: ram_num = %d\n", __func__, aw86927->ram.ram_num);
	/* RAMINIT Disable */
	aw86927_haptic_raminit(aw86927, false);
	mutex_unlock(&aw86927->lock);

	return 0;
}

static void aw86927_calculate_cali_step(struct aw86927 *aw86927)
{
	char f0_cali_lra = 0;
	int f0_cali_step = 0;
	unsigned char reg_val = 0;

	aw_info("%s enter!\n", __func__);
	f0_cali_step = 100000 * ((int)aw86927->f0 -
				 (int)aw86927->info.f0_pre) /
				 ((int)aw86927->f0 * 24);
	aw_info("%s f0_cali_step = %d\n", __func__,
		    f0_cali_step);

	if (f0_cali_step >= 0) { /*f0_cali_step >= 0 */
		if (f0_cali_step % 10 >= 5)
			f0_cali_step = 32 + (f0_cali_step / 10 + 1);
		else
			f0_cali_step = 32 + f0_cali_step / 10;
	} else { /* f0_cali_step < 0 */
		if (f0_cali_step % 10 <= -5)
			f0_cali_step = 32 + (f0_cali_step / 10 - 1);
		else
			f0_cali_step = 32 + f0_cali_step / 10;
	}
	if (f0_cali_step > 31)
		f0_cali_lra = (char)f0_cali_step - 32;
	else
		f0_cali_lra = (char)f0_cali_step + 32;

	aw86927->f0_calib_data = (int)f0_cali_lra;
	aw_info("%s origin trim_lra = 0x%02X, f0_cali_lra = 0x%02X, final f0_calib_data = 0x%02X\n",
		__func__, (reg_val & 0x3f), f0_cali_lra,
		aw86927->f0_calib_data);

}

static int aw86927_haptic_is_within_cali_range(struct aw86927 *aw86927)
{
	unsigned int f0_cali_min = 0;
	unsigned int f0_cali_max = 0;
	int ret = 0;

	aw_info("%s enter!\n", __func__);
	f0_cali_min = aw86927->info.f0_pre *
				(100 - aw86927->info.f0_cali_percen) / 100;
	f0_cali_max = aw86927->info.f0_pre *
				(100 + aw86927->info.f0_cali_percen) / 100;

	dev_info(aw86927->dev, "%s f0_pre = %d, f0_cali_min = %d, f0_cali_max = %d, f0 = %d\n",
		__func__, aw86927->info.f0_pre,
		f0_cali_min, f0_cali_max, aw86927->f0);

	if ((aw86927->f0 < f0_cali_min) || aw86927->f0 > f0_cali_max) {
		aw_err("%s f0 calibration out of range = %d!\n",
			__func__, aw86927->f0);
		ret = -1;
	}
	return ret;
}

static int aw86927_haptic_f0_calibration(struct aw86927 *aw86927)
{
	int ret = 0;

	aw_info("%s enter\n", __func__);

	if (aw86927_haptic_cont_get_f0(aw86927)) {
		aw_err("%s get f0 error, user defafult f0\n", __func__);
	} else {
		/* max and min limit */
		ret = aw86927_haptic_is_within_cali_range(aw86927);
		if (ret < 0)
			return -ERANGE;
		/* calculate cali step */
		aw86927_calculate_cali_step(aw86927);

	}
	aw86927_haptic_upload_lra(aw86927, AW86927_F0_CALI);
	/* restore standby work mode */
	aw86927_haptic_stop(aw86927);
	return ret;
}

/******************************************************
 *
 * sysfs attr
 *
 ******************************************************/

/* return buffer size and availbe size */

/*****************************************************
 *
 * Extern function : parse dts
 *
 *****************************************************/
int aw86927_parse_dt(struct aw86927 *aw86927, struct device *dev,
		     struct device_node *np)
{
	unsigned int val = 0;
	unsigned int trig_config_temp[24] = {
		1, 0, 1, 1, 1, 2, 0, 0,
		1, 0, 0, 1, 0, 2, 0, 0,
		1, 0, 0, 1, 0, 2, 0, 0
	};
	struct qti_hap_config *config = &aw86927->config;
	struct device_node *child_node;
	struct qti_hap_effect *effect;
	int rc = 0, tmp, i = 0, j;
	unsigned int rtp_time[175];

	val = of_property_read_u32(np, "aw86927_vib_mode", &aw86927->info.mode);
	if (val != 0)
		aw_info("%s vib_mode not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_f0_pre",
				   &aw86927->info.f0_pre);
	if (val != 0)
		aw_info("%s vib_f0_pre not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_f0_cali_percen",
				   &aw86927->info.f0_cali_percen);
	if (val != 0)
		aw_info("%s vib_f0_cali_percen not found\n", __func__);

	val = of_property_read_u32(np, "aw86927_vib_cont_drv1_lvl",
				   &aw86927->info.cont_drv1_lvl);
	if (val != 0)
		aw_info("%s vib_cont_drv1_lvl not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_drv2_lvl",
				   &aw86927->info.cont_drv2_lvl);
	if (val != 0)
		aw_info("%s vib_cont_drv2_lvl not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_drv1_time",
				   &aw86927->info.cont_drv1_time);
	if (val != 0)
		aw_info("%s vib_cont_drv1_time not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_drv2_time",
				   &aw86927->info.cont_drv2_time);
	if (val != 0)
		aw_info("%s vib_cont_drv2_time not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_drv_width",
				   &aw86927->info.cont_drv_width);
	if (val != 0)
		aw_info("%s vib_cont_drv_width not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_wait_num",
				   &aw86927->info.cont_wait_num);
	if (val != 0)
		aw_info("%s vib_cont_wait_num not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_brk_time",
				   &aw86927->info.cont_brk_time);
	if (val != 0)
		aw_info("%s vib_cont_brk_time not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_track_margin",
				   &aw86927->info.cont_track_margin);
	if (val != 0)
		aw_info("%s vib_cont_track_margin not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_brk_bst_md",
				   &aw86927->info.brk_bst_md);
	if (val != 0)
		aw_info("%s vib_brk_bst_md not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_tset",
				   &aw86927->info.cont_tset);
	if (val != 0)
		aw_info("%s vib_cont_tset not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_bemf_set",
				   &aw86927->info.cont_bemf_set);
	if (val != 0)
		aw_info("%s vib_cont_bemf_set not found\n",
			    __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_bst_brk_gain",
				   &aw86927->info.cont_bst_brk_gain);
	if (val != 0)
		aw_info("%s vib_cont_bst_brk_gain not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_cont_brk_gain",
				   &aw86927->info.cont_brk_gain);
	if (val != 0)
		aw_info("%s vib_cont_brk_gain not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_d2s_gain",
				   &aw86927->info.d2s_gain);
	if (val != 0)
		aw_info("%s vib_d2s_gain not found\n", __func__);
	val = of_property_read_u32_array(np, "aw86927_vib_trig_config",
					 trig_config_temp,
					 ARRAY_SIZE(trig_config_temp));
	if (val != 0)
		aw_info("%s vib_trig_config not found\n", __func__);
	memcpy(aw86927->info.trig_config, trig_config_temp,
	       sizeof(trig_config_temp));
	val = of_property_read_u32(np, "aw86927_vib_bst_vol_default",
				   &aw86927->info.bst_vol_default);
	if (val != 0)
		aw_info("%s vib_bst_vol_default not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_bst_vol_ram",
				   &aw86927->info.bst_vol_ram);
	if (val != 0)
		aw_info("%s vib_bst_vol_ram not found\n", __func__);
	val = of_property_read_u32(np, "aw86927_vib_bst_vol_rtp",
				   &aw86927->info.bst_vol_rtp);
	if (val != 0)
		aw_info("%s vib_bst_vol_rtp not found\n", __func__);

	val = of_property_read_u32(np, "vib_effect_id_boundary",
				 &aw86927->info.effect_id_boundary);
	if (val != 0)
		aw_info("%s vib_effect_id_boundary not found\n", __func__);
	val = of_property_read_u32(np, "vib_effect_max",
				 &aw86927->info.effect_max);
	if (val != 0)
		aw_info("%s vib_effect_max not found\n", __func__);
	val = of_property_read_u32_array(np, "vib_rtp_time", rtp_time,
				       ARRAY_SIZE(rtp_time));
	if (val != 0)
		aw_info("%s vib_rtp_time not found\n", __func__);
	memcpy(aw86927->info.rtp_time, rtp_time, sizeof(rtp_time));
	config->play_rate_us = HAP_PLAY_RATE_US_DEFAULT;
	rc = of_property_read_u32(np, "play-rate-us", &tmp);
	if (!rc)
	config->play_rate_us = (tmp >= HAP_PLAY_RATE_US_MAX) ?
		HAP_PLAY_RATE_US_MAX : tmp;

	aw86927->constant.pattern = devm_kcalloc(aw86927->dev,
						HAP_WAVEFORM_BUFFER_MAX,
						sizeof(u8), GFP_KERNEL);
	if (!aw86927->constant.pattern)
		return -ENOMEM;

	tmp = of_get_available_child_count(np);
	aw86927->predefined = devm_kcalloc(aw86927->dev, tmp,
					  sizeof(*aw86927->predefined),
					  GFP_KERNEL);
	if (!aw86927->predefined)
		return -ENOMEM;

	aw86927->effects_count = tmp;
	for_each_available_child_of_node(np, child_node) {
		effect = &aw86927->predefined[i++];
		rc = of_property_read_u32(child_node, "qcom,effect-id",
					  &effect->id);
		if (rc != 0)
			aw_info("%s Read mtk,effect-id failed\n", __func__);

		effect->vmax_mv = config->vmax_mv;
		rc = of_property_read_u32(child_node, "qcom,wf-vmax-mv", &tmp);
		if (rc != 0)
			aw_info("%s  Read mtk,wf-vmax-mv failed !\n", __func__);
		else
			effect->vmax_mv = tmp;

		aw_info("%s ---%d effect->vmax_mv =%d\n", __func__, __LINE__,
			effect->vmax_mv);
		rc = of_property_count_elems_of_size(child_node,
						     "qcom,wf-pattern",
						     sizeof(u8));
		if (rc < 0) {
			aw_info("%s Count mtk,wf-pattern property failed !\n",
			       __func__);
		} else if (rc == 0) {
			aw_info("%s mtk,wf-pattern has no data\n", __func__);
		}
		aw_info("%s ---%d\n", __func__, __LINE__);

		effect->pattern_length = rc;
		effect->pattern = devm_kcalloc(aw86927->dev,
					       effect->pattern_length,
					       sizeof(u8), GFP_KERNEL);

		rc = of_property_read_u8_array(child_node, "qcom,wf-pattern",
					       effect->pattern,
					       effect->pattern_length);
		if (rc < 0) {
			aw_info("%s Read mtk,wf-pattern property failed !\n",
			       __func__);
		}

		effect->play_rate_us = config->play_rate_us;
		rc = of_property_read_u32(child_node, "qcom,wf-play-rate-us",
					  &tmp);
		if (rc < 0)
			aw_info("%s Read mtk,wf-play-rate-us failed !\n",
			       __func__);
		else
			effect->play_rate_us = tmp;

		rc = of_property_read_u32(child_node, "qcom,wf-repeat-count",
					  &tmp);
		if (rc < 0) {
			aw_info("%s Read  mtk,wf-repeat-count failed !\n",
			       __func__);
		} else {
			for (j = 0; j < ARRAY_SIZE(wf_repeat); j++)
				if (tmp <= wf_repeat[j])
					break;

			effect->wf_repeat_n = j;
		}

		rc = of_property_read_u32(child_node, "qcom,wf-s-repeat-count",
					  &tmp);
		if (rc < 0) {
			aw_info("%s Read  mtk,wf-s-repeat-count failed !\n",
			       __func__);
		} else {
			for (j = 0; j < ARRAY_SIZE(wf_s_repeat); j++)
				if (tmp <= wf_s_repeat[j])
					break;

			effect->wf_s_repeat_n = j;
		}

		effect->lra_auto_res_disable =
			of_property_read_bool(child_node,
					      "qcom,lra-auto-resonance-disable");

		tmp = of_property_count_elems_of_size(child_node,
						      "qcom,wf-brake-pattern",
						      sizeof(u8));
		if (tmp <= 0)
			continue;

		if (tmp > HAP_BRAKE_PATTERN_MAX) {
			aw_info("%s wf-brake-pattern shouldn't be more than %d bytes\n",
			       __func__, HAP_BRAKE_PATTERN_MAX);
		}

		rc = of_property_read_u8_array(child_node,
					       "qcom,wf-brake-pattern",
					       effect->brake, tmp);
		if (rc < 0) {
			aw_info("%s Failed to get wf-brake-pattern !\n",
			       __func__);
		}

		effect->brake_pattern_length = tmp;
	}

	aw_info("%s aw86927->info.brk_bst_md: %d\n",
		    __func__, aw86927->info.brk_bst_md);
	aw_info("%s aw86927->info.bst_vol_default: %d\n",
		    __func__, aw86927->info.bst_vol_default);
	aw_info("%s aw86927->info.bst_vol_ram: %d\n",
		    __func__, aw86927->info.bst_vol_ram);
	aw_info("%s aw86927->info.bst_vol_rtp: %d\n",
		    __func__, aw86927->info.bst_vol_rtp);

	return 0;
}

static int aw86927_haptic_ram_vbat_comp(struct aw86927 *aw86927, bool flag)
{
	aw_dbg("%s enter!\n", __func__);
	if (flag)
		aw86927->ram_vbat_comp = AW86927_RAM_VBAT_COMP_ENABLE;
	else
		aw86927->ram_vbat_comp = AW86927_RAM_VBAT_COMP_DISABLE;
	return 0;
}

static int aw86927_haptic_effect_strength(struct aw86927 *aw86927)
{
	aw_dbg("%s enter\n", __func__);
	aw_dbg("%s: aw86927->play.vmax_mv =0x%x\n", __func__,
		 aw86927->play.vmax_mv);
#if 0
	switch (aw86927->play.vmax_mv) {
	case AW86927_LIGHT_MAGNITUDE:
		aw86927->level = 0x80;
		break;
	case AW86927_MEDIUM_MAGNITUDE:
		aw86927->level = 0x50;
		break;
	case AW86927_STRONG_MAGNITUDE:
		aw86927->level = 0x30;
		break;
	default:
		break;
	}
#else
	if (aw86927->play.vmax_mv >= 0x7FFF)
		aw86927->level = 0x80; /*128*/
	else if (aw86927->play.vmax_mv <= 0x3FFF)
		aw86927->level = 0x1E; /*30*/
	else
		aw86927->level = (aw86927->play.vmax_mv - 16383) / 128;
	if (aw86927->level < 0x1E)
		aw86927->level = 0x1E; /*30*/
#endif

	aw_info("%s: aw86927->level =0x%x\n", __func__, aw86927->level);
	return 0;
}

static int aw86927_haptic_play_effect_seq(struct aw86927 *aw86927,
					 unsigned char flag)
{
	if (aw86927->effect_id > aw86927->info.effect_id_boundary)
		return 0;

	if (flag) {
		if (aw86927->activate_mode == AW86927_ACTIVATE_RAM_MODE) {
			aw86927_haptic_set_wav_seq(aw86927, 0x00,
						(char)aw86927->effect_id + 1);
			aw86927_haptic_set_wav_seq(aw86927, 0x01, 0x00);
			aw86927_haptic_set_wav_loop(aw86927, 0x00, 0x00);
			aw86927_haptic_play_mode(aw86927, AW86927_RAM_MODE);
			if (aw86927->info.bst_vol_ram <= AW86927_MAX_BST_VO)
				aw86927_haptic_set_bst_vol(aw86927,
						aw86927->info.bst_vol_ram);
			else
				aw86927_haptic_set_bst_vol(aw86927,
							   aw86927->vmax);
			aw86927_haptic_effect_strength(aw86927);
			aw86927_haptic_set_gain(aw86927, aw86927->level);
			aw86927_haptic_play_go(aw86927);
		}
		if (aw86927->activate_mode == AW86927_ACTIVATE_RAM_LOOP_MODE) {
			aw86927_haptic_play_mode(aw86927,
						 AW86927_RAM_LOOP_MODE);
			aw86927_haptic_set_repeat_wav_seq(aw86927,
					(aw86927->info.effect_id_boundary + 1));
			aw86927_haptic_set_gain(aw86927, aw86927->level);
			aw86927_haptic_play_go(aw86927);
		}
	}

	return 0;
}

static int aw86927_container_update(struct aw86927 *aw86927,
				     struct aw86927_container *aw86927_cont)
{
	unsigned int shift = 0;
	int ret = 0;
#ifdef AW_CHECK_RAM_DATA
	int i = 0;
	int len = 0;
	unsigned char ram_data[AW_RAMDATA_RD_BUFFER_SIZE] = {0};
#endif

	aw_info("%s enter\n", __func__);
	mutex_lock(&aw86927->lock);
	aw86927->ram.baseaddr_shift = 2;
	aw86927->ram.ram_shift = 4;
	/* RAMINIT Enable */
	aw86927_haptic_raminit(aw86927, true);
	/* Enter standby mode */
	aw86927_haptic_stop(aw86927);
	/* base addr */
	shift = aw86927->ram.baseaddr_shift;
	aw86927->ram.base_addr =
	    (unsigned int)((aw86927_cont->data[0 + shift] << 8) |
			   (aw86927_cont->data[1 + shift]));
	aw_info("%s: base_addr = %d\n", __func__,
		    aw86927->ram.base_addr);

	aw86927_set_base_addr(aw86927);
	aw86927_set_fifo_addr(aw86927);
	aw86927_get_fifo_addr(aw86927);
	aw86927_write_ram_data(aw86927, aw86927_cont);

#ifdef AW_CHECK_RAM_DATA
	aw86927_set_base_addr(aw86927);
	i = aw86927->ram.ram_shift;
	while (i < aw86927_cont->len) {
		if ((aw86927_cont->len - i) < AW_RAMDATA_RD_BUFFER_SIZE)
			len = aw86927_cont->len - i;
		else
			len = AW_RAMDATA_RD_BUFFER_SIZE;

		aw86927_i2c_reads(aw86927, AW86927_REG_RAMDATA, ram_data, len);
		ret = aw86927_check_ram_data(aw86927, &aw86927_cont->data[i],
					     ram_data, len);

		if (ret < 0)
			break;
		i += len;
	}
	if (ret)
		aw_err("%s: ram data check sum error\n", __func__);
	else
		aw_info("%s: ram data check sum pass\n", __func__);
#endif
	/* RAMINIT Disable */
	aw86927_haptic_raminit(aw86927, false);
	mutex_unlock(&aw86927->lock);
	aw_info("%s exit\n", __func__);

	return ret;
}

static void aw86927_ram_loaded(const struct firmware *cont, void *context)
{
	struct aw86927 *aw86927 = context;
	struct aw86927_container *aw86927_fw;
	int i = 0;
	int ret = 0;
	unsigned short check_sum = 0;

	aw_info("%s enter\n", __func__);
	if (!cont) {
		aw_err("%s: failed to read %s\n", __func__,
			   awinic_ram_name);
		release_firmware(cont);
		return;
	}
	aw_info("%s: loaded %s - size: %zu bytes\n", __func__,
		    awinic_ram_name, cont ? cont->size : 0);
/*
 *	for(i=0; i < cont->size; i++) {
 *		aw_info("%s: addr: 0x%04x, data: 0x%02X\n",
 *			__func__, i, *(cont->data+i));
 *	}
 */
	/* check sum */
	for (i = 2; i < cont->size; i++)
		check_sum += cont->data[i];
	if (check_sum !=
	    (unsigned short)((cont->data[0] << 8) | (cont->data[1]))) {
		aw_err("%s: check sum err: check_sum=0x%04x\n", __func__,
			check_sum);
		release_firmware(cont);
		return;
	}
	aw_info("%s: check sum pass: 0x%04x\n",  __func__, check_sum);
	aw86927->ram.check_sum = check_sum;

	/* aw86927 ram update less then 128kB */
	aw86927_fw = kzalloc(cont->size + sizeof(int), GFP_KERNEL);
	if (!aw86927_fw) {
		release_firmware(cont);
		aw_err("%s: Error allocating memory\n",
			   __func__);
		return;
	}
	aw86927_fw->len = cont->size;
	memcpy(aw86927_fw->data, cont->data, cont->size);
	release_firmware(cont);
	ret = aw86927_container_update(aw86927, aw86927_fw);
	if (ret) {
		aw_err("%s: ram firmware update failed!\n",
			   __func__);
	} else {
		aw86927->ram_init = 1;
		aw86927_trig_config(aw86927);
		aw86927_haptic_get_ram_number(aw86927);
		aw_info("%s: ram firmware update complete!\n",
			    __func__);
	}
	aw86927->ram.len = aw86927_fw->len - aw86927->ram.ram_shift;
	kfree(aw86927_fw);
}

static int aw86927_ram_update(struct aw86927 *aw86927)
{
	aw86927->ram_init = 0;
	aw86927->rtp_init = 0;
	return request_firmware_nowait(THIS_MODULE, FW_ACTION_UEVENT,
				       awinic_ram_name, aw86927->dev,
				       GFP_KERNEL, aw86927, aw86927_ram_loaded);
}

#ifdef AW_RAM_UPDATE_DELAY
static void aw86927_ram_work_routine(struct work_struct *work)
{
	struct aw86927 *aw86927 =
	    container_of(work, struct aw86927, ram_work.work);

	aw_info("%s enter\n", __func__);

	aw86927_ram_update(aw86927);

}
#endif

static int aw86927_haptic_rtp_play(struct aw86927 *aw86927)
{

	unsigned int buf_len = 0;

	aw_info("%s enter\n", __func__);
	cpu_latency_qos_add_request(&pm_qos_req_vb, PM_QOS_VALUE_VB);
	aw86927->rtp_cnt = 0;
	disable_irq(aw86927->i2c->irq);
	while ((!aw86927_haptic_rtp_get_fifo_afs(aw86927)) &&
		(aw86927->play_mode == AW86927_RTP_MODE) &&
		!atomic_read(&aw86927->exit_in_rtp_loop)) {
		if ((aw86927_rtp->len - aw86927->rtp_cnt) <
		(aw86927->ram.base_addr >> 2)) {
			buf_len = aw86927_rtp->len - aw86927->rtp_cnt;
		} else {
			buf_len = (aw86927->ram.base_addr >> 2);
		}
		aw86927_i2c_writes(aw86927, AW86927_REG_RTPDATA,
				  &aw86927_rtp->data[aw86927->rtp_cnt],
				  buf_len);
		aw86927->rtp_cnt += buf_len;
		if (aw86927->rtp_cnt == aw86927_rtp->len) {
			aw86927->rtp_cnt = 0;
			aw86927_haptic_set_rtp_aei(aw86927, false);
			break;
		}
	}
	enable_irq(aw86927->i2c->irq);
	if (aw86927->play_mode == AW86927_RTP_MODE &&
		!atomic_read(&aw86927->exit_in_rtp_loop)){
		aw86927_haptic_set_rtp_aei(aw86927, true);
	}
	aw_info("%s: exit\n", __func__);
	cpu_latency_qos_remove_request(&pm_qos_req_vb);
	return 0;
}

static void aw86927_rtp_work_routine(struct work_struct *work)
{
	bool rtp_work_flag = false;
	unsigned char reg_val = 0;
	unsigned int cnt = 200;
	const struct firmware *rtp_file;
	int ret = -1;

	struct aw86927 *aw86927 = container_of(work, struct aw86927, rtp_work);

	if ((aw86927->effect_id < aw86927->info.effect_id_boundary) &&
	    (aw86927->effect_id > aw86927->info.effect_max))
		return;

	aw_info("%s: effect_id = %d state=%d activate_mode = %d\n", __func__,
		aw86927->effect_id, aw86927->state, aw86927->activate_mode);
	mutex_lock(&aw86927->lock);
	aw86927_haptic_upload_lra(aw86927, AW86927_OSC_CALI);
	aw86927_haptic_set_rtp_aei(aw86927, false);
	aw86927_interrupt_clear(aw86927);
	/* wait for irq to exit */
	atomic_set(&aw86927->exit_in_rtp_loop, 1);
	while (atomic_read(&aw86927->is_in_rtp_loop)) {
		aw_info("%s  goint to waiting irq exit\n", __func__);
		mutex_unlock(&aw86927->lock);
		ret = wait_event_interruptible(aw86927->wait_q,
				atomic_read(&aw86927->is_in_rtp_loop) == 0);
		aw_info("%s  wakeup\n", __func__);
		mutex_lock(&aw86927->lock);
		if (ret == -ERESTARTSYS) {
			atomic_set(&aw86927->exit_in_rtp_loop, 0);
			wake_up_interruptible(&aw86927->stop_wait_q);
			mutex_unlock(&aw86927->lock);
			aw_err("%s wake up by signal return erro\n", __func__);
			return;
		}
	}

	atomic_set(&aw86927->exit_in_rtp_loop, 0);
	wake_up_interruptible(&aw86927->stop_wait_q);

	aw86927_haptic_stop(aw86927);
	/* The size of the FIFO comes with the RAM firmware */
	if (aw86927->state && aw86927->ram_init) {
		pm_stay_awake(aw86927->dev);
		/* boost voltage */
		if (aw86927->info.bst_vol_ram <= AW86927_MAX_BST_VO)
			aw86927_haptic_set_bst_vol(aw86927,
						aw86927->info.bst_vol_rtp);
		else
			aw86927_haptic_set_bst_vol(aw86927, aw86927->vmax);
		/* gain */
		aw86927_haptic_ram_vbat_comp(aw86927, false);
		aw86927_haptic_effect_strength(aw86927);
		aw86927_haptic_set_gain(aw86927, aw86927->level);
		aw86927->rtp_init = 0;
		aw86927->rtp_file_num = aw86927->effect_id -
				aw86927->info.effect_id_boundary;
		aw_info("%s: aw86927->rtp_file_num =%d\n", __func__,
		       aw86927->rtp_file_num);
		if (aw86927->rtp_file_num < 0)
			aw86927->rtp_file_num = 0;
		if (aw86927->rtp_file_num > (awinic_rtp_name_len - 1))
			aw86927->rtp_file_num = awinic_rtp_name_len - 1;
		aw86927->rtp_routine_on = 1;
		/* fw loaded */
		ret = request_firmware(&rtp_file,
				awinic_rtp_name[aw86927->rtp_file_num],
				aw86927->dev);
		if (ret < 0) {
			aw_err("%s: failed to read %s\n", __func__,
				awinic_rtp_name[aw86927->rtp_file_num]);
			aw86927->rtp_routine_on = 0;
			pm_relax(aw86927->dev);
			mutex_unlock(&aw86927->lock);
			return;
		}
		vfree(aw86927_rtp);
		aw86927_rtp = vmalloc(rtp_file->size + sizeof(int));
		if (!aw86927_rtp) {
			release_firmware(rtp_file);
			aw_err("%s: error allocating memory\n",
			       __func__);
			aw86927->rtp_routine_on = 0;
			pm_relax(aw86927->dev);
			mutex_unlock(&aw86927->lock);
			return;
		}
		aw86927_rtp->len = rtp_file->size;
		aw_info("%s: rtp file:[%s] size = %dbytes\n",
			__func__,
			awinic_rtp_name[aw86927->rtp_file_num],
			aw86927_rtp->len);
		memcpy(aw86927_rtp->data, rtp_file->data,
		       rtp_file->size);
		release_firmware(rtp_file);
		aw86927->rtp_init = 1;
		/* rtp mode config */
		aw86927_haptic_play_mode(aw86927, AW86927_RTP_MODE);
		/* haptic go */
		aw86927_haptic_play_go(aw86927);
		usleep_range(2000, 2500);
		while (cnt) {
			aw86927_haptic_get_glb_state(aw86927, &reg_val);
			if ((reg_val & 0x0f) ==
			     AW86927_BIT_GLBRD5_STATE_RTP_GO) {
				cnt = 0;
				rtp_work_flag = true;
				aw_info("%s RTP_GO! glb_state=0x08\n",
					__func__);
			} else {
				cnt--;
				aw_dbg("%s wait for RTP_GO, glb_state=0x%02X\n",
					 __func__, reg_val);
			}
			usleep_range(2000, 2500);
		}
		if (rtp_work_flag) {
			aw86927_haptic_rtp_play(aw86927);
		} else {
			/* enter standby mode */
			aw86927_haptic_stop(aw86927);
			pm_relax(aw86927->dev);
			aw_err("%s failed to enter RTP_GO status!\n", __func__);
		}
		aw86927->rtp_routine_on = 0;
	} else {
		aw86927->rtp_cnt = 0;
		aw86927->rtp_init = 0;
		pm_relax(aw86927->dev);
	}
	mutex_unlock(&aw86927->lock);
}

static enum hrtimer_restart aw86927_vibrator_timer_func(struct hrtimer *timer)
{
	struct aw86927 *aw86927 = container_of(timer, struct aw86927, timer);

	aw_info("%s enter\n", __func__);

	aw86927->state = 0;
	queue_work(aw86927->work_queue, &aw86927->vibrator_work);

	return HRTIMER_NORESTART;
}

static void aw86927_vibrator_work_routine(struct work_struct *work)
{
	struct aw86927 *aw86927 = container_of(work, struct aw86927,
					       vibrator_work);

	aw_dbg("%s enter\n", __func__);
	aw_info("%s: effect_id = %d state=%d activate_mode = %d duration = %d\n",
		__func__,
		aw86927->effect_id, aw86927->state, aw86927->activate_mode,
		aw86927->duration);
	mutex_lock(&aw86927->lock);
	aw86927_haptic_upload_lra(aw86927, AW86927_F0_CALI);
	aw86927_haptic_stop(aw86927);
	if (aw86927->state) {
		if (aw86927->activate_mode ==
		    AW86927_ACTIVATE_RAM_MODE) {
			aw86927_haptic_ram_vbat_comp(aw86927, false);
			aw86927_haptic_play_effect_seq(aw86927, true);
		} else if (aw86927->activate_mode ==
			   AW86927_ACTIVATE_RAM_LOOP_MODE) {
			aw86927->level = 0x80;
			aw86927_haptic_ram_vbat_comp(aw86927, true);
			aw86927_haptic_play_effect_seq(aw86927, true);
			hrtimer_start(&aw86927->timer,
				      ktime_set(aw86927->duration / 1000,
						(aw86927->duration % 1000) *
						1000000), HRTIMER_MODE_REL);
		} else if (aw86927->activate_mode ==
			   AW86927_ACTIVATE_CONT_MODE) {
			aw86927_haptic_cont_play(aw86927);
			hrtimer_start(&aw86927->timer,
				      ktime_set(aw86927->duration / 1000,
						(aw86927->duration % 1000) *
						1000000), HRTIMER_MODE_REL);
		} else {
			/*other mode */
		}
	}
	mutex_unlock(&aw86927->lock);
}

irqreturn_t aw86927_irq(int irq, void *data)
{
	struct aw86927 *aw86927 = data;
	unsigned char glb_state_val = 0;
	unsigned char reg_val = 0;
	unsigned int buf_len = 0;
	unsigned int period_size = aw86927->ram.base_addr >> 2;
	int ret = 0;

	atomic_set(&aw86927->is_in_rtp_loop, 1);
	aw_info("%s enter\n", __func__);
	ret = aw86927_get_irq_state(aw86927);
	if (ret < 0) {
		atomic_set(&aw86927->is_in_rtp_loop, 0);
		wake_up_interruptible(&aw86927->wait_q);
		return IRQ_HANDLED;
	}
	/* Also set when the playback is done */
	if (ret & AW86927_SYSINT_ERROR) {
		aw86927->rtp_routine_on = 0;
		pm_relax(aw86927->dev);
	}
	if ((ret & AW86927_SYSINT_FF_AEI) && aw86927->rtp_init) {
		aw_dbg("%s: aw86927 rtp fifo almost empty\n", __func__);
		while ((!aw86927_haptic_rtp_get_fifo_afs(aw86927)) &&
			(aw86927->play_mode == AW86927_RTP_MODE) &&
			!atomic_read(&aw86927->exit_in_rtp_loop)) {
			mutex_lock(&aw86927->rtp_lock);
			if (!aw86927_rtp) {
				aw_info("%s:aw86927_rtp is null, break!\n",
					__func__);
				mutex_unlock(&aw86927->rtp_lock);
				break;
			}
			if ((aw86927_rtp->len - aw86927->rtp_cnt) <
			    period_size) {
				buf_len = aw86927_rtp->len -
						aw86927->rtp_cnt;
			} else {
				buf_len = period_size;
			}
			aw86927_i2c_writes(aw86927,
					AW86927_REG_RTPDATA,
					&aw86927_rtp->
					data[aw86927->rtp_cnt],
					buf_len);
			aw86927->rtp_cnt += buf_len;
			aw86927_haptic_get_glb_state(aw86927,
						     &glb_state_val);
			if ((glb_state_val & 0x0f) == 0) {
				if (aw86927->rtp_cnt !=
				    aw86927_rtp->len)
					aw_err("%s: rtp play suspend!\n",
						__func__);
				else
					aw_info("%s: rtp update complete!\n",
						__func__);
				aw86927->rtp_routine_on = 0;
				aw86927_haptic_set_rtp_aei(aw86927,
							   false);
				aw86927->rtp_cnt = 0;
				aw86927->rtp_init = 0;
				pm_relax(aw86927->dev);
				mutex_unlock(&aw86927->rtp_lock);
				break;
			}
			mutex_unlock(&aw86927->rtp_lock);
		}

	}

	if (ret & AW86927_SYSINT_FF_AFI)
		aw_info("%s: aw86927 rtp mode fifo almost full!\n", __func__);

	if (aw86927->play_mode != AW86927_RTP_MODE ||
	    atomic_read(&aw86927->exit_in_rtp_loop))
		aw86927_haptic_set_rtp_aei(aw86927, false);

	aw86927_i2c_read(aw86927, AW86927_REG_SYSINT, &reg_val);
	aw_dbg("%s: reg SYSINT=0x%x\n", __func__, reg_val);
	aw86927_i2c_read(aw86927, AW86927_REG_SYSST, &reg_val);
	aw_dbg("%s: reg SYSST=0x%x\n", __func__, reg_val);
	atomic_set(&aw86927->is_in_rtp_loop, 0);
	wake_up_interruptible(&aw86927->wait_q);
	aw_info("%s exit\n", __func__);

	return IRQ_HANDLED;
}

int aw86927_vibrator_init(struct aw86927 *aw86927)
{

	aw_info("%s enter\n", __func__);

	hrtimer_setup(&aw86927->timer, aw86927_vibrator_timer_func, CLOCK_MONOTONIC,
		      HRTIMER_MODE_REL);
	INIT_WORK(&aw86927->vibrator_work, aw86927_vibrator_work_routine);
	INIT_WORK(&aw86927->rtp_work, aw86927_rtp_work_routine);
	mutex_init(&aw86927->lock);
	mutex_init(&aw86927->rtp_lock);
	atomic_set(&aw86927->is_in_rtp_loop, 0);
	atomic_set(&aw86927->exit_in_rtp_loop, 0);
	atomic_set(&aw86927->is_in_write_loop, 0);
	init_waitqueue_head(&aw86927->wait_q);
	init_waitqueue_head(&aw86927->stop_wait_q);
	return 0;
}

int aw86927_haptic_init(struct aw86927 *aw86927)
{
	aw_info("%s enter\n", __func__);

	mutex_lock(&aw86927->lock);
	aw86927_vibrate_params_init(aw86927);
	aw86927_haptic_play_mode(aw86927, AW86927_STANDBY_MODE);
	aw86927_haptic_set_pwm(aw86927, AW86927_PWM_24K);
	aw86927_haptic_misc_para_init(aw86927);
	aw86927_haptic_set_bst_vol(aw86927, aw86927->vmax);
	aw86927_haptic_set_bst_peak_cur(aw86927, AW86927_DEFAULT_PEAKCUR);
	aw86927_haptic_swicth_motor_protect_config(aw86927, AW_PROTECT_EN, AW_PROTECT_VAL);
	aw86927_haptic_auto_bst_enable(aw86927, false);
	aw86927_haptic_auto_break_mode(aw86927, false);
	aw86927_haptic_vbat_mode_config(aw86927, AW86927_VBAT_SW_ADJUST_MODE);
	mutex_unlock(&aw86927->lock);
	/* f0 calibration */
#ifndef USE_CONT_F0_CALI
	mutex_lock(&aw86927->lock);
	aw86927_haptic_upload_lra(aw86927, AW86927_WRITE_ZERO);
	aw86927_haptic_f0_calibration(aw86927);
	mutex_unlock(&aw86927->lock);
#endif

	return 0;

}

int aw86927_ram_init(struct aw86927 *aw86927)
{
#ifdef AW_RAM_UPDATE_DELAY
	int ram_timer_val = 5000;

	aw_info("%s enter\n", __func__);
	INIT_DELAYED_WORK(&aw86927->ram_work, aw86927_ram_work_routine);
	queue_delayed_work(aw86927->work_queue, &aw86927->ram_work,
			   msecs_to_jiffies(ram_timer_val));
#else
	aw86927_ram_update(aw86927);
#endif
	return 0;
}

int aw86927_haptics_upload_effect(struct input_dev *dev,
					struct ff_effect *effect,
					struct ff_effect *old)
{
	struct aw86927 *aw86927 = input_get_drvdata(dev);
	struct qti_hap_play_info *play = &aw86927->play;
	s16 data[CUSTOM_DATA_LEN];
	ktime_t rem;
	s64 time_us;
	int ret;

	/*for osc calibration*/
	if (aw86927->osc_cali_run != 0)
		return 0;

	if (hrtimer_active(&aw86927->timer)) {
		rem = hrtimer_get_remaining(&aw86927->timer);
		time_us = ktime_to_us(rem);
		if (time_us > 0) {
			if (time_us > 50000)
				time_us = 50000;
			aw_info("waiting for playing clear sequence: %lld us\n",
				time_us);
			usleep_range(time_us, time_us + 100);
		}
	}
	aw_dbg("%s: effect->type=0x%x,FF_CONSTANT=0x%x,FF_PERIODIC=0x%x\n",
		__func__, effect->type, FF_CONSTANT, FF_PERIODIC);
	aw86927->effect_type = effect->type;
	 mutex_lock(&aw86927->lock);
	 while (atomic_read(&aw86927->exit_in_rtp_loop)) {
		aw_info("%s  goint to waiting rtp  exit\n", __func__);
		mutex_unlock(&aw86927->lock);
		ret = wait_event_interruptible(aw86927->stop_wait_q,
				atomic_read(&aw86927->exit_in_rtp_loop) == 0);
		aw_info("%s wakeup\n", __func__);
		if (ret == -ERESTARTSYS) {
			aw_err("%s wake up by signal return erro\n", __func__);
			return ret;
		}
		mutex_lock(&aw86927->lock);
	 }

	if (aw86927->effect_type == FF_CONSTANT) {
		aw_dbg("%s: effect_type is  FF_CONSTANT!\n", __func__);
		/*cont mode set duration */
		aw86927->duration = effect->replay.length;
		aw86927->activate_mode = AW86927_ACTIVATE_RAM_LOOP_MODE;
		aw86927->effect_id = aw86927->info.effect_id_boundary;

	} else if (aw86927->effect_type == FF_PERIODIC) {
		if (aw86927->effects_count == 0) {
			mutex_unlock(&aw86927->lock);
			return -EINVAL;
		}

		aw_dbg("%s: effect_type is  FF_PERIODIC!\n", __func__);
		if (copy_from_user(data, effect->u.periodic.custom_data,
				   sizeof(s16) * CUSTOM_DATA_LEN)) {
			mutex_unlock(&aw86927->lock);
			return -EFAULT;
		}

		aw86927->effect_id = data[0];
		aw_dbg("%s: aw86927->effect_id =%d\n",
			 __func__, aw86927->effect_id);
		play->vmax_mv = effect->u.periodic.magnitude; /*vmax level*/

		if (aw86927->effect_id < 0 ||
			aw86927->effect_id > aw86927->info.effect_max ||
			aw86927->effect_id >= ARRAY_SIZE(aw86927->info.rtp_time) ||
			(aw86927->effect_id < aw86927->info.effect_id_boundary &&
			 aw86927->effect_id >= aw86927->effects_count)) {
			mutex_unlock(&aw86927->lock);
			return 0;
		}

		if (aw86927->effect_id < aw86927->info.effect_id_boundary) {
			aw86927->activate_mode = AW86927_ACTIVATE_RAM_MODE;
			aw_dbg("%s: aw86927->effect_id=%d , aw86927->activate_mode = %d\n",
				__func__, aw86927->effect_id,
				aw86927->activate_mode);
			/*second data*/
			data[1] = aw86927->predefined[aw86927->effect_id].play_rate_us/1000000;
			/*millisecond data*/
			data[2] = aw86927->predefined[aw86927->effect_id].play_rate_us/1000;
		}
		if (aw86927->effect_id >= aw86927->info.effect_id_boundary) {
			aw86927->activate_mode = AW86927_ACTIVATE_RTP_MODE;
			aw_dbg("%s: aw86927->effect_id=%d , aw86927->activate_mode = %d\n",
				__func__, aw86927->effect_id,
				aw86927->activate_mode);
			/*second data*/
			data[1] = aw86927->info.rtp_time[aw86927->effect_id]/1000;
			/*millisecond data*/
			data[2] = aw86927->info.rtp_time[aw86927->effect_id];
		}

		if (copy_to_user(effect->u.periodic.custom_data, data,
			sizeof(s16) * CUSTOM_DATA_LEN)) {
			mutex_unlock(&aw86927->lock);
			return -EFAULT;
		}

	} else {
		aw_err("%s Unsupported effect type: %d\n", __func__,
		       effect->type);
	}
	mutex_unlock(&aw86927->lock);
	return 0;
}

int aw86927_haptics_playback(struct input_dev *dev, int effect_id,
				   int val)
{
	struct aw86927 *aw86927 = input_get_drvdata(dev);
	int rc = 0;

	aw_dbg("%s: effect_id=%d , activate_mode = %d val = %d\n",
		__func__, aw86927->effect_id, aw86927->activate_mode, val);
	/*for osc calibration*/
	if (aw86927->osc_cali_run != 0)
		return 0;

	if (val > 0)
		aw86927->state = 1;
	if (val <= 0)
		aw86927->state = 0;
	hrtimer_cancel(&aw86927->timer);

	if (aw86927->effect_type == FF_CONSTANT &&
		aw86927->activate_mode ==
			AW86927_ACTIVATE_RAM_LOOP_MODE) {
		aw_dbg("%s: enter cont_mode\n", __func__);
		queue_work(aw86927->work_queue, &aw86927->vibrator_work);
	} else if (aw86927->effect_type == FF_PERIODIC &&
		aw86927->activate_mode == AW86927_ACTIVATE_RAM_MODE) {
		aw_dbg("%s: enter  ram_mode\n", __func__);
		queue_work(aw86927->work_queue, &aw86927->vibrator_work);
	} else if ((aw86927->effect_type == FF_PERIODIC) &&
		aw86927->activate_mode == AW86927_ACTIVATE_RTP_MODE) {
		aw_dbg("%s: enter  rtp_mode\n", __func__);
		queue_work(aw86927->work_queue, &aw86927->rtp_work);
		/*if we are in the play mode, force to exit*/
		if (val == 0) {
			atomic_set(&aw86927->exit_in_rtp_loop, 1);
			wake_up_interruptible(&aw86927->stop_wait_q);
		}
	} else {
		/*other mode */
	}

	return rc;
}

int aw86927_haptics_erase(struct input_dev *dev, int effect_id)
{
	struct aw86927 *aw86927 = input_get_drvdata(dev);
	int rc = 0;

	/*for osc calibration*/
	if (aw86927->osc_cali_run != 0)
		return 0;

	aw_dbg("%s: enter\n", __func__);
	aw86927->effect_type = 0;
	aw86927->duration = 0;
	return rc;
}

void aw86927_haptics_set_gain_work_routine(struct work_struct *work)
{
	unsigned char comp_level = 0;
	struct aw86927 *aw86927 =
	    container_of(work, struct aw86927, set_gain_work);

	if (aw86927->new_gain >= 0x7FFF)
		aw86927->level = 0x80;	/*128 */
	else if (aw86927->new_gain <= 0x3FFF)
		aw86927->level = 0x1E;	/*30 */
	else
		aw86927->level = (aw86927->new_gain - 16383) / 128;

	if (aw86927->level < 0x1E)
		aw86927->level = 0x1E;	/*30 */
	aw_info("%s: set_gain queue work, new_gain = %x level = %x\n",
		__func__, aw86927->new_gain, aw86927->level);

	if (aw86927->ram_vbat_comp == AW86927_RAM_VBAT_COMP_ENABLE
		&& aw86927->vbat) {
		aw_dbg("%s: ref %d vbat %d ", __func__, AW_VBAT_REFER,
				aw86927->vbat);
		comp_level = aw86927->level * AW_VBAT_REFER / aw86927->vbat;
		if (comp_level > (128 * AW_VBAT_REFER / AW_VBAT_MIN)) {
			comp_level = 128 * AW_VBAT_REFER / AW_VBAT_MIN;
			aw_dbg("%s: comp level limit is %d ",
				 __func__, comp_level);
		}
		aw_info("%s: enable vbat comp, level = %x comp level = %x",
			__func__, aw86927->level, comp_level);
		aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG2, comp_level);
	} else {
		aw_dbg("%s: disable compsensation, vbat=%d, vbat_min=%d, vbat_ref=%d",
			 __func__, aw86927->vbat, AW_VBAT_MIN, AW_VBAT_REFER);
		aw86927_i2c_write(aw86927, AW86927_REG_PLAYCFG2,
				  aw86927->level);
	}
}

void aw86927_haptics_set_gain(struct input_dev *dev, u16 gain)
{
	struct aw86927 *aw86927 = input_get_drvdata(dev);

	aw_dbg("%s enter\n", __func__);
	aw86927->new_gain = gain;
	queue_work(aw86927->work_queue, &aw86927->set_gain_work);
}
