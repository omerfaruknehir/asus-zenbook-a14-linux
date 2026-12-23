/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __QCUSB4_NATIVE_PHY_H__
#define __QCUSB4_NATIVE_PHY_H__

/* Successful PHY API calls alone transfer logical reference ownership. */
static int qcusb4_native_route(struct qcom_usb4 *q, bool usb4)
{
	int ret;

	ret = qcom_x1e_usb4_set_route(q->nhi.dev, q->instance_idx, usb4);
	if (ret) {
		q->native_route_valid = false;
		q->native_phy_retained = true;
		return ret;
	}
	q->native_route_usb4 = usb4;
	q->native_route_valid = true;
	return 0;
}

static int qcusb4_phy_init(struct qcom_usb4 *q)
{
	int ret;

	if (!q->a14_native)
		return phy_init(q->phy);

	if (q->native_phy_retained || q->native_phy_init_ref ||
	    q->native_phy_power_ref || !q->native_route_valid ||
	    !q->native_route_usb4)
		return -EIO;

	ret = phy_init(q->phy);
	if (!ret)
		q->native_phy_init_ref = true;
	else if (ret == -EUCLEAN)
		q->native_phy_retained = true;
	return ret;
}

static int qcusb4_phy_power_on(struct qcom_usb4 *q)
{
	int ret;

	if (!q->a14_native)
		return phy_power_on(q->phy);
	if (q->native_phy_retained || !q->native_phy_init_ref ||
	    q->native_phy_power_ref || !q->native_route_valid ||
	    !q->native_route_usb4)
		return -EIO;

	ret = phy_power_on(q->phy);
	if (!ret)
		q->native_phy_power_ref = true;
	return ret;
}

static int qcusb4_phy_power_off(struct qcom_usb4 *q)
{
	int ret;

	if (!q->a14_native)
		return phy_power_off(q->phy);
	if (!q->native_phy_power_ref)
		return 0;
	if (WARN_ON(!q->native_phy_init_ref)) {
		q->native_phy_retained = true;
		return -EIO;
	}

	ret = phy_power_off(q->phy);
	if (ret) {
		q->native_phy_retained = true;
		return ret;
	}
	q->native_phy_power_ref = false;
	return 0;
}

static int qcusb4_phy_exit(struct qcom_usb4 *q)
{
	int ret;

	if (!q->a14_native)
		return phy_exit(q->phy);
	if (q->native_phy_retained || q->native_phy_power_ref ||
	    !q->native_route_valid || q->native_route_usb4) {
		q->native_phy_retained = true;
		return -EIO;
	}
	if (!q->native_phy_init_ref)
		return 0;

	ret = phy_exit(q->phy);
	if (ret) {
		q->native_phy_retained = true;
		return ret;
	}
	q->native_phy_init_ref = false;
	return 0;
}

/* The caller must first stop firmware consumption of the PHY clocks. */
static int qcusb4_native_handback(struct qcom_usb4 *q)
{
	int ret;

	if (q->native_phy_retained || q->native_rx_fault)
		return -EIO;

	ret = qcusb4_phy_power_off(q);
	if (ret)
		return ret;
	ret = qcusb4_native_route(q, false);
	if (ret)
		return ret;
	return qcusb4_phy_exit(q);
}

#endif
