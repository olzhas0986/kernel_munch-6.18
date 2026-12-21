// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2011-2014, 2017-2019 The Linux Foundation. All rights reserved.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of_device.h>
#include <sound/core.h>
#include <sound/soc.h>
#include <sound/pcm.h>

#define DRV_NAME "msm-pcm-hostless"

static int msm_pcm_hostless_prepare(struct snd_pcm_substream *substream)
{
	if (!substream) {
		pr_err("%s: invalid params\n", __func__);
		return -EINVAL;
	}
	if (cpu_latency_qos_request_active(&substream->latency_pm_qos_req))
		cpu_latency_qos_remove_request(&substream->latency_pm_qos_req);
	return 0;
}

/*
 * 4.19 soc-pcm handled dai_link->no_host_mode itself (no_host_hardware +
 * a dummy page buffer). 6.18 has no such support, so do it here: every
 * user of this platform is a hostless FE.
 */
static const struct snd_pcm_hardware no_host_hardware = {
	.info			= SNDRV_PCM_INFO_MMAP |
				  SNDRV_PCM_INFO_MMAP_VALID |
				  SNDRV_PCM_INFO_INTERLEAVED |
				  SNDRV_PCM_INFO_PAUSE |
				  SNDRV_PCM_INFO_RESUME,
	.formats		= SNDRV_PCM_FMTBIT_S16_LE |
				  SNDRV_PCM_FMTBIT_S24_LE |
				  SNDRV_PCM_FMTBIT_S24_3LE |
				  SNDRV_PCM_FMTBIT_S32_LE,
	.rates			= SNDRV_PCM_RATE_8000_384000,
	.rate_min		= 8000,
	.rate_max		= 384000,
	.channels_min		= 1,
	.channels_max		= 32,
	.period_bytes_min	= PAGE_SIZE >> 2,
	.period_bytes_max	= PAGE_SIZE >> 1,
	.periods_min		= 2,
	.periods_max		= 4,
	.buffer_bytes_max	= PAGE_SIZE * 4,
};

static int msm_pcm_hostless_open(struct snd_pcm_substream *substream)
{
	struct snd_pcm_runtime *runtime = substream->runtime;
	struct snd_pcm_hardware hw = no_host_hardware;

	/* keep what DPCM derived from the FE cpu dai, if already set */
	if (runtime->hw.formats)
		hw.formats = runtime->hw.formats;
	if (runtime->hw.rates) {
		hw.rates = runtime->hw.rates;
		hw.rate_min = runtime->hw.rate_min;
		hw.rate_max = runtime->hw.rate_max;
	}
	if (runtime->hw.channels_max) {
		hw.channels_min = runtime->hw.channels_min;
		hw.channels_max = runtime->hw.channels_max;
	}
	runtime->hw = hw;
	return 0;
}

static int msm_pcm_hostless_hw_params(struct snd_pcm_substream *substream,
				      struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);

	substream->dma_buffer.dev.type = SNDRV_DMA_TYPE_CONTINUOUS;
	substream->dma_buffer.dev.dev = rtd->dev;
	substream->dma_buffer.private_data = NULL;
	return snd_pcm_lib_malloc_pages(substream,
			max_t(size_t, PAGE_SIZE, params_buffer_bytes(params)));
}

static int msm_pcm_hostless_hw_free(struct snd_pcm_substream *substream)
{
	return snd_pcm_lib_free_pages(substream);
}

static snd_pcm_uframes_t msm_pcm_hostless_pointer(struct snd_pcm_substream *substream)
{
	return 0;
}

static const struct snd_pcm_ops msm_pcm_hostless_ops = {
	.open = msm_pcm_hostless_open,
	.hw_params = msm_pcm_hostless_hw_params,
	.hw_free = msm_pcm_hostless_hw_free,
	.pointer = msm_pcm_hostless_pointer,
	.prepare = msm_pcm_hostless_prepare
};

static struct snd_soc_component_driver msm_soc_hostless_component = {
	.name		= DRV_NAME,
	.ops		= &msm_pcm_hostless_ops,
};

static int msm_pcm_hostless_probe(struct platform_device *pdev)
{

	pr_debug("%s: dev name %s\n", __func__, dev_name(&pdev->dev));
	return snd_soc_register_component(&pdev->dev,
				&msm_soc_hostless_component,
				NULL, 0);
}

static void msm_pcm_hostless_remove(struct platform_device *pdev)
{
	snd_soc_unregister_component(&pdev->dev);
	return;
}

static const struct of_device_id msm_pcm_hostless_dt_match[] = {
	{.compatible = "qcom,msm-pcm-hostless"},
	{}
};

static struct platform_driver msm_pcm_hostless_driver = {
	.driver = {
		.name = "msm-pcm-hostless",
		.owner = THIS_MODULE,
		.of_match_table = msm_pcm_hostless_dt_match,
		.suppress_bind_attrs = true,
	},
	.probe = msm_pcm_hostless_probe,
	.remove = msm_pcm_hostless_remove,
};

int __init msm_pcm_hostless_init(void)
{
	return platform_driver_register(&msm_pcm_hostless_driver);
}

void msm_pcm_hostless_exit(void)
{
	platform_driver_unregister(&msm_pcm_hostless_driver);
}

MODULE_DESCRIPTION("Hostless platform driver");
MODULE_LICENSE("GPL v2");
