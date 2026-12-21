// SPDX-License-Identifier: GPL-2.0-only
/* munch 6.18: downstream ALSA helpers used by 4.19 techpack audio */
#include <linux/module.h>
#include <linux/slab.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/control.h>
#include <sound/soc.h>

int snd_soc_info_multi_ext(struct snd_kcontrol *kcontrol,
			   struct snd_ctl_elem_info *uinfo)
{
	struct soc_multi_mixer_control *mc =
		(struct soc_multi_mixer_control *)kcontrol->private_value;
	int platform_max;

	if (!mc->platform_max)
		mc->platform_max = mc->max;
	platform_max = mc->platform_max;

	if (platform_max == 1 && !strnstr(kcontrol->id.name, " Volume", 30))
		uinfo->type = SNDRV_CTL_ELEM_TYPE_BOOLEAN;
	else
		uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;

	uinfo->count = mc->count;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = platform_max;
	return 0;
}
EXPORT_SYMBOL_GPL(snd_soc_info_multi_ext);

static int pcm_volume_ctl_info(struct snd_kcontrol *kcontrol,
			       struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 0x2000;
	return 0;
}

static void pcm_ctl_private_free(struct snd_kcontrol *kcontrol)
{
	kfree(snd_kcontrol_chip(kcontrol));
}

int snd_pcm_add_volume_ctls(struct snd_pcm *pcm, int stream,
			    const struct snd_pcm_volume_elem *volume,
			    int max_length, unsigned long private_value,
			    struct snd_pcm_volume **info_ret)
{
	struct snd_pcm_volume *info;
	struct snd_kcontrol_new knew = {
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.access = SNDRV_CTL_ELEM_ACCESS_TLV_READ |
			  SNDRV_CTL_ELEM_ACCESS_READWRITE,
		.info = pcm_volume_ctl_info,
	};
	char name[48];
	int err;

	info = kzalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	info->pcm = pcm;
	info->stream = stream;
	info->volume = volume;
	info->max_length = max_length;
	snprintf(name, sizeof(name), "%s %d %s",
		 stream == SNDRV_PCM_STREAM_PLAYBACK ? "Playback" : "Capture",
		 pcm->device, "Volume");
	knew.name = name;
	knew.device = pcm->device;
	knew.count = pcm->streams[stream].substream_count;
	knew.private_value = private_value;
	info->kctl = snd_ctl_new1(&knew, info);
	if (!info->kctl) {
		kfree(info);
		return -ENOMEM;
	}
	info->kctl->private_free = pcm_ctl_private_free;
	err = snd_ctl_add(pcm->card, info->kctl);
	if (err < 0)
		return -ENOMEM;
	if (info_ret)
		*info_ret = info;
	return 0;
}
EXPORT_SYMBOL(snd_pcm_add_volume_ctls);

static int pcm_usr_ctl_info(struct snd_kcontrol *kcontrol,
			    struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 128;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = INT_MAX;
	return 0;
}

int snd_pcm_add_usr_ctls(struct snd_pcm *pcm, int stream,
			 const struct snd_pcm_usr_elem *usr,
			 int max_length, int max_kctrl_str_len,
			 unsigned long private_value,
			 struct snd_pcm_usr **info_ret)
{
	struct snd_pcm_usr *info;
	struct snd_kcontrol_new knew = {
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.access = SNDRV_CTL_ELEM_ACCESS_READWRITE,
		.info = pcm_usr_ctl_info,
	};
	char *buf;
	int err;

	info = kzalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	info->pcm = pcm;
	info->stream = stream;
	info->usr = usr;
	info->max_length = max_length;
	buf = kzalloc(max_kctrl_str_len, GFP_KERNEL);
	if (!buf) {
		kfree(info);
		return -ENOMEM;
	}
	snprintf(buf, max_kctrl_str_len, "%s %d %s",
		 stream == SNDRV_PCM_STREAM_PLAYBACK ? "Playback" : "Capture",
		 pcm->device, "User kcontrol");
	knew.name = buf;
	knew.device = pcm->device;
	knew.count = pcm->streams[stream].substream_count;
	knew.private_value = private_value;
	info->kctl = snd_ctl_new1(&knew, info);
	kfree(buf);
	if (!info->kctl) {
		kfree(info);
		return -ENOMEM;
	}
	info->kctl->private_free = pcm_ctl_private_free;
	err = snd_ctl_add(pcm->card, info->kctl);
	if (err < 0)
		return -ENOMEM;
	if (info_ret)
		*info_ret = info;
	return 0;
}
EXPORT_SYMBOL(snd_pcm_add_usr_ctls);

/* ---- 4.19 /proc/asound/cardN/state (used by vendor HAL sndmonitor) ---- */
#include <linux/poll.h>
#include <sound/info.h>

struct card_state {
	struct snd_card *card;
	bool offline;
	int change;
	wait_queue_head_t wq;
	struct list_head list;
};
static LIST_HEAD(card_states);
static DEFINE_MUTEX(card_states_lock);

static struct card_state *card_state_get(struct snd_card *card, bool create)
{
	struct card_state *cs;

	mutex_lock(&card_states_lock);
	list_for_each_entry(cs, &card_states, list)
		if (cs->card == card)
			goto out;
	cs = NULL;
	if (create) {
		cs = kzalloc(sizeof(*cs), GFP_KERNEL);
		if (cs) {
			cs->card = card;
			init_waitqueue_head(&cs->wq);
			list_add(&cs->list, &card_states);
		}
	}
out:
	mutex_unlock(&card_states_lock);
	return cs;
}

static ssize_t card_state_read(struct snd_info_entry *entry, void *fpd,
			       struct file *file, char __user *buf,
			       size_t count, loff_t pos)
{
	struct card_state *cs = entry->private_data;
	char b[16];
	int len;

	rmb();
	len = snprintf(b, sizeof(b), "%s\n", cs->offline ? "OFFLINE" : "ONLINE");
	return simple_read_from_buffer(buf, count, &pos, b, len);
}

static __poll_t card_state_poll(struct snd_info_entry *entry, void *pd,
				struct file *file, poll_table *wait)
{
	struct card_state *cs = entry->private_data;

	poll_wait(file, &cs->wq, wait);
	if (xchg(&cs->change, 0))
		return EPOLLIN | EPOLLPRI | EPOLLRDNORM;
	return 0;
}

static const struct snd_info_entry_ops card_state_ops = {
	.read = card_state_read,
	.poll = card_state_poll,
};

int msm_compat_card_state_init(struct snd_card *card)
{
	struct card_state *cs;
	struct snd_info_entry *e;

	if (!card)
		return -EINVAL;
	if (card_state_get(card, false))
		return 0;
	cs = card_state_get(card, true);
	if (!cs)
		return -ENOMEM;
	e = snd_info_create_card_entry(card, "state", card->proc_root);
	if (!e)
		return -ENOMEM;
	e->content = SNDRV_INFO_CONTENT_DATA;
	e->private_data = cs;
	e->c.ops = &card_state_ops;
	e->size = 16;
	e->mode = S_IFREG | 0444;
	return snd_info_register(e);
}
EXPORT_SYMBOL(msm_compat_card_state_init);

void snd_card_change_online_state(struct snd_card *card, int online)
{
	struct card_state *cs = card_state_get(card, true);

	if (!cs)
		return;
	cs->offline = !online;
	wmb();
	xchg(&cs->change, 1);
	wake_up_interruptible(&cs->wq);
}
EXPORT_SYMBOL(snd_card_change_online_state);

bool snd_card_is_online_state(struct snd_card *card)
{
	struct card_state *cs = card_state_get(card, false);

	return !cs || !cs->offline;
}
EXPORT_SYMBOL(snd_card_is_online_state);

void snd_soc_card_change_online_state(struct snd_soc_card *soc_card, int online)
{
	if (soc_card && soc_card->snd_card)
		snd_card_change_online_state(soc_card->snd_card, online);
}
EXPORT_SYMBOL(snd_soc_card_change_online_state);

#undef snd_soc_register_card
#undef devm_snd_soc_register_card
int msm_compat_register_card(struct snd_soc_card *card)
{
	int ret = snd_soc_register_card(card);

	if (!ret)
		msm_compat_card_state_init(card->snd_card);
	return ret;
}
EXPORT_SYMBOL(msm_compat_register_card);

int msm_compat_devm_register_card(struct device *dev, struct snd_soc_card *card)
{
	int ret = devm_snd_soc_register_card(dev, card);

	if (!ret)
		msm_compat_card_state_init(card->snd_card);
	return ret;
}
EXPORT_SYMBOL(msm_compat_devm_register_card);

struct snd_info_entry *snd_info_create_subdir(struct module *mod,
					      const char *name,
					      struct snd_info_entry *parent)
{
	struct snd_info_entry *e = snd_info_create_module_entry(mod, name, parent);

	if (!e)
		return NULL;
	e->mode = S_IFDIR | 0555;
	if (snd_info_register(e) < 0) {
		snd_info_free_entry(e);
		return NULL;
	}
	return e;
}
EXPORT_SYMBOL(snd_info_create_subdir);

/* replacement for 4.19 soc_find_component_locked(of_node, NULL) */
#include <linux/of_platform.h>
struct snd_soc_component *msm_compat_find_component(struct device_node *np)
{
	struct platform_device *pdev = of_find_device_by_node(np);
	struct snd_soc_component *c = NULL;

	if (pdev) {
		c = snd_soc_lookup_component(&pdev->dev, NULL);
		put_device(&pdev->dev);
	}
	return c;
}
EXPORT_SYMBOL(msm_compat_find_component);
