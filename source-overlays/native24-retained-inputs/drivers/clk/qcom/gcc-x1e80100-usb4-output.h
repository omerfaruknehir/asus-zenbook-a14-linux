/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Hamoa GCC physical clock counter. Selector IDs and counter layout from
 * linux-msm/debugcc, platforms/hamoa.c (BSD-3-Clause), commit
 * 9d4254e95b073aec3dc8621d024f74369c2cffe4.
 */
#ifndef __X1E_USB4_OUTPUT_H__
#define __X1E_USB4_OUTPUT_H__

#include <linux/iopoll.h>
#include <linux/mutex.h>

#define X1E_MEASURE_DIV		0x62000
#define X1E_MEASURE_GATE		0x62004
#define X1E_MEASURE_XO		0x62008
#define X1E_MEASURE_MUX		0x62024
#define X1E_MEASURE_CTL		0x62048
#define X1E_MEASURE_STATUS	0x6204c
#define X1E_MEASURE_START	BIT(20)
#define X1E_MEASURE_DONE	BIT(25)
#define X1E_MEASURE_COUNT	GENMASK(24, 0)
#define X1E_MEASURE_TICKS	GENMASK(19, 0)
#define X1E_MEASURE_CTL_MASK	(X1E_MEASURE_TICKS | X1E_MEASURE_START)

struct x1e_usb4_measure {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;
	bool active[2];
	bool fault;
};

struct x1e_usb4_output_desc {
	const char *name;
	u16 tap;
	u8 port;
	u8 select;
	u32 mux_reg;
	u32 gate_reg;
	u32 gate_mask;
};

struct x1e_usb4_output {
	struct clk_hw hw;
	struct x1e_usb4_measure *measure;
	const struct x1e_usb4_output_desc *desc;
};

#define X1E_RAW(_name, _port, _tap) \
	{ .name = _name, .port = _port, .tap = _tap }
#define X1E_TAP(_name, _port, _tap, _mux, _sel, _gate, _mask) \
	{ .name = _name, .port = _port, .tap = _tap, .mux_reg = _mux, \
	  .select = _sel, .gate_reg = _gate, .gate_mask = _mask }

/*
 * Four direct PHY taps and five conditional branch observations per port.
 * A downstream tap is only valid when its actual mux selects that source.
 * P2RR2P uses the raw PCIe PIPE output; USB34 selector 3 uses PIPEGMUX.
 */
static const struct x1e_usb4_output_desc x1e_usb4_outputs[] = {
	X1E_RAW("qusb4phy_0_gcc_usb4_rx0_clk", 0, 0xe3),
	X1E_RAW("qusb4phy_0_gcc_usb4_rx1_clk", 0, 0xe4),
	X1E_RAW("usb4_0_phy_gcc_usb4_pcie_pipe_clk", 0, 0xe2),
	X1E_RAW("usb4_0_phy_gcc_usb4rtr_max_pipe_clk", 0, 0xe1),
	X1E_TAP("gcc_usb4_0_phy_dp0_gmux_clk_src", 0, 0xea,
		0x9f06c, 0, 0x9f060, BIT(0)),
	X1E_TAP("gcc_usb4_0_phy_dp1_gmux_clk_src", 0, 0xf3,
		0x9f114, 0, 0x9f108, BIT(0)),
	X1E_TAP("gcc_usb4_0_phy_pcie_pipegmux_clk_src", 0, 0xe8,
		0x9f104, 0, 0x52010, BIT(19)),
	X1E_TAP("gcc_usb4_0_phy_sys_pipegmux_clk_src", 0, 0xe9,
		0x9f0e4, 0, 0x9f054, BIT(0)),
	X1E_TAP("gcc_usb4_0_phy_pipegmux_clk_src", 0, 0xec,
		0x39070, 3, 0x9f0a4, BIT(0)),
	X1E_RAW("qusb4phy_1_gcc_usb4_rx0_clk", 1, 0x108),
	X1E_RAW("qusb4phy_1_gcc_usb4_rx1_clk", 1, 0x109),
	X1E_RAW("usb4_1_phy_gcc_usb4_pcie_pipe_clk", 1, 0x107),
	X1E_RAW("usb4_1_phy_gcc_usb4rtr_max_pipe_clk", 1, 0x106),
	X1E_TAP("gcc_usb4_1_phy_dp0_gmux_clk_src", 1, 0x10f,
		0x2b06c, 0, 0x2b060, BIT(0)),
	X1E_TAP("gcc_usb4_1_phy_dp1_gmux_clk_src", 1, 0x118,
		0x2b114, 0, 0x2b108, BIT(0)),
	X1E_TAP("gcc_usb4_1_phy_pcie_pipegmux_clk_src", 1, 0x10d,
		0x2b104, 0, 0x52028, BIT(0)),
	X1E_TAP("gcc_usb4_1_phy_sys_pipegmux_clk_src", 1, 0x10e,
		0x2b0e4, 0, 0x2b054, BIT(0)),
	X1E_TAP("gcc_usb4_1_phy_pipegmux_clk_src", 1, 0x111,
		0xa1070, 3, 0x2b0a4, BIT(0)),
};

#undef X1E_RAW
#undef X1E_TAP

static int x1e_usb4_measure_update(struct regmap *map, unsigned int reg,
				   unsigned int mask, unsigned int value)
{
	unsigned int actual;
	int ret;

	ret = regmap_update_bits(map, reg, mask, value & mask);
	if (ret)
		return ret;
	ret = regmap_read(map, reg, &actual);
	if (ret)
		return ret;
	return (actual & mask) == (value & mask) ? 0 : -EIO;
}

static int x1e_usb4_measure_ticks(struct regmap *map, unsigned int ticks,
				  unsigned int *count)
{
	unsigned int val;
	int ret;

	ret = x1e_usb4_measure_update(map, X1E_MEASURE_CTL,
				       X1E_MEASURE_CTL_MASK, ticks);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(map, X1E_MEASURE_STATUS, val,
				       !(val & X1E_MEASURE_DONE), 50, 20000);
	if (ret)
		return ret;
	ret = x1e_usb4_measure_update(map, X1E_MEASURE_CTL,
				       X1E_MEASURE_CTL_MASK,
				       ticks | X1E_MEASURE_START);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(map, X1E_MEASURE_STATUS, val,
				       val & X1E_MEASURE_DONE, 50, 40000);
	if (ret)
		return ret;
	*count = val & X1E_MEASURE_COUNT;
	return x1e_usb4_measure_update(map, X1E_MEASURE_CTL,
					X1E_MEASURE_CTL_MASK, ticks);
}

static unsigned long x1e_usb4_measure_rate(unsigned int short_count,
					    unsigned int full_count)
{
	u64 scaled;

	if (full_count <= short_count || full_count == X1E_MEASURE_COUNT)
		return 0;

	/* The reference is 19.2 MHz / 4, with a /2 measurement divider. */
	scaled = ((u64)full_count * 10 + 15) * 4800000;
	return 2 * div_u64(scaled, 0x10000 * 10 + 35);
}

static int x1e_usb4_output_selected(struct regmap *map,
				    const struct x1e_usb4_output_desc *desc)
{
	unsigned int val;
	int ret;

	if (!desc->gate_mask)
		return 0;
	ret = regmap_read(map, desc->mux_reg, &val);
	if (ret)
		return ret;
	if ((val & GENMASK(1, 0)) != desc->select)
		return -ENODATA;
	ret = regmap_read(map, desc->gate_reg, &val);
	if (ret)
		return ret;
	return (val & desc->gate_mask) ? 0 : -ENODATA;
}

static int x1e_usb4_measure_output(struct x1e_usb4_measure *m,
				   const struct x1e_usb4_output_desc *desc,
				   unsigned long *rate)
{
	static const struct {
		unsigned int reg, mask;
	} save[] = {
		{ X1E_MEASURE_CTL, X1E_MEASURE_CTL_MASK },
		{ X1E_MEASURE_GATE, BIT(0) },
		{ X1E_MEASURE_XO, BIT(0) },
		{ X1E_MEASURE_MUX, GENMASK(9, 0) },
		{ X1E_MEASURE_DIV, GENMASK(3, 0) },
	};
	unsigned int old[ARRAY_SIZE(save)], short_count, full_count, i;
	struct regmap *map = m->regmap;
	int ret, restore = 0;

	lockdep_assert_held(&m->lock);
	*rate = 0;
	if (desc->port >= ARRAY_SIZE(m->active) || desc->tap > GENMASK(9, 0))
		return -EINVAL;
	if (m->fault)
		return -EIO;
	if (!m->active[desc->port])
		return -ENODATA;
	ret = x1e_usb4_output_selected(map, desc);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(save); i++) {
		ret = regmap_read(map, save[i].reg, &old[i]);
		if (ret)
			return ret;
	}
	/* Do not take a debug counter already in use by another owner. */
	if ((old[0] & X1E_MEASURE_START) || (old[1] & BIT(0)))
		return -EBUSY;

	ret = x1e_usb4_measure_update(map, X1E_MEASURE_MUX,
				      GENMASK(9, 0), desc->tap);
	if (!ret)
		ret = x1e_usb4_measure_update(map, X1E_MEASURE_DIV,
					      GENMASK(3, 0), 1);
	if (!ret)
		ret = x1e_usb4_measure_update(map, X1E_MEASURE_XO, BIT(0), BIT(0));
	if (!ret)
		ret = x1e_usb4_measure_update(map, X1E_MEASURE_GATE, BIT(0), BIT(0));
	if (!ret)
		ret = x1e_usb4_measure_ticks(map, 0x1000, &short_count);
	if (!ret)
		ret = x1e_usb4_measure_ticks(map, 0x10000, &full_count);

	/* Stop counting, drop only the measurement gate, then restore inputs. */
	for (i = 0; i < ARRAY_SIZE(save); i++)
		if (x1e_usb4_measure_update(map, save[i].reg,
					     save[i].mask, old[i]))
			restore = -EUCLEAN;
	if (restore) {
		m->fault = true;
		m->active[0] = false;
		m->active[1] = false;
		dev_err(m->dev, "USB4 debug clock counter restore failed\n");
		return restore;
	}
	if (ret)
		return ret;

	ret = x1e_usb4_output_selected(map, desc);
	if (ret)
		return ret;
	*rate = x1e_usb4_measure_rate(short_count, full_count);
	return *rate ? 0 : -ENODATA;
}

static unsigned long x1e_usb4_output_recalc_rate(struct clk_hw *hw,
						 unsigned long parent_rate)
{
	struct x1e_usb4_output *output =
		container_of(hw, struct x1e_usb4_output, hw);
	struct x1e_usb4_measure *m = output->measure;
	unsigned long rate;

	guard(mutex)(&m->lock);
	if (x1e_usb4_measure_output(m, output->desc, &rate))
		return 0;
	return rate;
}

static const struct clk_ops x1e_usb4_output_ops = {
	.recalc_rate = x1e_usb4_output_recalc_rate,
};

static int x1e_usb4_measure_window(struct x1e_usb_gcc *gcc, unsigned int port,
				    bool active)
{
	struct x1e_usb4_measure *m = gcc->usb4_measure;

	if (!m || port >= ARRAY_SIZE(m->active))
		return -EINVAL;
	guard(mutex)(&m->lock);
	if (active && m->fault)
		return -EIO;
	m->active[port] = active;
	return 0;
}

static int x1e_usb4_register_outputs(struct device *dev, struct regmap *map,
				     struct x1e_usb_gcc *gcc)
{
	struct x1e_usb4_measure *m;
	unsigned int i;
	int ret;

	m = devm_kzalloc(dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	m->dev = dev;
	m->regmap = map;
	mutex_init(&m->lock);

	for (i = 0; i < ARRAY_SIZE(x1e_usb4_outputs); i++) {
		const struct x1e_usb4_output_desc *desc = &x1e_usb4_outputs[i];
		struct clk_init_data init = {
			.name = desc->name,
			.ops = &x1e_usb4_output_ops,
			.flags = CLK_GET_RATE_NOCACHE,
		};
		struct x1e_usb4_output *output;

		output = devm_kzalloc(dev, sizeof(*output), GFP_KERNEL);
		if (!output)
			return -ENOMEM;
		output->measure = m;
		output->desc = desc;
		output->hw.init = &init;
		ret = devm_clk_hw_register(dev, &output->hw);
		if (ret)
			return ret;
		ret = devm_clk_hw_register_clkdev_full(dev, &output->hw,
						       desc->name, NULL);
		if (ret)
			return ret;
	}
	gcc->usb4_measure = m;
	gcc->usb4_measure_window = x1e_usb4_measure_window;
	return 0;
}

#endif
