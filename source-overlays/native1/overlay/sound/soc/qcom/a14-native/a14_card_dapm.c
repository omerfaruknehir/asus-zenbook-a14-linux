// SPDX-License-Identifier: GPL-2.0-only
#include <linux/slab.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>
#include "a14_native.h"

static const struct snd_soc_dapm_widget card_widgets[]={SND_SOC_DAPM_HP("Headphone Jack",NULL),SND_SOC_DAPM_MIC("Mic Jack",NULL)};
static const struct snd_soc_dapm_route card_routes[]={
 {"SpkrLeft IN",NULL,"WSA WSA_SPK1 OUT"},{"SpkrRight IN",NULL,"WSA WSA_SPK2 OUT"},
 {"IN1_HPHL",NULL,"HPHL_OUT"},{"IN2_HPHR",NULL,"HPHR_OUT"},
 {"AMIC2",NULL,"MIC BIAS2"},{"VA DMIC0",NULL,"MIC BIAS1"},{"VA DMIC1",NULL,"MIC BIAS1"},
 {"VA DMIC0",NULL,"VA MIC BIAS1"},{"VA DMIC1",NULL,"VA MIC BIAS1"},
 {"VA DMIC0",NULL,"vdd-micb"},{"VA DMIC1",NULL,"vdd-micb"},
 {"TX SWR_INPUT1",NULL,"ADC2_OUTPUT"},
};
int a14_configure_card_dapm(struct snd_soc_card *card, const char *left, const char *right)
{
 struct snd_soc_codec_conf *conf;

 conf = devm_kcalloc(card->dev, 3, sizeof(*conf), GFP_KERNEL);
 if (!conf)
  return -ENOMEM;

 conf[0].dlc.name = left;
 conf[0].name_prefix = "SpkrLeft";
 conf[1].dlc.name = right;
 conf[1].name_prefix = "SpkrRight";
 conf[2].dlc.name = "a14-wsa_macro";
 conf[2].name_prefix = "WSA";
 card->codec_conf = conf;
 card->num_configs = 3;
 card->dapm_widgets = card_widgets;
 card->num_dapm_widgets = ARRAY_SIZE(card_widgets);
 card->dapm_routes = card_routes;
 card->num_dapm_routes = ARRAY_SIZE(card_routes);
 return 0;
}
