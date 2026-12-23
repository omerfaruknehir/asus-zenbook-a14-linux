/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef A14_NATIVE_AUDIO_H
#define A14_NATIVE_AUDIO_H
#include <linux/device.h>
#include <linux/property.h>
#include <linux/pm_clock.h>
#include <linux/soundwire/sdw.h>
#include <sound/soc.h>
struct clk_hw;
struct lpi_pinctrl_variant_data;
struct wcd_common;
struct wcd_mbhc_config;
const struct lpi_pinctrl_variant_data *a14_lpi_data(void);
int a14_pm_clks_add(struct device *dev);
int a14_macro_clk_publish(struct device *dev, struct clk_hw *hw);
int a14_sdw_add_slaves(struct sdw_bus *bus, struct device *dev);
int a14_sdw_supply_aliases(struct device *dev);
int a14_swr_speaker_vi_start(struct snd_soc_pcm_runtime *rtd,
			     struct sdw_stream_runtime **vi);
void a14_swr_speaker_vi_stop(struct snd_soc_pcm_runtime *rtd,
			      struct sdw_stream_runtime **vi);
int a14_swr_speaker_cps_start(struct snd_soc_pcm_runtime *rtd,
			     struct sdw_stream_runtime **cps);
void a14_swr_speaker_cps_stop(struct snd_soc_pcm_runtime *rtd,
			      struct sdw_stream_runtime **cps);
int a14_swr_speaker_feedback_validate(struct snd_soc_pcm_runtime *rtd,
				    struct sdw_stream_runtime *vi,
				    struct sdw_stream_runtime *cps);
int a14_speaker_feedback_arm(struct snd_pcm_substream *substream, struct snd_soc_dai *dai);
int a14_wsa_vi_set(struct snd_soc_component *component, bool enable);
struct fwnode_handle *a14_wcd_node(bool tx);
int a14_card_links(struct snd_soc_card *card);
int a14_configure_card_dapm(struct snd_soc_card *card, const char *left, const char *right);
int a14_acpi_audio_dma_configure(struct device *dev);
int a14_acpi_audio_enable_supplies(void);
int a14_acpi_audio_dma_validate(struct device *dev);
int a14_wcd_enable_supplies(struct device *dev);
int a14_parse_micbias_info(struct wcd_common *common);
int a14_get_micb_vout_ctl_val(struct device *dev, u32 mv);
int a14_parse_mbhc_data(struct device *dev, struct wcd_mbhc_config *cfg);
int a14_register_va(void);
void a14_unregister_va(void);
int a14_register_rx(void);
void a14_unregister_rx(void);
int a14_register_tx(void);
void a14_unregister_tx(void);
int a14_register_wsa(void);
void a14_unregister_wsa(void);
int a14_register_lpi(void);
void a14_unregister_lpi(void);
int a14_register_swr(void);
void a14_unregister_swr(void);
int a14_register_wsa_codec(void);
void a14_unregister_wsa_codec(void);
int a14_register_wcd_sdw(void);
void a14_unregister_wcd_sdw(void);
int a14_register_wcd_codec(void);
void a14_unregister_wcd_codec(void);
int a14_register_fe(void);
void a14_unregister_fe(void);
int a14_fe_system_quiesce(struct snd_pcm_substream *substream);
int a14_fe_compr_system_quiesce(struct snd_compr_stream *stream);
int a14_wsa_system_quiesce(struct snd_soc_dai *dai);
int q6apm_lpass_system_quiesce(struct device *dev);
int a14_register_card(void);
void a14_unregister_card(void);
#endif
