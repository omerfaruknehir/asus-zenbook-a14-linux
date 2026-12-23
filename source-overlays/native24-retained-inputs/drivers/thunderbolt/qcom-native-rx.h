/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __QCUSB4_NATIVE_RX_H__
#define __QCUSB4_NATIVE_RX_H__

#define NATIVE_RX_MASK (BIT(MUX_CLK_PHY_RX0) | BIT(MUX_CLK_PHY_RX1))
#define NATIVE_MUX_MASK GENMASK(NUM_MUX_CLKS - 1, 0)

static void qcusb4_native_mux_disable(struct qcom_usb4 *qcusb4,
				     unsigned long mask)
{
	int i;

	for (i = NUM_MUX_CLKS - 1; i >= 0; i--) {
		if (!(qcusb4->native_mux_mask & mask & BIT(i)))
			continue;
		clk_disable_unprepare(qcusb4->mux_clks[i].clk);
		qcusb4->native_mux_mask &= ~BIT(i);
	}
}

static int qcusb4_native_mux_enable(struct qcom_usb4 *qcusb4,
				   unsigned long mask)
{
	unsigned long acquired = 0;
	unsigned int i;
	int ret;

	for (i = 0; i < NUM_MUX_CLKS; i++) {
		if (!(mask & BIT(i)) || (qcusb4->native_mux_mask & BIT(i)))
			continue;
		ret = clk_prepare_enable(qcusb4->mux_clks[i].clk);
		if (ret) {
			qcusb4_native_mux_disable(qcusb4, acquired);
			return ret;
		}
		qcusb4->native_mux_mask |= BIT(i);
		acquired |= BIT(i);
	}
	return 0;
}

static bool qcusb4_native_parent_matches(struct qcom_usb4 *qcusb4,
					 unsigned int lane, struct clk *target)
{
	struct clk *mux = qcusb4->native_rx_mux[lane];
	struct clk *parent = clk_get_parent(mux);
	unsigned int index;

	if (IS_ERR_OR_NULL(parent) || !clk_is_match(parent, target))
		return false;
	if (clk_is_match(target, qcusb4->native_rx_parent[lane][0]))
		index = 0;
	else if (clk_is_match(target, qcusb4->native_rx_parent[lane][1]))
		index = 1;
	else
		return false;

	return !qcom_x1e_usb4_check_rx_parent(qcusb4->nhi.dev,
					    qcusb4->instance_idx, lane,
					    mux, index);
}

/* Both selectors change only with their downstream gates disabled. */
static int qcusb4_native_rx_select(struct qcom_usb4 *qcusb4, bool fast)
{
	struct clk *old[2], *target[2], *mux;
	unsigned long held = qcusb4->native_mux_mask & NATIVE_RX_MASK;
	unsigned int i;
	int ret, rollback = 0;
	bool changed = false;

	if (qcusb4->native_rx_fault)
		return -EIO;
	if (held && held != NATIVE_RX_MASK)
		goto invalid;
	if (fast && !held)
		return -EINVAL;

	for (i = 0; i < 2; i++) {
		mux = qcusb4->native_rx_mux[i];
		old[i] = clk_get_parent(mux);
		if (IS_ERR_OR_NULL(old[i]) ||
		    !qcusb4_native_parent_matches(qcusb4, i, old[i]))
			goto invalid;

		target[i] = qcusb4->native_rx_parent[i][fast ? 0 : 1];
		if (!clk_get_rate(target[i]))
			return -EPROBE_DEFER;
		if (!fast && clk_get_rate(target[i]) != 19200000)
			return -EINVAL;
		changed |= !clk_is_match(old[i], target[i]);
	}
	if (!changed)
		return 0;

	qcusb4_native_mux_disable(qcusb4, NATIVE_RX_MASK);
	for (i = 0; i < 2; i++) {
		mux = qcusb4->native_rx_mux[i];
		ret = clk_set_parent(mux, target[i]);
		if (ret)
			goto restore;
		if (!qcusb4_native_parent_matches(qcusb4, i, target[i])) {
			ret = -EIO;
			goto restore;
		}
	}
	ret = qcusb4_native_mux_enable(qcusb4, held);
	if (!ret) {
		for (i = 0; i < 2; i++)
			if (!qcusb4_native_parent_matches(qcusb4, i, target[i]))
				goto invalid;
		return 0;
	}

restore:
	qcusb4_native_mux_disable(qcusb4, NATIVE_RX_MASK);
	for (i = 0; i < 2; i++) {
		mux = qcusb4->native_rx_mux[i];
		if (clk_set_parent(mux, old[i]) ||
		    !qcusb4_native_parent_matches(qcusb4, i, old[i]))
			rollback = -EIO;
	}
	if (!rollback)
		rollback = qcusb4_native_mux_enable(qcusb4, held);
	if (!rollback) {
		for (i = 0; i < 2; i++)
			if (!qcusb4_native_parent_matches(qcusb4, i, old[i]))
				goto invalid;
		return ret;
	}

invalid:
	qcusb4_native_mux_disable(qcusb4, NATIVE_RX_MASK);
	qcusb4->native_rx_fault = true;
	dev_err(qcusb4->nhi.dev, "native USB4 RX clock state uncertain\n");
	return -EIO;
}

static int qcusb4_mux_clks_enable(struct qcom_usb4 *qcusb4)
{
	int ret;

	if (!qcusb4->a14_native)
		return clk_bulk_prepare_enable(NUM_MUX_CLKS, qcusb4->mux_clks);

	if (qcusb4->native_mux_mask)
		return -EBUSY;
	ret = qcusb4_native_rx_select(qcusb4, false);
	if (ret)
		return ret;

	ret = qcusb4_native_mux_enable(qcusb4, NATIVE_MUX_MASK);
	if (ret)
		return ret;
	if (!qcusb4_native_parent_matches(qcusb4, 0, qcusb4->native_rx_parent[0][1]) ||
	    !qcusb4_native_parent_matches(qcusb4, 1, qcusb4->native_rx_parent[1][1])) {
		qcusb4_native_mux_disable(qcusb4, NATIVE_MUX_MASK);
		qcusb4->native_rx_fault = true;
		return -EIO;
	}
	return 0;
}

static void qcusb4_mux_clks_disable(struct qcom_usb4 *qcusb4)
{
	if (qcusb4->a14_native)
		qcusb4_native_mux_disable(qcusb4, NATIVE_MUX_MASK);
	else
		clk_bulk_disable_unprepare(NUM_MUX_CLKS, qcusb4->mux_clks);
}

#endif
