// SPDX-License-Identifier: GPL-2.0-only
/*
 * munch 6.18: adapt 4.19-style snd_soc_component_driver (.ops = snd_pcm_ops,
 * .compr_ops = snd_compr_ops, .pcm_new/.pcm_free) to 6.18 component callbacks.
 */
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uio.h>
#include <sound/soc.h>
#include <sound/compress_driver.h>

#define LOPS(c)	((c)->driver->ops)
#define LCOPS(c) ((c)->driver->compr_ops)

static int t_open(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->open(s); }
static int t_close(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->close(s); }
static int t_ioctl(struct snd_soc_component *c, struct snd_pcm_substream *s,
		   unsigned int cmd, void *arg)
{ return LOPS(c)->ioctl(s, cmd, arg); }
static int t_hw_params(struct snd_soc_component *c, struct snd_pcm_substream *s,
		       struct snd_pcm_hw_params *p)
{ return LOPS(c)->hw_params(s, p); }
static int t_hw_free(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->hw_free(s); }
static int t_prepare(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->prepare(s); }
static int t_trigger(struct snd_soc_component *c, struct snd_pcm_substream *s,
		     int cmd)
{ return LOPS(c)->trigger(s, cmd); }
static snd_pcm_uframes_t t_pointer(struct snd_soc_component *c,
				   struct snd_pcm_substream *s)
{ return LOPS(c)->pointer(s); }
static int t_copy(struct snd_soc_component *c, struct snd_pcm_substream *s,
		  int channel, unsigned long pos, struct iov_iter *iter,
		  unsigned long bytes)
{
	int ret;

	if (LOPS(c)->copy)
		return LOPS(c)->copy(s, channel, pos, iter, bytes);
	if (user_backed_iter(iter) && LOPS(c)->copy_user)
		ret = LOPS(c)->copy_user(s, channel, pos, iter_iov_addr(iter), bytes);
	else if (!user_backed_iter(iter) && LOPS(c)->copy_kernel)
		ret = LOPS(c)->copy_kernel(s, channel, pos,
					   (void __force *)iter_iov_addr(iter), bytes);
	else
		return -EINVAL;
	if (!ret)
		iov_iter_advance(iter, bytes);
	return ret;
}
static struct page *t_page(struct snd_soc_component *c,
			   struct snd_pcm_substream *s, unsigned long off)
{ return LOPS(c)->page(s, off); }
static int t_mmap(struct snd_soc_component *c, struct snd_pcm_substream *s,
		  struct vm_area_struct *vma)
{ return LOPS(c)->mmap(s, vma); }
static int t_ack(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->ack(s); }
static int t_sync_stop(struct snd_soc_component *c, struct snd_pcm_substream *s)
{ return LOPS(c)->sync_stop(s); }
static int t_pcm_construct(struct snd_soc_component *c,
			   struct snd_soc_pcm_runtime *rtd)
{ return c->driver->pcm_new(rtd); }
static void t_pcm_destruct(struct snd_soc_component *c, struct snd_pcm *pcm)
{ c->driver->pcm_free(pcm); }

/* compress */
static int tc_open(struct snd_soc_component *c, struct snd_compr_stream *s)
{ return LCOPS(c)->open(s); }
static int tc_free(struct snd_soc_component *c, struct snd_compr_stream *s)
{ return LCOPS(c)->free(s); }
static int tc_set_params(struct snd_soc_component *c, struct snd_compr_stream *s,
			 struct snd_compr_params *p)
{ return LCOPS(c)->set_params(s, p); }
static int tc_get_params(struct snd_soc_component *c, struct snd_compr_stream *s,
			 struct snd_codec *p)
{ return LCOPS(c)->get_params(s, p); }
static int tc_set_metadata(struct snd_soc_component *c, struct snd_compr_stream *s,
			   struct snd_compr_metadata *m)
{ return LCOPS(c)->set_metadata(s, m); }
static int tc_get_metadata(struct snd_soc_component *c, struct snd_compr_stream *s,
			   struct snd_compr_metadata *m)
{ return LCOPS(c)->get_metadata(s, m); }
static int tc_trigger(struct snd_soc_component *c, struct snd_compr_stream *s, int cmd)
{ return LCOPS(c)->trigger(s, cmd); }
static int tc_pointer(struct snd_soc_component *c, struct snd_compr_stream *s,
		      struct snd_compr_tstamp64 *t)
{ return LCOPS(c)->pointer(s, t); }
static int tc_copy(struct snd_soc_component *c, struct snd_compr_stream *s,
		   char __user *buf, size_t count)
{ return LCOPS(c)->copy(s, buf, count); }
static int tc_mmap(struct snd_soc_component *c, struct snd_compr_stream *s,
		   struct vm_area_struct *vma)
{ return LCOPS(c)->mmap(s, vma); }
static int tc_ack(struct snd_soc_component *c, struct snd_compr_stream *s, size_t b)
{ return LCOPS(c)->ack(s, b); }
static int tc_get_caps(struct snd_soc_component *c, struct snd_compr_stream *s,
		       struct snd_compr_caps *caps)
{ return LCOPS(c)->get_caps(s, caps); }
static int tc_get_codec_caps(struct snd_soc_component *c, struct snd_compr_stream *s,
			     struct snd_compr_codec_caps *caps)
{ return LCOPS(c)->get_codec_caps(s, caps); }

static unsigned int compat_nop_read(struct snd_soc_component *c, unsigned int reg)
{
	return 0;
}

static int compat_nop_write(struct snd_soc_component *c, unsigned int reg, unsigned int val)
{
	return 0;
}

static const struct snd_soc_component_driver *
msm_compat_adapt(struct device *dev, const struct snd_soc_component_driver *drv)
{
	struct snd_soc_component_driver *d;
	const struct snd_pcm_ops *o = drv->ops;
	const struct snd_compr_ops *co = drv->compr_ops;

	d = devm_kmemdup(dev, drv, sizeof(*d), GFP_KERNEL);
	if (!d)
		return drv;
	/* 4.19 naming: single unnamed DAI takes the device name */
	d->legacy_dai_naming = 1;
	/*
	 * 4.19 DAPM tolerated components without register I/O (dapm_read
	 * failures were silent and the value was treated as 0). 6.18 returns
	 * -EIO as the value and refuses mux/mixer routes. Regmap, when present,
	 * still takes priority over these.
	 */
	if (!d->read)
		d->read = compat_nop_read;
	if (!d->write)
		d->write = compat_nop_write;
	if (o) {
		if (o->open && !d->open) d->open = t_open;
		if (o->close && !d->close) d->close = t_close;
		if (o->ioctl && !d->ioctl) d->ioctl = t_ioctl;
		if (o->hw_params && !d->hw_params) d->hw_params = t_hw_params;
		if (o->hw_free && !d->hw_free) d->hw_free = t_hw_free;
		if (o->prepare && !d->prepare) d->prepare = t_prepare;
		if (o->trigger && !d->trigger) d->trigger = t_trigger;
		if (o->pointer && !d->pointer) d->pointer = t_pointer;
		if ((o->copy || o->copy_user || o->copy_kernel) && !d->copy)
			d->copy = t_copy;
		if (o->page && !d->page) d->page = t_page;
		if (o->mmap && !d->mmap) d->mmap = t_mmap;
		if (o->ack && !d->ack) d->ack = t_ack;
		if (o->sync_stop && !d->sync_stop) d->sync_stop = t_sync_stop;
	}
	if (drv->pcm_new && !d->pcm_construct)
		d->pcm_construct = t_pcm_construct;
	if (drv->pcm_free && !d->pcm_destruct)
		d->pcm_destruct = t_pcm_destruct;
	if (co && !d->compress_ops) {
		struct snd_compress_ops *c = devm_kzalloc(dev, sizeof(*c), GFP_KERNEL);

		if (c) {
			if (co->open) c->open = tc_open;
			if (co->free) c->free = tc_free;
			if (co->set_params) c->set_params = tc_set_params;
			if (co->get_params) c->get_params = tc_get_params;
			if (co->set_metadata) c->set_metadata = tc_set_metadata;
			if (co->get_metadata) c->get_metadata = tc_get_metadata;
			if (co->trigger) c->trigger = tc_trigger;
			if (co->pointer) c->pointer = tc_pointer;
			if (co->copy) c->copy = tc_copy;
			if (co->mmap) c->mmap = tc_mmap;
			if (co->ack) c->ack = tc_ack;
			if (co->get_caps) c->get_caps = tc_get_caps;
			if (co->get_codec_caps) c->get_codec_caps = tc_get_codec_caps;
			d->compress_ops = c;
		}
	}
	return d;
}

#undef snd_soc_register_component
#undef devm_snd_soc_register_component
int msm_compat_register_component(struct device *dev,
				  const struct snd_soc_component_driver *drv,
				  struct snd_soc_dai_driver *dai, int num_dai)
{
	return snd_soc_register_component(dev, msm_compat_adapt(dev, drv),
					  dai, num_dai);
}
EXPORT_SYMBOL(msm_compat_register_component);

int msm_compat_devm_register_component(struct device *dev,
				       const struct snd_soc_component_driver *drv,
				       struct snd_soc_dai_driver *dai, int num_dai)
{
	return devm_snd_soc_register_component(dev, msm_compat_adapt(dev, drv),
					       dai, num_dai);
}
EXPORT_SYMBOL(msm_compat_devm_register_component);
