/* SPDX-License-Identifier: GPL-2.0-only */
#define A14_MIC_DEC_MASK (BIT(VA_MACRO_DEC0) | BIT(VA_MACRO_DEC1))

/* mic_lock serializes the user switch and ASoC stream mute. */
static int a14_va_mute_apply(struct va_macro *va, unsigned long mask,
			     bool mic_muted, int changed_dai, bool stream_muted)
{
	unsigned int old[VA_MACRO_DEC_MAX];
	unsigned long written = 0;
	unsigned int dec, dai, reg, value;
	bool mute;
	int ret, restore;

	for_each_set_bit(dec, &mask, VA_MACRO_DEC_MAX) {
		reg = CDC_VA_TX0_TX_PATH_CTL + VA_MACRO_TX_PATH_OFFSET * dec;
		ret = regmap_read(va->regmap, reg, &old[dec]);
		if (ret)
			goto rollback;

		mute = mic_muted && (A14_MIC_DEC_MASK & BIT(dec));
		for (dai = 0; dai < VA_MACRO_MAX_DAIS; dai++) {
			if (!(READ_ONCE(va->active_ch_mask[dai]) & BIT(dec)))
				continue;
			mute |= dai == changed_dai ? stream_muted : va->stream_muted[dai];
		}
		value = mute ? CDC_VA_TX_PATH_PGA_MUTE_EN : 0;
		/* Track attempted writes too: a failed bus operation can be ambiguous. */
		written |= BIT(dec);
		ret = regmap_update_bits(va->regmap, reg,
					 CDC_VA_TX_PATH_PGA_MUTE_EN_MASK, value);
		if (ret)
			goto rollback;
	}
	return 0;

rollback:
	for_each_set_bit(dec, &written, VA_MACRO_DEC_MAX) {
		reg = CDC_VA_TX0_TX_PATH_CTL + VA_MACRO_TX_PATH_OFFSET * dec;
		restore = regmap_update_bits(va->regmap, reg,
				CDC_VA_TX_PATH_PGA_MUTE_EN_MASK, old[dec]);
		if (restore)
			dev_err(va->dev, "VA mute rollback failed: %d\n", restore);
	}
	return ret;
}

static int a14_va_mic_get(struct snd_kcontrol *kcontrol,
			  struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *comp = snd_kcontrol_chip(kcontrol);
	struct va_macro *va = snd_soc_component_get_drvdata(comp);

	guard(mutex)(&va->mic_lock);
	ucontrol->value.integer.value[0] = !va->mic_muted;
	return 0;
}

static int a14_va_mic_put(struct snd_kcontrol *kcontrol,
			  struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *comp = snd_kcontrol_chip(kcontrol);
	struct va_macro *va = snd_soc_component_get_drvdata(comp);
	long enabled = ucontrol->value.integer.value[0];
	int ret;

	if (enabled != 0 && enabled != 1)
		return -EINVAL;
	ret = pm_runtime_resume_and_get(va->dev);
	if (ret < 0)
		return ret;
	scoped_guard(mutex, &va->mic_lock) {
		if (va->mic_muted == !enabled) {
			ret = 0;
		} else {
			ret = a14_va_mute_apply(va, A14_MIC_DEC_MASK, !enabled, -1, false);
			if (!ret) {
				va->mic_muted = !enabled;
				ret = 1;
			}
		}
	}
	pm_runtime_put_autosuspend(va->dev);
	return ret;
}
