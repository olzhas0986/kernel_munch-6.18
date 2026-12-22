// SPDX-License-Identifier: GPL-2.0-only
/*
 * Bluetooth audio port of the QCA6390 on SLIMbus.
 *
 * Register layout and port setup are from the msm-4.19 btfm_slim driver:
 * Copyright (c) 2016-2020, The Linux Foundation. All rights reserved.
 *
 * The chip is on the bus only while Bluetooth is on, so nothing binds to its
 * SLIMbus devices: the DAIs always exist and look the chip up when a stream
 * starts. The sound card does not depend on the bus this way.
 */
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slimbus.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

/* registers of the interface device */
#define BTFM_REG(n)			(0x800 + (n))
#define BTFM_RX_CFG(n)			BTFM_REG(0x040 + (n))
#define BTFM_TX_CFG(n)			BTFM_REG(0x050 + (n))
#define BTFM_TX_MULTI_CHNL_0(n)		BTFM_REG(0x100 + 4 * (n))
#define BTFM_RX_MULTI_CHNL_0(n)		BTFM_REG(0x180 + 4 * (n))
#define BTFM_TX_OR_UR_CFG(n)		BTFM_REG(0x1f0 + (n))

#define BTFM_PORT_ENABLE		BIT(0)
#define BTFM_PORT_WM_L1			(0x1 << 1)
#define BTFM_PORT_WM_LB			(0xb << 1)
#define BTFM_TX_AUTO_RECOVERY		(BIT(1) | BIT(0))

/* SLIMbus port numbers: the sinks start at 16 */
#define BTFM_PORT_TX_SCO		0
#define BTFM_PORT_RX_FIRST		16
#define BTFM_PORT_RX_SCO_A2DP		16

#define BTFM_XFER_TRIES			3
#define BTFM_PRESENT_TIMEOUT_MS		100

enum { BTFM_DAI_TX, BTFM_DAI_RX, BTFM_NUM_DAIS };

struct btfm_stream {
	struct slim_device *pgd;
	struct slim_device *ifd;
	struct slim_stream_runtime *rt;
	unsigned int ch;
	unsigned int rate;
	bool running;
};

struct btfm_slim {
	struct snd_soc_component component;
	struct btfm_stream stream[BTFM_NUM_DAIS];
	int soc_status;
	int feedback_ch;
};

static struct slim_device *btfm_find_device(struct device *dev, int index)
{
	struct device_node *np;
	struct device *slim;

	np = of_parse_phandle(dev->of_node, "qcom,slim-devices", index);
	if (!np)
		return NULL;
	slim = bus_find_device_by_of_node(&slimbus_bus, np);
	of_node_put(np);

	return slim ? to_slim_device(slim) : NULL;
}

/*
 * The address of the last power cycle of the chip may be stale: ask again,
 * unless the other direction is running with it.
 */
static int btfm_get_laddr(struct slim_device *sdev, bool in_use)
{
	unsigned long timeout = jiffies +
				msecs_to_jiffies(BTFM_PRESENT_TIMEOUT_MS);
	int ret;

	if (!in_use)
		sdev->is_laddr_valid = false;
	do {
		ret = slim_get_logical_addr(sdev);
		if (!ret)
			break;
		usleep_range(1000, 1100);
	} while (time_before(jiffies, timeout));

	return ret;
}

static int btfm_write(struct btfm_stream *s, u32 reg, u8 val)
{
	int ret, tries = BTFM_XFER_TRIES;

	while ((ret = slim_write(s->ifd, reg, 1, &val)) && --tries)
		usleep_range(5000, 5100);
	if (ret)
		dev_err(&s->ifd->dev, "write of 0x%x failed: %d\n", reg, ret);

	return ret;
}

static int btfm_enable_rx_port(struct btfm_stream *s)
{
	u32 reg = BTFM_RX_MULTI_CHNL_0(BTFM_PORT_RX_SCO_A2DP - BTFM_PORT_RX_FIRST);
	u8 bit = BIT(BTFM_PORT_RX_SCO_A2DP - BTFM_PORT_RX_FIRST), val = bit;
	int ret;

	/* 44.1 and 88.2 kHz are pushed: no multichannel bit */
	if (s->rate % 11025 == 0) {
		if (slim_read(s->ifd, reg, 1, &val))
			val = 0;
		val &= ~bit;
	}
	ret = btfm_write(s, reg, val);
	if (ret)
		return ret;

	return btfm_write(s, BTFM_RX_CFG(BTFM_PORT_RX_SCO_A2DP - BTFM_PORT_RX_FIRST),
			  BTFM_PORT_ENABLE | BTFM_PORT_WM_LB);
}

static int btfm_enable_tx_port(struct btfm_stream *s)
{
	int ret;

	ret = btfm_write(s, BTFM_TX_MULTI_CHNL_0(BTFM_PORT_TX_SCO),
			 BIT(BTFM_PORT_TX_SCO));
	if (ret)
		return ret;
	ret = btfm_write(s, BTFM_TX_OR_UR_CFG(BTFM_PORT_TX_SCO),
			 BTFM_TX_AUTO_RECOVERY);
	if (ret)
		return ret;

	return btfm_write(s, BTFM_TX_CFG(BTFM_PORT_TX_SCO),
			  BTFM_PORT_ENABLE | BTFM_PORT_WM_L1);
}

static void btfm_stop(struct btfm_stream *s, int id)
{
	if (!s->running)
		return;
	s->running = false;

	slim_stream_disable(s->rt);
	slim_stream_unprepare(s->rt);
	btfm_write(s, id == BTFM_DAI_RX ?
		   BTFM_RX_CFG(BTFM_PORT_RX_SCO_A2DP - BTFM_PORT_RX_FIRST) :
		   BTFM_TX_CFG(BTFM_PORT_TX_SCO), 0);
}

static void btfm_put_devices(struct btfm_stream *s)
{
	if (s->ifd)
		put_device(&s->ifd->dev);
	if (s->pgd)
		put_device(&s->pgd->dev);
	s->ifd = NULL;
	s->pgd = NULL;
}

static int btfm_dai_startup(struct snd_pcm_substream *substream,
			    struct snd_soc_dai *dai)
{
	struct btfm_slim *btfm = dev_get_drvdata(dai->dev);
	struct btfm_stream *s = &btfm->stream[dai->id];
	int ret = -ENODEV;
	bool in_use;

	s->pgd = btfm_find_device(dai->dev, 0);
	s->ifd = btfm_find_device(dai->dev, 1);
	if (!s->pgd || !s->ifd) {
		dev_err(dai->dev, "SLIMbus is not up\n");
		goto err;
	}

	in_use = btfm->stream[!dai->id].rt;
	ret = btfm_get_laddr(s->pgd, in_use);
	if (!ret)
		ret = btfm_get_laddr(s->ifd, in_use);
	if (ret) {
		dev_err(dai->dev, "the chip is not on the bus: %d\n", ret);
		goto err;
	}

	s->rt = slim_stream_allocate(s->pgd, dai->name);
	if (IS_ERR(s->rt)) {
		ret = PTR_ERR(s->rt);
		goto err;
	}

	return 0;

err:
	s->rt = NULL;
	btfm_put_devices(s);
	return ret;
}

static void btfm_dai_shutdown(struct snd_pcm_substream *substream,
			      struct snd_soc_dai *dai)
{
	struct btfm_slim *btfm = dev_get_drvdata(dai->dev);
	struct btfm_stream *s = &btfm->stream[dai->id];

	if (!s->rt)
		return;

	btfm_stop(s, dai->id);
	slim_stream_free(s->rt);
	s->rt = NULL;
	btfm_put_devices(s);
}

/*
 * The ADSP port starts in its prepare() and wants the channel to exist by then.
 * The core prepares the CPU side first, so open the channel here.
 */
static int btfm_dai_hw_params(struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params,
			      struct snd_soc_dai *dai)
{
	struct btfm_slim *btfm = dev_get_drvdata(dai->dev);
	struct btfm_stream *s = &btfm->stream[dai->id];
	struct slim_stream_config cfg = {
		.rate = params_rate(params),
		.bps = 16,
		.ch_count = 1,
		.chs = &s->ch,
		.port_mask = BIT(dai->id == BTFM_DAI_RX ?
				 BTFM_PORT_RX_SCO_A2DP : BTFM_PORT_TX_SCO),
		.direction = substream->stream,
	};
	int ret;

	if (!s->rt)
		return -ENODEV;
	if (s->running && s->rate == cfg.rate)
		return 0;

	btfm_stop(s, dai->id);
	btfm->soc_status = 0;
	s->rate = cfg.rate;

	ret = dai->id == BTFM_DAI_RX ? btfm_enable_rx_port(s) :
				       btfm_enable_tx_port(s);
	if (ret)
		return ret;

	ret = slim_stream_prepare(s->rt, &cfg);
	/* from here on there is something to undo */
	s->running = true;
	if (!ret)
		ret = slim_stream_enable(s->rt);
	if (ret) {
		dev_err(dai->dev, "%s: %u Hz on channel %u failed: %d\n",
			dai->name, s->rate, s->ch, ret);
		btfm_stop(s, dai->id);
		return ret;
	}
	btfm->soc_status = 1;
	dev_dbg(dai->dev, "%s: %u Hz on channel %u\n", dai->name, s->rate, s->ch);

	return 0;
}

/* The machine driver hands out the channel numbers once, at card setup */
static int btfm_dai_set_channel_map(struct snd_soc_dai *dai,
				    unsigned int tx_num, const unsigned int *tx_slot,
				    unsigned int rx_num, const unsigned int *rx_slot)
{
	struct btfm_slim *btfm = dev_get_drvdata(dai->dev);

	if (tx_num && tx_slot)
		btfm->stream[BTFM_DAI_TX].ch = tx_slot[0];
	if (rx_num && rx_slot)
		btfm->stream[BTFM_DAI_RX].ch = rx_slot[0];

	return 0;
}

static int btfm_dai_get_channel_map(const struct snd_soc_dai *dai,
				    unsigned int *tx_num, unsigned int *tx_slot,
				    unsigned int *rx_num, unsigned int *rx_slot)
{
	struct btfm_slim *btfm = dev_get_drvdata(dai->dev);
	bool rx = dai->id == BTFM_DAI_RX;

	*tx_num = !rx;
	*rx_num = rx;
	*(rx ? rx_slot : tx_slot) = btfm->stream[dai->id].ch;

	return 0;
}

static const struct snd_soc_dai_ops btfm_dai_ops = {
	.startup = btfm_dai_startup,
	.shutdown = btfm_dai_shutdown,
	.hw_params = btfm_dai_hw_params,
	.set_channel_map = btfm_dai_set_channel_map,
	.get_channel_map = btfm_dai_get_channel_map,
};

#define BTFM_RATES (SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 | \
		    SNDRV_PCM_RATE_44100 | SNDRV_PCM_RATE_48000 | \
		    SNDRV_PCM_RATE_88200 | SNDRV_PCM_RATE_96000)

static struct snd_soc_dai_driver btfm_dais[] = {
	{	/* call uplink */
		.name = "btfm_bt_sco_slim_tx",
		.id = BTFM_DAI_TX,
		.capture = {
			.stream_name = "SCO TX Capture",
			.rates = BTFM_RATES,
			.formats = SNDRV_PCM_FMTBIT_S16_LE,
			.channels_min = 1,
			.channels_max = 1,
		},
		.ops = &btfm_dai_ops,
	},
	{	/* call downlink or music */
		.name = "btfm_bt_sco_a2dp_slim_rx",
		.id = BTFM_DAI_RX,
		.playback = {
			.stream_name = "SCO A2DP RX Playback",
			.rates = BTFM_RATES,
			.formats = SNDRV_PCM_FMTBIT_S16_LE,
			.channels_min = 1,
			.channels_max = 1,
		},
		.ops = &btfm_dai_ops,
	},
};

static int btfm_status_get(struct snd_kcontrol *kcontrol,
			   struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kcontrol);
	struct btfm_slim *btfm = dev_get_drvdata(c->dev);

	ucontrol->value.integer.value[0] = btfm->soc_status;
	return 0;
}

static int btfm_status_put(struct snd_kcontrol *kcontrol,
			   struct snd_ctl_elem_value *ucontrol)
{
	return 0;
}

static int btfm_feedback_get(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kcontrol);
	struct btfm_slim *btfm = dev_get_drvdata(c->dev);

	ucontrol->value.integer.value[0] = btfm->feedback_ch;
	return 0;
}

/* Only the audio HAL reads this back: the QCA6390 needs no special setup */
static int btfm_feedback_put(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kcontrol);
	struct btfm_slim *btfm = dev_get_drvdata(c->dev);

	btfm->feedback_ch = !!ucontrol->value.integer.value[0];
	return 0;
}

static const struct snd_kcontrol_new btfm_controls[] = {
	SOC_SINGLE_EXT("BT SOC status", 0, 0, 1, 0,
		       btfm_status_get, btfm_status_put),
	SOC_SINGLE_EXT("BT set feedback channel", 0, 0, 1, 0,
		       btfm_feedback_get, btfm_feedback_put),
};

static const struct snd_soc_component_driver btfm_component = {
	.controls = btfm_controls,
	.num_controls = ARRAY_SIZE(btfm_controls),
};

static int btfm_slim_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct btfm_slim *btfm;
	int ret;

	btfm = devm_kzalloc(dev, sizeof(*btfm), GFP_KERNEL);
	if (!btfm)
		return -ENOMEM;
	platform_set_drvdata(pdev, btfm);

	/* the name the machine driver looks for */
	btfm->component.name = "btfmslim_slave";
	ret = snd_soc_component_initialize(&btfm->component, &btfm_component, dev);
	if (ret)
		return ret;

	return snd_soc_add_component(&btfm->component, btfm_dais,
				     ARRAY_SIZE(btfm_dais));
}

static void btfm_slim_remove(struct platform_device *pdev)
{
	snd_soc_unregister_component(&pdev->dev);
}

static const struct of_device_id btfm_slim_of_match[] = {
	{ .compatible = "qcom,btfmslim_slave" },
	{}
};
MODULE_DEVICE_TABLE(of, btfm_slim_of_match);

static struct platform_driver btfm_slim_driver = {
	.probe = btfm_slim_probe,
	.remove = btfm_slim_remove,
	.driver = {
		.name = "btfm_slim",
		.of_match_table = btfm_slim_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(btfm_slim_driver);

MODULE_DESCRIPTION("QCA6390 Bluetooth audio over SLIMbus");
MODULE_LICENSE("GPL");
