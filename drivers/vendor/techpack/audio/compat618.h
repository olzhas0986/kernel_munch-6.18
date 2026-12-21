/* compat shims for building 4.19 techpack audio on 6.18 (force-included) */
#pragma once
#include <linux/version.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/of.h>
#include <linux/gpio/driver.h>
#include <linux/pinctrl/pinconf-generic.h>

#define strlcpy strscpy
#ifndef del_timer
#define del_timer timer_delete
#define del_timer_sync timer_delete_sync
#endif
#define from_timer timer_container_of
#define PDE_DATA pde_data
#define PIN_CONFIG_OUTPUT PIN_CONFIG_LEVEL

/* ---- ALSA/ASoC downstream extensions (implemented in compat/alsa_compat.c) ---- */
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/control.h>
#include <sound/soc.h>
#include <sound/jack.h>

/*
 * The codec drivers pass the highest value as xmax (-84..40 dB). Mainline takes
 * the number of steps there, so 0 dB (84) reads back as 40, and user space then
 * restores 40, which is -44 dB. Use the signed control, as lpass-tx-macro does.
 * All users have a shift of 0.
 */
#undef SOC_SINGLE_SX_TLV
#define SOC_SINGLE_SX_TLV(xname, xreg, xshift, xmin, xmax, tlv_array) \
	SOC_SINGLE_S8_TLV(xname, xreg, xmin, xmax, tlv_array)

struct soc_multi_mixer_control {
	int min, max, platform_max, count;
	unsigned int reg, rreg, shift, rshift, invert;
};
int snd_soc_info_multi_ext(struct snd_kcontrol *kcontrol,
			   struct snd_ctl_elem_info *uinfo);
#define SOC_SINGLE_MULTI_EXT(xname, xreg, xshift, xmax, xinvert, xcount,\
	xhandler_get, xhandler_put) \
{	.iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = xname, \
	.info = snd_soc_info_multi_ext, \
	.get = xhandler_get, .put = xhandler_put, \
	.private_value = (unsigned long)&(struct soc_multi_mixer_control) \
		{.reg = xreg, .shift = xshift, .rshift = xshift, .max = xmax, \
		.count = xcount, .platform_max = xmax, .invert = xinvert} }

struct snd_pcm_volume_elem { int volume; };
struct snd_pcm_volume {
	struct snd_pcm *pcm;
	int stream;
	struct snd_kcontrol *kctl;
	const struct snd_pcm_volume_elem *volume;
	int max_length;
	void *private_data;
};
int snd_pcm_add_volume_ctls(struct snd_pcm *pcm, int stream,
			    const struct snd_pcm_volume_elem *volume,
			    int max_length, unsigned long private_value,
			    struct snd_pcm_volume **info_ret);
struct snd_pcm_usr_elem { int val[128]; };
struct snd_pcm_usr {
	struct snd_pcm *pcm;
	int stream;
	struct snd_kcontrol *kctl;
	const struct snd_pcm_usr_elem *usr;
	int max_length;
	void *private_data;
};
int snd_pcm_add_usr_ctls(struct snd_pcm *pcm, int stream,
			 const struct snd_pcm_usr_elem *usr,
			 int max_length, int max_control_str_len,
			 unsigned long private_value,
			 struct snd_pcm_usr **info_ret);

/* downstream jack bits (no input switch mapping on 6.18) */
#define SND_JACK_OC_HPHL	0
#define SND_JACK_OC_HPHR	0
#define SND_JACK_UNSUPPORTED	0

#define snd_soc_component_read32 snd_soc_component_read
#define kzfree kfree_sensitive
#define VERIFY_READ 0
#define VERIFY_WRITE 1
#define access_ok_compat(t, a, s) access_ok(a, s)
#include <linux/of_platform.h>
#include <linux/time64.h>
struct timeval { __kernel_old_time_t tv_sec; long tv_usec; };

/* legacy component drivers (.ops/.compr_ops/.pcm_new) adapted at register */
int msm_compat_register_component(struct device *dev,
				  const struct snd_soc_component_driver *drv,
				  struct snd_soc_dai_driver *dai, int num_dai);
int msm_compat_devm_register_component(struct device *dev,
				       const struct snd_soc_component_driver *drv,
				       struct snd_soc_dai_driver *dai, int num_dai);
#define snd_soc_register_component msm_compat_register_component
#define devm_snd_soc_register_component msm_compat_devm_register_component
#include <sound/soc-dpcm.h>
#define SND_SOC_DAIFMT_CBS_CFS SND_SOC_DAIFMT_CBC_CFC
#define SND_SOC_DAIFMT_CBM_CFM SND_SOC_DAIFMT_CBP_CFP
#define SND_SOC_DAIFMT_CBM_CFS SND_SOC_DAIFMT_CBP_CFC
#define SND_SOC_DAIFMT_CBS_CFM SND_SOC_DAIFMT_CBC_CFP
#ifndef SND_SOC_DAPM_MICBIAS_E
#define SND_SOC_DAPM_MICBIAS_E(wname, wreg, wshift, winvert, wevent, wflags) \
{	.id = snd_soc_dapm_micbias, .name = wname, \
	SND_SOC_DAPM_INIT_REG_VAL(wreg, wshift, winvert), \
	.kcontrol_news = NULL, .num_kcontrols = 0, \
	.event = wevent, .event_flags = wflags}
#endif
void snd_card_change_online_state(struct snd_card *card, int online);
bool snd_card_is_online_state(struct snd_card *card);
void snd_soc_card_change_online_state(struct snd_soc_card *soc_card, int online);
int msm_compat_register_card(struct snd_soc_card *card);
int msm_compat_devm_register_card(struct device *dev, struct snd_soc_card *card);
#define snd_soc_register_card msm_compat_register_card
#define devm_snd_soc_register_card msm_compat_devm_register_card
#include <sound/info.h>
struct snd_info_entry *snd_info_create_subdir(struct module *mod, const char *name,
					      struct snd_info_entry *parent);
/* downstream swr bus ids */
#define SOUNDWIRE_NAME_SIZE 32
#define SOUNDWIRE_MODULE_PREFIX "swr:"
struct swr_device_id {
	char name[SOUNDWIRE_NAME_SIZE];
	kernel_ulong_t driver_data;
};
/* async dpcm (ignored on 6.18) */
#define ASYNC_DPCM_SND_SOC_OPEN		1
#define ASYNC_DPCM_SND_SOC_CLOSE	2
#define ASYNC_DPCM_SND_SOC_PREPARE	4
#define ASYNC_DPCM_SND_SOC_HW_PARAMS	8
#define ASYNC_DPCM_SND_SOC_FREE		16
/* xiaomi hwid */
#define HARDWARE_PLATFORM_UMI	1
#define HARDWARE_PLATFORM_CMI	2
#define HARDWARE_PLATFORM_LMI	3
#define HARDWARE_PLATFORM_APOLLO 4
#define HARDWARE_PLATFORM_ALIOTH 5
#define HARDWARE_PLATFORM_THYME	6
#define HARDWARE_PLATFORM_ENUMA	7
#define HARDWARE_PLATFORM_ELISH	8
#define HARDWARE_PLATFORM_PSYCHE 9
#define HARDWARE_PLATFORM_DAGU	10
#define HARDWARE_PLATFORM_CAS	11
#define HARDWARE_PLATFORM_MUNCH	15
static inline uint32_t get_hw_version_platform(void) { return HARDWARE_PLATFORM_MUNCH; }
#include <linux/compat.h>
#include <linux/pinctrl/consumer.h>
#include <linux/hrtimer.h>
#define devm_ioremap_nocache devm_ioremap
#define ioremap_nocache ioremap
#define SNDRV_HWDEP_IFACE_AUDIO_BE	0x40
#define SNDRV_HWDEP_IFACE_AUDIO_CODEC	0x41
#ifndef SNDRV_COMPRESS_DSP_POSITION
#define SNDRV_COMPRESS_DSP_POSITION 10
#endif
/* time */
#include <linux/timekeeping.h>
#define timespec timespec64
#define ktime_to_timespec ktime_to_timespec64
#define ktime_get_ts ktime_get_ts64
#define ktime_get_real_ts ktime_get_real_ts64
#define getrawmonotonic ktime_get_raw_ts64
#define get_monotonic_boottime ktime_get_boottime_ts64
#define __kernel_time_t __kernel_old_time_t
static inline void do_gettimeofday(struct timeval *tv)
{
	struct timespec64 ts;

	ktime_get_real_ts64(&ts);
	tv->tv_sec = ts.tv_sec;
	tv->tv_usec = ts.tv_nsec / 1000;
}
/* class_create(owner, name) -> class_create(name) */
#define __cc_sel(_1, _2, N, ...) N
#define __cc2(o, n) (class_create)(n)
#define __cc1(n) (class_create)(n)
#define class_create(...) __cc_sel(__VA_ARGS__, __cc2, __cc1)(__VA_ARGS__)
/* hrtimer_init -> hrtimer_setup (function set later by caller) */
static inline enum hrtimer_restart __compat_hrtimer_nop(struct hrtimer *t)
{ return HRTIMER_NORESTART; }
#define hrtimer_init(t, c, m) hrtimer_setup(t, __compat_hrtimer_nop, c, m)
#include <linux/pm_qos.h>
#define PM_QOS_CPU_DMA_LATENCY 0
#define pm_qos_request_active cpu_latency_qos_request_active
#define pm_qos_remove_request cpu_latency_qos_remove_request
#define pm_qos_update_request cpu_latency_qos_update_request
#define pm_qos_add_request(r, c, v) cpu_latency_qos_add_request(r, v)
#define SLAB_MEM_SPREAD 0
#define GPIOF_DIR_IN GPIOF_IN
#define FW_ACTION_HOTPLUG FW_ACTION_UEVENT
#define FW_ACTION_NOHOTPLUG FW_ACTION_NOUEVENT
#define devm_gpio_free(d, g) do { } while (0)
#include <linux/power_supply.h>
#include <linux/regmap.h>
struct swr_device;
struct regmap *__devm_regmap_init_swr(struct swr_device *swr,
				      const struct regmap_config *config,
				      struct lock_class_key *lock_key,
				      const char *lock_name);
#define devm_regmap_init_swr(swr, config)				\
	__regmap_lockdep_wrapper(__devm_regmap_init_swr, #config,	\
				swr, config)
static inline int of_modalias_node(struct device_node *node, char *modalias, int len)
{
	const char *compatible, *p;
	int cplen;

	compatible = of_get_property(node, "compatible", &cplen);
	if (!compatible || strlen(compatible) > cplen)
		return -ENODEV;
	p = strchr(compatible, ',');
	strscpy(modalias, p ? p + 1 : compatible, len);
	return 0;
}
struct snd_soc_component *msm_compat_find_component(struct device_node *np);
