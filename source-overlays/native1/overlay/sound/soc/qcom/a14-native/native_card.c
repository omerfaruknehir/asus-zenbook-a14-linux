#include "a14_native.h"
// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2023, Linaro Limited

#include <dt-bindings/sound/qcom,q6afe.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/soundwire/sdw.h>
#include <linux/thermal.h>
#include <sound/pcm.h>
#include <sound/compress_driver.h>
#include <sound/core.h>
#include <linux/pm.h>
#include <sound/control.h>
#include <sound/jack.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>

#include "common.h"
#include "audioreach.h"
#include "qdsp6/q6afe.h"
#include "qdsp6/q6dsp-common.h"
#include "sdw.h"

struct x1e80100_snd_data {
	bool stream_prepared[AFE_PORT_MAX];
	struct snd_soc_card *card;
	struct snd_soc_jack jack;
	struct snd_soc_jack dp_jack[8];
	bool jack_setup;
	struct sdw_stream_runtime *speaker_vi;
	struct sdw_stream_runtime *speaker_cps;
};

static int a14_speaker_thermal_map(struct snd_soc_pcm_runtime *rtd)
{
	struct thermal_zone_device *zones[2];
	int i;

	for (i = 0; i < ARRAY_SIZE(zones); i++) {
		struct sdw_slave *amp = dev_to_sdw_dev(snd_soc_rtd_to_codec(rtd, i)->dev);
		char name[THERMAL_NAME_LENGTH];

		snprintf(name, sizeof(name), "wsa-%d-%u", amp->bus->id, amp->id.unique_id);
		zones[i] = thermal_zone_get_zone_by_name(name);
		if (IS_ERR(zones[i]))
			return PTR_ERR(zones[i]);
	}
	return audioreach_sp_register_speaker_map(zones, ARRAY_SIZE(zones));
}

static void x1e80100_snd_exit(struct snd_soc_pcm_runtime *rtd)
{
	if (snd_soc_rtd_to_cpu(rtd, 0)->id == WSA_CODEC_DMA_RX_0)
		audioreach_sp_register_speaker_map(NULL, 0);
}

static int x1e80100_snd_init(struct snd_soc_pcm_runtime *rtd)
{
	struct x1e80100_snd_data *data = snd_soc_card_get_drvdata(rtd->card);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	struct snd_soc_card *card = rtd->card;
	struct snd_soc_jack *dp_jack = NULL;
	int dp_pcm_id = 0;
	int ret;

	switch (cpu_dai->id) {
	case WSA_CODEC_DMA_RX_0:
		ret = a14_speaker_thermal_map(rtd);
		if (ret)
			return ret;
		fallthrough;
	case WSA_CODEC_DMA_RX_1:
		/*
		 * Set limit of -3 dB on Digital Volume and 0 dB on PA Volume
		 * to reduce the risk of speaker damage until we have active
		 * speaker protection in place.
		 */
		snd_soc_limit_volume(card, "WSA WSA_RX0 Digital Volume", 81);
		snd_soc_limit_volume(card, "WSA WSA_RX1 Digital Volume", 81);
		snd_soc_limit_volume(card, "WSA2 WSA_RX0 Digital Volume", 81);
		snd_soc_limit_volume(card, "WSA2 WSA_RX1 Digital Volume", 81);
		snd_soc_limit_volume(card, "SpkrLeft PA Volume", 6);
		snd_soc_limit_volume(card, "SpkrRight PA Volume", 6);
		snd_soc_limit_volume(card, "WooferLeft PA Volume", 6);
		snd_soc_limit_volume(card, "TweeterLeft PA Volume", 6);
		snd_soc_limit_volume(card, "WooferRight PA Volume", 6);
		snd_soc_limit_volume(card, "TweeterRight PA Volume", 6);
		break;
	case DISPLAY_PORT_RX_0:
		dp_pcm_id = 0;
		dp_jack = &data->dp_jack[dp_pcm_id];
		break;
	case DISPLAY_PORT_RX_1 ... DISPLAY_PORT_RX_7:
		dp_pcm_id = cpu_dai->id - DISPLAY_PORT_RX_1 + 1;
		dp_jack = &data->dp_jack[dp_pcm_id];
		break;
	default:
		break;
	}

	if (dp_jack)
		return qcom_snd_dp_jack_setup(rtd, dp_jack, dp_pcm_id);

	return qcom_snd_wcd_jack_setup(rtd, &data->jack, &data->jack_setup);
}

static int x1e80100_be_hw_params_fixup(struct snd_soc_pcm_runtime *rtd,
				     struct snd_pcm_hw_params *params)
{
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	struct snd_interval *rate = hw_param_interval(params,
						      SNDRV_PCM_HW_PARAM_RATE);
	struct snd_interval *channels = hw_param_interval(params,
							  SNDRV_PCM_HW_PARAM_CHANNELS);

	rate->min = rate->max = 48000;
	if (cpu_dai->id == WSA_CODEC_DMA_RX_0) {
		/* The two mono amplifiers form one stereo backend. */
		*rate = (struct snd_interval) {
			.min = 48000, .max = 48000, .integer = 1,
		};
		*channels = (struct snd_interval) {
			.min = 2, .max = 2, .integer = 1,
		};
		if (snd_mask_empty(hw_param_mask(params, SNDRV_PCM_HW_PARAM_FORMAT)))
			snd_mask_set_format(hw_param_mask(params, SNDRV_PCM_HW_PARAM_FORMAT),
					    SNDRV_PCM_FORMAT_S16_LE);
	}
	switch (cpu_dai->id) {
	case TX_CODEC_DMA_TX_0:
	case TX_CODEC_DMA_TX_1:
	case TX_CODEC_DMA_TX_2:
	case TX_CODEC_DMA_TX_3:
		channels->min = 1;
		break;
	default:
		break;
	}

	return 0;
}

static int x1e80100_snd_hw_map_channels(unsigned int *ch_map, int num)
{
	switch (num) {
	case 1:
		ch_map[0] = PCM_CHANNEL_FC;
		break;
	case 2:
		ch_map[0] = PCM_CHANNEL_FL;
		ch_map[1] = PCM_CHANNEL_FR;
		break;
	case 3:
		ch_map[0] = PCM_CHANNEL_FL;
		ch_map[1] = PCM_CHANNEL_FR;
		ch_map[2] = PCM_CHANNEL_FC;
		break;
	case 4:
		ch_map[0] = PCM_CHANNEL_FL;
		ch_map[1] = PCM_CHANNEL_LB;
		ch_map[2] = PCM_CHANNEL_FR;
		ch_map[3] = PCM_CHANNEL_RB;
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int a14_speaker_feedback_prepare(struct snd_soc_pcm_runtime *rtd,
					 struct x1e80100_snd_data *data)
{
	struct snd_soc_component *macro = snd_soc_rtd_to_codec(rtd, 3)->component;
	int ret;

	if (data->speaker_vi && data->speaker_cps)
		return 0;
	if (data->speaker_vi || data->speaker_cps)
		return -EUCLEAN;

	ret = a14_wsa_vi_set(macro, true);
	if (ret)
		goto disable;
	ret = a14_swr_speaker_vi_start(rtd, &data->speaker_vi);
	if (ret)
		goto disable;
	ret = a14_swr_speaker_cps_start(rtd, &data->speaker_cps);
	if (ret) {
		a14_swr_speaker_vi_stop(rtd, &data->speaker_vi);
		goto disable;
	}
	dev_info(rtd->dev, "A14 speaker VI and CPS configured\n");
	return 0;

disable:
	a14_wsa_vi_set(macro, false);
	return dev_err_probe(rtd->dev, ret, "A14 speaker VI startup failed\n");
}


int a14_speaker_feedback_arm(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct x1e80100_snd_data *data;
	int ret, left, right;

	if (!rtd || !rtd->dai_link || !rtd->card)
		return -EINVAL;
	if (snd_soc_rtd_to_cpu(rtd, 0)->id != WSA_CODEC_DMA_RX_0)
		return 0;
	if (rtd->dai_link->num_cpus != 1 || rtd->dai_link->num_codecs != 4 ||
	    (dai != snd_soc_rtd_to_codec(rtd, 0) && dai != snd_soc_rtd_to_codec(rtd, 1)))
		return -EINVAL;
	data = snd_soc_card_get_drvdata(rtd->card);
	if (!data || !data->speaker_vi || !data->speaker_cps)
		return -EINVAL;
	ret = a14_swr_speaker_feedback_validate(rtd, data->speaker_vi, data->speaker_cps);
	if (ret)
		return ret;
	left = sdw_read_no_pm(dev_to_sdw_dev(snd_soc_rtd_to_codec(rtd, 0)->dev), 0x3430);
	if (left < 0)
		return left;
	right = sdw_read_no_pm(dev_to_sdw_dev(snd_soc_rtd_to_codec(rtd, 1)->dev), 0x3430);
	if (right < 0)
		return right;
	if (!((left | right) & BIT(0)))
		return a14_wsa_vi_set(snd_soc_rtd_to_codec(rtd, 3)->component, true);
	return 0;
}

static int x1e80100_snd_prepare(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	struct x1e80100_snd_data *data = snd_soc_card_get_drvdata(rtd->card);
	unsigned int channels = params_channels(&rtd->dpcm[substream->stream].hw_params);
	unsigned int rx_slot[4];
	int ret;

	switch (cpu_dai->id) {
	case WSA_CODEC_DMA_RX_0:
	case WSA_CODEC_DMA_RX_1:
		ret = x1e80100_snd_hw_map_channels(rx_slot, channels);
		if (ret)
			return ret;

		ret = snd_soc_dai_set_channel_map(cpu_dai, 0, NULL,
						  channels, rx_slot);
		if (ret)
			return ret;
		break;
	default:
		break;
	}

	ret = qcom_snd_sdw_prepare(substream, &data->stream_prepared[cpu_dai->id]);
	if (ret || cpu_dai->id != WSA_CODEC_DMA_RX_0)
		return ret;
	ret = a14_speaker_feedback_prepare(rtd, data);
	if (ret)
		qcom_snd_sdw_hw_free(substream, &data->stream_prepared[cpu_dai->id]);
	return ret;
}

static int x1e80100_snd_hw_free(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct x1e80100_snd_data *data = snd_soc_card_get_drvdata(rtd->card);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);

	if (cpu_dai->id == WSA_CODEC_DMA_RX_0 && (data->speaker_vi || data->speaker_cps)) {
		a14_swr_speaker_cps_stop(rtd, &data->speaker_cps);
		a14_swr_speaker_vi_stop(rtd, &data->speaker_vi);
		a14_wsa_vi_set(snd_soc_rtd_to_codec(rtd, 3)->component, false);
	}
	return qcom_snd_sdw_hw_free(substream, &data->stream_prepared[cpu_dai->id]);
}

static const struct snd_soc_ops x1e80100_be_ops = {
	.startup = qcom_snd_sdw_startup,
	.shutdown = qcom_snd_sdw_shutdown,
	.hw_free = x1e80100_snd_hw_free,
	.prepare = x1e80100_snd_prepare,
};

static void x1e80100_add_be_ops(struct snd_soc_card *card)
{
	struct snd_soc_dai_link *link;
	int i;

	for_each_card_prelinks(card, i, link) {
		if (link->no_pcm == 1) {
			link->init = x1e80100_snd_init;
			link->exit = x1e80100_snd_exit;
			link->be_hw_params_fixup = x1e80100_be_hw_params_fixup;
			link->ops = &x1e80100_be_ops;
		}
	}
}

static int x1e80100_platform_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card;
	struct x1e80100_snd_data *data;
	struct device *dev = &pdev->dev;
	int ret;

	card = devm_kzalloc(dev, sizeof(*card), GFP_KERNEL);
	if (!card)
		return -ENOMEM;
	/* Allocate the private data */
	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	card->owner = THIS_MODULE;
	card->dev = dev;
	dev_set_drvdata(dev, card);
	snd_soc_card_set_drvdata(card, data);

	ret = a14_card_links(card);
	if (ret)
		return ret;

	card->driver_name = "x1e80100-a14-m";
	ret = snd_ctl_led_request();
	if (ret)
		dev_warn(dev, "Audio LED control layer unavailable: %d\n", ret);
	x1e80100_add_be_ops(card);

	ret = devm_snd_soc_register_card(dev, card);
	if (ret)
		return dev_err_probe(dev, ret, "native AudioReach card registration failed\n");
	return 0;
}

/* All userspace streams are frozen before the device suspend phase. */
static int a14_audio_suspend_streams(struct snd_soc_card *card)
{
	struct snd_soc_pcm_runtime *rtd;
	int ret;

	for_each_card_rtds(card, rtd) {
		if (rtd->dai_link->no_pcm)
			continue;
		if (rtd->pcm) {
			ret = snd_pcm_suspend_all(rtd->pcm);
			if (ret)
				return ret;
		}
	}
	for_each_card_rtds(card, rtd) {
		struct snd_compr_stream *stream;

		if (!rtd->compr)
			continue;
		guard(mutex)(&rtd->compr->lock);
		if (list_empty(&rtd->compr->open_list))
			continue;
		stream = rtd->mark_compr_startup;
		if (!stream || stream->device != rtd->compr || !stream->runtime)
			return -EUCLEAN;
		switch (stream->runtime->state) {
		case SNDRV_PCM_STATE_OPEN:
		case SNDRV_PCM_STATE_SETUP:
		case SNDRV_PCM_STATE_PREPARED:
			break;
		default:
			ret = stream->ops->trigger(stream, SNDRV_PCM_TRIGGER_STOP);
			if (ret)
				return ret;
			stream->partial_drain = false;
			stream->metadata_set = false;
			stream->pause_in_draining = false;
			snd_compr_drain_notify(stream);
			stream->runtime->total_bytes_available = 0;
			stream->runtime->total_bytes_transferred = 0;
			break;
		}
		ret = a14_fe_compr_system_quiesce(stream);
		if (ret)
			return ret;
	}
	return 0;
}

static int a14_audio_quiesce_frontends(struct snd_soc_card *card)
{
	struct snd_soc_pcm_runtime *rtd;
	struct snd_pcm_substream *substream;
	int stream, ret;

	for_each_card_rtds(card, rtd) {
		if (rtd->dai_link->no_pcm || !rtd->pcm)
			continue;
		guard(mutex)(&rtd->pcm->open_mutex);
		for_each_pcm_streams(stream) {
			for (substream = rtd->pcm->streams[stream].substream;
			     substream; substream = substream->next) {
				ret = a14_fe_system_quiesce(substream);
				if (ret)
					return ret;
			}
		}
	}
	return 0;
}

static int a14_audio_quiesce_speaker(struct snd_soc_card *card)
{
	struct x1e80100_snd_data *data = snd_soc_card_get_drvdata(card);
	struct snd_soc_pcm_runtime *rtd;
	int i, ret;

	if (!data->stream_prepared[WSA_CODEC_DMA_RX_0] &&
	    !data->speaker_vi && !data->speaker_cps)
		return 0;
	for_each_card_rtds(card, rtd) {
		if (!rtd->dai_link->no_pcm ||
		    snd_soc_rtd_to_cpu(rtd, 0)->id != WSA_CODEC_DMA_RX_0)
			continue;
		if (rtd->dai_link->num_codecs != 4)
			return -EUCLEAN;
		for (i = 0; i < 2; i++) {
			ret = a14_wsa_system_quiesce(snd_soc_rtd_to_codec(rtd, i));
			if (ret)
				return ret;
		}
		return 0;
	}
	return -ENODEV;
}

/* A full-card suspend ends every running/paused DPCM transport. Keep the
 * configured links, users and hw_params, but make the next prepare rebuild
 * the stopped ports. The BE stream lock protects its trigger counters.
 */
static int a14_audio_dpcm_quiesce(struct snd_soc_card *card)
{
	struct snd_soc_pcm_runtime *rtd;
	struct snd_soc_dpcm_runtime *dpcm;
	struct snd_pcm_substream *substream;
	int stream;

	snd_soc_dpcm_mutex_lock(card);
	for_each_card_rtds(card, rtd) {
		for_each_pcm_streams(stream) {
			dpcm = &rtd->dpcm[stream];
			if (dpcm->runtime_update != SND_SOC_DPCM_UPDATE_NO ||
			    dpcm->trigger_pending ||
			    (rtd->dai_link->no_pcm && dpcm->be_start) ||
			    dpcm->state == SND_SOC_DPCM_STATE_START) {
				snd_soc_dpcm_mutex_unlock(card);
				return -EBUSY;
			}
		}
	}
	for_each_card_rtds(card, rtd) {
		for_each_pcm_streams(stream) {
			dpcm = &rtd->dpcm[stream];
			if (rtd->dai_link->no_pcm) {
				substream = snd_soc_dpcm_get_substream(rtd, stream);
				if (!substream)
					continue;
				snd_pcm_stream_lock(substream);
				dpcm->be_pause = 0;
				if (dpcm->state == SND_SOC_DPCM_STATE_PREPARE ||
				    dpcm->state == SND_SOC_DPCM_STATE_PAUSED ||
				    dpcm->state == SND_SOC_DPCM_STATE_STOP)
					dpcm->state = SND_SOC_DPCM_STATE_SUSPEND;
				snd_pcm_stream_unlock(substream);
			} else {
				dpcm->fe_pause = false;
				if (dpcm->state == SND_SOC_DPCM_STATE_PREPARE ||
				    dpcm->state == SND_SOC_DPCM_STATE_PAUSED)
					dpcm->state = SND_SOC_DPCM_STATE_STOP;
			}
		}
	}
	snd_soc_dpcm_mutex_unlock(card);
	return 0;
}

static int a14_audio_system_suspend(struct device *dev)
{
	struct snd_soc_card *card = dev_get_drvdata(dev);
	struct snd_soc_component *component;
	struct device *be = NULL;
	int ret;

	if (!snd_soc_card_is_instantiated(card))
		return 0;
	ret = snd_power_wait(card->snd_card);
	if (ret)
		return ret;
	for_each_card_components(card, component) {
		if (component->dev != dev && !component->card_device_link)
			return -ENOLINK;
		if (component->driver->name &&
		    !strcmp(component->driver->name, "q6apm-be-dai-component"))
			be = component->dev;
	}
	if (!be)
		return -ENODEV;

	ret = a14_audio_quiesce_speaker(card);
	if (ret)
		goto fail;
	ret = a14_audio_suspend_streams(card);
	if (ret)
		goto fail;
	ret = a14_audio_dpcm_quiesce(card);
	if (ret)
		goto fail;
	ret = a14_audio_quiesce_frontends(card);
	if (ret)
		goto fail;
	ret = q6apm_lpass_system_quiesce(be);
	if (ret)
		goto fail;
	ret = snd_soc_suspend(dev);
	if (ret)
		goto fail;
	dev_info(dev, "A14 audio: PCM and DSP graphs quiesced for system sleep\n");
	return 0;
fail:
	dev_err(dev, "A14 audio: system sleep quiesce failed: %d\n", ret);
	return ret;
}

static const struct dev_pm_ops a14_audio_pm_ops = {
	.suspend = a14_audio_system_suspend,
	.resume = snd_soc_resume,
};

static const struct of_device_id snd_x1e80100_dt_match[] = {
	{ .compatible = "qcom,x1e80100-sndcard", .data = "x1e80100" },
	{ .compatible = "qcom,glymur-sndcard", .data = "glymur" },
	{}
};

static struct platform_driver snd_x1e80100_driver = {
	.probe  = x1e80100_platform_probe,
	.driver = {
		.name = "a14-snd-x1e80100",
		.pm = &a14_audio_pm_ops,

	},
};
int a14_register_card(void) { return platform_driver_register(&snd_x1e80100_driver); }
void a14_unregister_card(void) { platform_driver_unregister(&snd_x1e80100_driver); }
MODULE_AUTHOR("Srinivas Kandagatla <srinivas.kandagatla@linaro.org");
MODULE_AUTHOR("Krzysztof Kozlowski <krzysztof.kozlowski@linaro.org>");
MODULE_DESCRIPTION("Qualcomm X1E80100 ASoC Machine Driver");
MODULE_LICENSE("GPL");
