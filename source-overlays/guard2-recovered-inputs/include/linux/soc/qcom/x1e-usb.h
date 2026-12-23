/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __LINUX_SOC_QCOM_X1E_USB_H
#define __LINUX_SOC_QCOM_X1E_USB_H

#include <linux/kconfig.h>
#include <linux/types.h>
#include <linux/err.h>

struct generic_pm_domain;
struct clk;
struct clk_hw;
struct x1e_usb4_measure;
struct software_node;
struct device;
struct platform_device;
struct x1e_usb4_icc;
struct resource;

enum x1e_usb_domain {
	X1E_USB_MP,
	X1E_USB_PRIMARY,
	X1E_USB_SECONDARY,
	X1E_USB_MP_PHY0,
	X1E_USB_MP_PHY1,
	X1E_USB_PRIMARY_PHY,
	X1E_USB_SECONDARY_PHY,
	X1E_USB_TERTIARY_PHY,
	X1E_USB_NUM_DOMAINS,
};

#if IS_ENABLED(CONFIG_ACPI) && IS_ENABLED(CONFIG_ARCH_QCOM)
bool qcom_x1e_acpi_usb_enabled(void);
bool qcom_x1e_acpi_hdmi_enabled(void);
bool qcom_x1e_acpi_typec_dp_enabled(void);
struct generic_pm_domain *qcom_x1e_usb_cx_domain(void);
#if IS_BUILTIN(CONFIG_QCOM_RPMHPD)
int qcom_a14_usb_cx_system_sleep(struct device *supplier, bool sleep);
#else
static inline int qcom_a14_usb_cx_system_sleep(struct device *supplier, bool sleep) { return 0; }
#endif
const struct software_node *qcom_x1e_usb_glink_node(void);
struct platform_device *qcom_x1e_usb4_register_router(
		struct platform_device *owner, unsigned int port,
		const struct resource *resources, unsigned int count);
int qcom_x1e_usb4_add_properties(struct platform_device *child, unsigned int port);
int qcom_x1e_usb4_prepare_dma(struct platform_device *child,
			      struct platform_device *owner, unsigned int port);
int qcom_x1e_usb4_link_suppliers(struct device *dev, unsigned int port,
				struct device **tunnel);
struct x1e_usb4_icc *qcom_x1e_usb4_icc_get(struct device *dev, unsigned int port);
int qcom_x1e_usb4_icc_vote(struct x1e_usb4_icc *icc, bool active);
int qcom_x1e_usb4_set_route(struct device *dev, unsigned int port, bool usb4);
int qcom_x1e_usb4_check_rx_parent(struct device *dev, unsigned int port,
				 unsigned int lane, struct clk *mux,
				 unsigned int index);
int qcom_x1e_usb4_measure_window(struct device *dev, unsigned int port,
				  bool active);
#else
static inline bool qcom_x1e_acpi_usb_enabled(void)
{
	return false;
}
static inline bool qcom_x1e_acpi_hdmi_enabled(void)
{
	return false;
}
static inline bool qcom_x1e_acpi_typec_dp_enabled(void)
{
	return false;
}
static inline struct generic_pm_domain *qcom_x1e_usb_cx_domain(void)
{
	return ERR_PTR(-ENODEV);
}
static inline const struct software_node *qcom_x1e_usb_glink_node(void)
{
	return NULL;
}
static inline int qcom_x1e_usb4_set_route(struct device *dev,
					 unsigned int port, bool usb4)
{
	return -EOPNOTSUPP;
}
static inline int qcom_x1e_usb4_check_rx_parent(struct device *dev,
					       unsigned int port, unsigned int lane,
					       struct clk *mux, unsigned int index)
{
	return -EOPNOTSUPP;
}
static inline int qcom_x1e_usb4_measure_window(struct device *dev,
					      unsigned int port, bool active)
{
	return -EOPNOTSUPP;
}
#endif

#if IS_BUILTIN(CONFIG_USB) && IS_ENABLED(CONFIG_ACPI) && IS_ENABLED(CONFIG_ARCH_QCOM)
bool qcom_x1e_usb4_native_usb3(struct device *hc, struct device *router);
#else
static inline bool qcom_x1e_usb4_native_usb3(struct device *hc,
					    struct device *router)
{
	return false;
}
#endif

struct x1e_usb_gcc {
	struct generic_pm_domain *domains[X1E_USB_NUM_DOMAINS];
	/* Router0, router1, tunnel0, tunnel1 */
	struct generic_pm_domain *usb4_domains[4];
	struct clk_hw *usb4_rx_mux[2][2];
	struct x1e_usb4_measure *usb4_measure;
	int (*usb4_measure_window)(struct x1e_usb_gcc *gcc, unsigned int port,
				   bool active);
	int (*usb4_check_rx_parent)(struct x1e_usb_gcc *gcc,
				   struct clk_hw *hw, unsigned int port,
				   unsigned int lane, unsigned int index);
};

#endif
