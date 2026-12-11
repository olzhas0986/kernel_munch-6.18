// SPDX-License-Identifier: GPL-2.0-only
/*
 * Awinic AW86927 haptic driver of Xiaomi's kernel: the probe, rewritten for
 * this kernel and this chip only. The playback is in aw86927.c.
 *
 * Copyright (c) 2020 AWINIC Technology CO., LTD
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/workqueue.h>

#include "aw_haptic.h"
#include "aw86927.h"
#include "aw_config.h"

#define AW86927_CHIP_ID_REG		0x57
#define AW86927_SOFT_RESET_REG		0x00
#define AW86927_SOFT_RESET		0xaa

char *awinic_ram_name = "aw8697_haptic.bin";

/* Effects from vib_effect_id_boundary on are streamed from these files */
char awinic_rtp_name[][AWINIC_RTP_NAME_MAX] = {
	{"aw8697_rtp_1.bin"}, /*8*/
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	/*{"aw8697_rtp_1.bin"},*/
	/*{"aw8697_rtp_1.bin"},*/
	{"AcousticGuitar_RTP.bin"}, /*21*/
	{"Blues_RTP.bin"},
	{"Candy_RTP.bin"},
	{"Carousel_RTP.bin"},
	{"Celesta_RTP.bin"},
	{"Childhood_RTP.bin"},
	{"Country_RTP.bin"},
	{"Cowboy_RTP.bin"},
	{"Echo_RTP.bin"},
	{"Fairyland_RTP.bin"},
	{"Fantasy_RTP.bin"},
	{"Field_Trip_RTP.bin"},
	{"Glee_RTP.bin"},
	{"Glockenspiel_RTP.bin"},
	{"Ice_Latte_RTP.bin"},
	{"Kung_Fu_RTP.bin"},
	{"Leisure_RTP.bin"},
	{"Lollipop_RTP.bin"},
	{"MiMix2_RTP.bin"},
	{"Mi_RTP.bin"},
	{"MiHouse_RTP.bin"},
	{"MiJazz_RTP.bin"},
	{"MiRemix_RTP.bin"},
	{"Mountain_Spring_RTP.bin"},
	{"Orange_RTP.bin"},
	{"Raindrops_RTP.bin"},
	{"Space_Age_RTP.bin"},
	{"ToyRobot_RTP.bin"},
	{"Vigor_RTP.bin"},
	{"Bottle_RTP.bin"},
	{"Bubble_RTP.bin"},
	{"Bullfrog_RTP.bin"},
	{"Burst_RTP.bin"},
	{"Chirp_RTP.bin"},
	{"Clank_RTP.bin"},
	{"Crystal_RTP.bin"},
	{"FadeIn_RTP.bin"},
	{"FadeOut_RTP.bin"},
	{"Flute_RTP.bin"},
	{"Fresh_RTP.bin"},
	{"Frog_RTP.bin"},
	{"Guitar_RTP.bin"},
	{"Harp_RTP.bin"},
	{"IncomingMessage_RTP.bin"},
	{"MessageSent_RTP.bin"},
	{"Moment_RTP.bin"},
	{"NotificationXylophone_RTP.bin"},
	{"Potion_RTP.bin"},
	{"Radar_RTP.bin"},
	{"Spring_RTP.bin"},
	{"Swoosh_RTP.bin"}, /*71*/
	{"Gesture_UpSlide_RTP.bin"},
	{"FOD_Motion_Planet_RTP.bin"},
	{"Charge_Wire_RTP.bin"},
	{"Charge_Wireless_RTP.bin"},
	{"Unlock_Failed_RTP.bin"},
	{"FOD_Motion1_RTP.bin"},
	{"FOD_Motion2_RTP.bin"},
	{"FOD_Motion3_RTP.bin"},
	{"FOD_Motion4_RTP.bin"},
	{"FOD_Motion_Aurora_RTP.bin"},
	{"FaceID_Wrong2_RTP.bin"}, /*82*/
	{"uninstall_animation_rtp.bin"},
	{"uninstall_dialog_rtp.bin"},
	{"screenshot_rtp.bin"},
	{"lockscreen_camera_entry_rtp.bin"},
	{"launcher_edit_rtp.bin"},
	{"launcher_icon_selection_rtp.bin"},
	{"taskcard_remove_rtp.bin"},
	{"task_cleanall_rtp.bin"},
	{"new_iconfolder_rtp.bin"},
	{"notification_remove_rtp.bin"},
	{"notification_cleanall_rtp.bin"},
	{"notification_setting_rtp.bin"},
	{"game_turbo_rtp.bin"},
	{"NFC_card_rtp.bin"},
	{"wakeup_voice_assistant_rtp.bin"},
	{"NFC_card_slow_rtp.bin"},
	{"aw8697_rtp_1.bin"}, /*99*/
	{"aw8697_rtp_1.bin"}, /*100*/
	{"offline_countdown_RTP.bin"},
	{"scene_bomb_injury_RTP.bin"},
	{"scene_bomb_RTP.bin"}, /*103*/
	{"door_open_RTP.bin"},
	{"aw8697_rtp_1.bin"},
	{"scene_step_RTP.bin"}, /*106*/
	{"crawl_RTP.bin"},
	{"scope_on_RTP.bin"},
	{"scope_off_RTP.bin"},
	{"magazine_quick_RTP.bin"},
	{"grenade_RTP.bin"},
	{"scene_getshot_RTP.bin"}, /*112*/
	{"grenade_explosion_RTP.bin"},
	{"punch_RTP.bin"},
	{"pan_RTP.bin"},
	{"bandage_RTP.bin"},
	{"aw8697_rtp_1.bin"},
	{"scene_jump_RTP.bin"},
	{"vehicle_plane_RTP.bin"}, /*119*/
	{"scene_openparachute_RTP.bin"}, /*120*/
	{"scene_closeparachute_RTP.bin"}, /*121*/
	{"vehicle_collision_RTP.bin"},
	{"vehicle_buggy_RTP.bin"}, /*123*/
	{"vehicle_dacia_RTP.bin"}, /*124*/
	{"vehicle_moto_RTP.bin"}, /*125*/
	{"firearms_akm_RTP.bin"}, /*126*/
	{"firearms_m16a4_RTP.bin"}, /*127*/
	{"aw8697_rtp_1.bin"},
	{"firearms_awm_RTP.bin"}, /*129*/
	{"firearms_mini14_RTP.bin"}, /*130*/
	{"firearms_vss_RTP.bin"}, /*131*/
	{"firearms_qbz_RTP.bin"}, /*132*/
	{"firearms_ump9_RTP.bin"}, /*133*/
	{"firearms_dp28_RTP.bin"}, /*134*/
	{"firearms_s1897_RTP.bin"}, /*135*/
	{"aw8697_rtp_1.bin"},
	{"firearms_p18c_RTP.bin"}, /*137*/
	{"aw8697_rtp_1.bin"},
	{"aw8697_rtp_1.bin"},
	{"CFM_KillOne_RTP.bin"},
	{"CFM_Headshot_RTP.bin"}, /*141*/
	{"CFM_MultiKill_RTP.bin"},
	{"CFM_KillOne_Strong_RTP.bin"},
	{"CFM_Headshot_Strong_RTP.bin"},
	{"CFM_MultiKill_Strong_RTP.bin"},
	{"CFM_Weapon_Grenade_Explode_RTP.bin"},
	{"CFM_Weapon_Grenade_KillOne_RTP.bin"},
	{"CFM_ImpactFlesh_Normal_RTP.bin"},
	{"CFM_Weapon_C4_Installed_RTP.bin"},
	{"CFM_Hero_Appear_RTP.bin"},
	{"CFM_UI_Reward_OpenBox_RTP.bin"},
	{"CFM_UI_Reward_Task_RTP.bin"},
	{"CFM_Weapon_BLT_Shoot_RTP.bin"}, /*153*/
	{"Atlantis_RTP.bin"},
	{"DigitalUniverse_RTP.bin"},
	{"Reveries_RTP.bin"},
	{"FOD_Motion_Triang_RTP.bin"},
	{"FOD_Motion_Flare_RTP.bin"},
	{"FOD_Motion_Ripple_RTP.bin"},
	{"FOD_Motion_Spiral_RTP.bin"},
	{"gamebox_launch_rtp.bin"}, /*161*/
	{"Gesture_Back_Pull_RTP.bin"}, /*162*/
	{"Gesture_Back_Release_RTP.bin"}, /*163*/
	{"alert_rtp.bin"}, /*164*/
	{"feedback_negative_light_rtp.bin"}, /*165*/
	{"feedback_neutral_rtp.bin"}, /*166*/
	{"feedback_positive_rtp.bin"}, /*167*/
	{"fingerprint_record_rtp.bin"}, /*168*/
	{"lockdown_rtp.bin"}, /*169*/
	{"sliding_damping_rtp.bin"}, /*170*/
	{"todo_alldone_rtp.bin"}, /*171*/
	{"uninstall_animation_icon_rtp.bin"}, /*172*/
	{"signal_button_highlight_rtp.bin"}, /*173*/
	{"signal_button_negative_rtp.bin"},
	{"signal_button_rtp.bin"},
	{"signal_clock_high_rtp.bin"}, /*176*/
	{"signal_clock_rtp.bin"},
	{"signal_clock_unit_rtp.bin"},
	{"signal_inputbox_rtp.bin"},
	{"signal_key_high_rtp.bin"},
	{"signal_key_unit_rtp.bin"}, /*181*/
	{"signal_list_highlight_rtp.bin"},
	{"signal_list_rtp.bin"},
	{"signal_picker_rtp.bin"},
	{"signal_popup_rtp.bin"},
	{"signal_seekbar_rtp.bin"}, /*186*/
	{"signal_switch_rtp.bin"},
	{"signal_tab_rtp.bin"},
	{"signal_text_rtp.bin"},
	{"signal_transition_light_rtp.bin"},
	{"signal_transition_rtp.bin"}, /*191*/
	{"haptics_video_rtp.bin"}, /*192*/
	{"keyboard_clicky_down_rtp.bin"},
	{"keyboard_clicky_up_rtp.bin"},
	{"keyboard_linear_down_rtp.bin"},
	{"keyboard_linear_up_rtp.bin"}, /*196*/
};
int awinic_rtp_name_len = ARRAY_SIZE(awinic_rtp_name);

static int aw_haptic_reset(struct i2c_client *i2c)
{
	struct gpio_desc *reset;
	int id, retries;

	reset = devm_gpiod_get(&i2c->dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(reset))
		return dev_err_probe(&i2c->dev, PTR_ERR(reset), "no reset GPIO\n");

	for (retries = 0; retries < AW_READ_CHIPID_RETRIES; retries++) {
		gpiod_set_value_cansleep(reset, 0);
		usleep_range(5000, 5500);
		gpiod_set_value_cansleep(reset, 1);
		usleep_range(8000, 8500);

		id = i2c_smbus_read_word_swapped(i2c, AW86927_CHIP_ID_REG);
		if (id == AW86927_CHIP_ID) {
			i2c_smbus_write_byte_data(i2c, AW86927_SOFT_RESET_REG,
						  AW86927_SOFT_RESET);
			usleep_range(2000, 2500);
			return 0;
		}
	}

	return dev_err_probe(&i2c->dev, id < 0 ? id : -ENODEV,
			     "no AW86927 (%d)\n", id);
}

static void aw_haptic_destroy_workqueue(void *wq)
{
	destroy_workqueue(wq);
}

static int aw_haptic_probe(struct i2c_client *i2c)
{
	struct input_dev *input;
	struct aw86927 *haptic;
	struct ff_device *ff;
	int ret;

	if (!i2c_check_functionality(i2c->adapter, I2C_FUNC_I2C))
		return -EIO;

	haptic = devm_kzalloc(&i2c->dev, sizeof(*haptic), GFP_KERNEL);
	input = devm_input_allocate_device(&i2c->dev);
	if (!haptic || !input)
		return -ENOMEM;

	haptic->dev = &i2c->dev;
	haptic->i2c = i2c;
	i2c_set_clientdata(i2c, haptic);

	ret = devm_device_init_wakeup(&i2c->dev);
	if (ret)
		return ret;

	ret = aw_haptic_reset(i2c);
	if (ret)
		return ret;

	ret = aw86927_parse_dt(haptic, &i2c->dev, i2c->dev.of_node);
	if (ret)
		return dev_err_probe(&i2c->dev, ret, "bad device tree node\n");

	haptic->work_queue = alloc_ordered_workqueue("aw86927_haptic", 0);
	if (!haptic->work_queue)
		return -ENOMEM;
	ret = devm_add_action_or_reset(&i2c->dev, aw_haptic_destroy_workqueue,
				       haptic->work_queue);
	if (ret)
		return ret;

	aw86927_vibrator_init(haptic);
	INIT_WORK(&haptic->set_gain_work, aw86927_haptics_set_gain_work_routine);

	aw86927_interrupt_setup(haptic);
	ret = devm_request_threaded_irq(&i2c->dev, i2c->irq, NULL, aw86927_irq,
					IRQF_ONESHOT, "aw86927", haptic);
	if (ret)
		return dev_err_probe(&i2c->dev, ret, "no interrupt\n");

	/* Measures the resonance of the motor, then loads the waveforms later */
	aw86927_haptic_init(haptic);
	aw86927_ram_init(haptic);

	/* The name the vendor vibrator HAL looks for */
	input->name = AW_HAPTIC_NAME;
	input_set_drvdata(input, haptic);
	haptic->input_dev = input;
	input_set_capability(input, EV_FF, FF_CONSTANT);
	input_set_capability(input, EV_FF, FF_GAIN);
	if (haptic->effects_count) {
		input_set_capability(input, EV_FF, FF_PERIODIC);
		input_set_capability(input, EV_FF, FF_CUSTOM);
	}

	ret = input_ff_create(input, max(haptic->effects_count + 1,
					 FF_EFFECT_COUNT_MAX));
	if (ret)
		return ret;

	ff = input->ff;
	ff->upload = aw86927_haptics_upload_effect;
	ff->playback = aw86927_haptics_playback;
	ff->erase = aw86927_haptics_erase;
	ff->set_gain = aw86927_haptics_set_gain;

	return input_register_device(input);
}

static const struct of_device_id aw_haptic_of_match[] = {
	{ .compatible = "awinic,awinic_haptic" },
	{ }
};
MODULE_DEVICE_TABLE(of, aw_haptic_of_match);

static struct i2c_driver aw_haptic_driver = {
	.driver = {
		.name = AW_HAPTIC_NAME,
		.of_match_table = aw_haptic_of_match,
		/* the playback can not be torn down safely */
		.suppress_bind_attrs = true,
	},
	.probe = aw_haptic_probe,
};
builtin_i2c_driver(aw_haptic_driver);

MODULE_DESCRIPTION("Awinic AW86927 haptic driver");
MODULE_LICENSE("GPL");
