/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __X1E_USB4_CHECKED_MUX_H__
#define __X1E_USB4_CHECKED_MUX_H__

/* The native X1E RX/SYS selectors use encodings 0 and 2. */
static int x1e_usb4_mux_read_parent(struct clk_regmap_mux *mux, u8 *index)
{
	unsigned int val;
	int ret;

	if (mux->width != 2 || mux->shift || !mux->parent_map ||
	    mux->parent_map[0].cfg != 0 || mux->parent_map[1].cfg != 2)
		return -EINVAL;
	ret = regmap_read(mux->clkr.regmap, mux->reg, &val);
	if (ret)
		return ret;
	switch (val & GENMASK(1, 0)) {
	case 0:
		*index = 0;
		return 0;
	case 2:
		*index = 1;
		return 0;
	default:
		return -EIO;
	}
}

static int x1e_usb4_mux_gate_off(struct clk_regmap_mux *mux)
{
	unsigned int reg, val;
	int ret;

	/* Actual downstream branch-enable registers, not unreliable halt bits. */
	switch (mux->reg) {
	case 0x9f0ac: reg = 0x9f0b0; break;
	case 0x9f0bc: reg = 0x9f0c0; break;
	case 0x9f0e4: reg = 0x9f054; break;
	case 0x2b0ac: reg = 0x2b0b0; break;
	case 0x2b0bc: reg = 0x2b0c0; break;
	case 0x2b0e4: reg = 0x2b054; break;
	default:
		return -EINVAL;
	}
	ret = regmap_read(mux->clkr.regmap, reg, &val);
	if (ret)
		return ret;
	return val & BIT(0) ? -EBUSY : 0;
}

static int x1e_usb4_mux_write_parent(struct clk_regmap_mux *mux, u8 index)
{
	u8 actual;
	int ret;

	ret = regmap_update_bits(mux->clkr.regmap, mux->reg, GENMASK(1, 0),
				 mux->parent_map[index].cfg);
	if (ret)
		return ret;
	ret = x1e_usb4_mux_read_parent(mux, &actual);
	if (ret)
		return ret;
	return actual == index ? 0 : -EIO;
}

static int x1e_usb4_mux_set_parent(struct clk_hw *hw, u8 index)
{
	struct clk_regmap_mux *mux =
		container_of(to_clk_regmap(hw), struct clk_regmap_mux, clkr);
	u8 old, actual;
	int ret;

	if (index >= 2)
		return -EINVAL;
	ret = x1e_usb4_mux_read_parent(mux, &old);
	if (ret)
		return ret;
	if (old == index)
		return 0;

	ret = x1e_usb4_mux_gate_off(mux);
	if (ret)
		return ret;
	ret = x1e_usb4_mux_write_parent(mux, index);
	if (!ret)
		return 0;

	/* A failed write or readback may nevertheless have changed hardware. */
	if (!x1e_usb4_mux_read_parent(mux, &actual) && actual == old)
		return ret;

	/* Never change a selector if another owner has enabled the branch. */
	if (x1e_usb4_mux_gate_off(mux) ||
	    x1e_usb4_mux_write_parent(mux, old))
		return -EUCLEAN;

	return ret;
}

static u8 x1e_usb4_mux_get_parent(struct clk_hw *hw)
{
	struct clk_regmap_mux *mux =
		container_of(to_clk_regmap(hw), struct clk_regmap_mux, clkr);
	u8 actual;

	if (x1e_usb4_mux_read_parent(mux, &actual))
		return U8_MAX;
	return actual;
}

static int x1e_usb4_mux_determine_rate(struct clk_hw *hw,
				      struct clk_rate_request *req)
{
	return clk_regmap_mux_closest_ops.determine_rate(hw, req);
}

static const struct clk_ops x1e_usb4_checked_mux_ops = {
	.get_parent = x1e_usb4_mux_get_parent,
	.set_parent = x1e_usb4_mux_set_parent,
	.determine_rate = x1e_usb4_mux_determine_rate,
};

static int x1e_usb4_check_rx_parent(struct x1e_usb_gcc *gcc, struct clk_hw *hw,
				    unsigned int port, unsigned int lane,
				    unsigned int index)
{
	struct clk_regmap_mux *mux;
	u8 actual;
	int ret;

	if (port >= 2 || lane >= 2 || index >= 2 || !hw ||
	    gcc->usb4_rx_mux[port][lane] != hw)
		return -EINVAL;
	mux = container_of(to_clk_regmap(hw), struct clk_regmap_mux, clkr);
	ret = x1e_usb4_mux_read_parent(mux, &actual);
	if (ret)
		return ret;
	return actual == index ? 0 : -EIO;
}

#endif
