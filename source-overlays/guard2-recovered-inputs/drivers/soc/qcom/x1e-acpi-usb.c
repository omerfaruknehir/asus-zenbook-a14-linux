// SPDX-License-Identifier: GPL-2.0-only
/* ASUS UX3407RA native ACPI USB resource integration.
 *
 * MMIO and interrupts come from the real ACPI namespace. Clock, PHY and
 * regulator connections mirror hamoa.dtsi and x1-asus-zenbook-a14.dtsi;
 * retimer sequencing is cross-checked against the factory UCS0 packages.
 * Registered board resources have machine lifetime, including on deferral.
 */
#include <linux/acpi.h>
#include <linux/acpi_iort.h>
#include <linux/a14-acpi-ipc.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/clkdev.h>
#include <linux/dmi.h>
#include <linux/dma-mapping.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/machine.h>
#include <linux/i2c.h>
#include <linux/init.h>
#include <linux/iommu.h>
#include <linux/interconnect.h>
#include <linux/mutex.h>
#include <linux/irq.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pinctrl/machine.h>
#include <linux/pinctrl/pinconf-generic.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <dt-bindings/interconnect/qcom,icc.h>
#include <linux/regulator/fixed.h>
#include <linux/regulator/machine.h>
#include <linux/reset-controller.h>
#include <linux/soc/qcom/irq.h>
#include <linux/soc/qcom/x1e-usb.h>
#include <linux/soc/qcom/a14-usb4-icc.h>
#include <dt-bindings/clock/qcom,x1e80100-gcc.h>
#include <dt-bindings/clock/qcom,x1e80100-tcsr.h>
#include <dt-bindings/power/qcom-rpmpd.h>

#define A14_USB_PROBE_BARRIER "a14-usb-await-suppliers"
#define A14_RTM0 "i2c-a14-ps8830-0"
#define A14_RTM1 "i2c-a14-ps8830-1"
#define A14_PTN "i2c-a14-ptn3222"

/* This test Image enables the verified board path; =0 is a recovery override. */
static bool a14_usb_requested = true;
static bool a14_hdmi_requested;
static bool a14_typec_dp_requested;
static bool a14_usb4_requested __ro_after_init;

static int __init a14_hdmi_setup(char *str)
{
	return kstrtobool(str, &a14_hdmi_requested);
}
early_param("a14.acpi.hdmi", a14_hdmi_setup);

static int __init a14_typec_dp_setup(char *str)
{
	return kstrtobool(str, &a14_typec_dp_requested);
}
early_param("a14.acpi.typec_dp", a14_typec_dp_setup);

static int __init a14_usb4_setup(char *str)
{
	return kstrtobool(str, &a14_usb4_requested);
}
early_param("a14.acpi.usb4", a14_usb4_setup);

bool qcom_x1e_acpi_hdmi_enabled(void)
{
	return a14_hdmi_requested && qcom_x1e_acpi_usb_enabled();
}

bool qcom_x1e_acpi_typec_dp_enabled(void)
{
	return a14_typec_dp_requested && qcom_x1e_acpi_usb_enabled();
}

static bool a14_usb_graph_ready;
static bool a14_usb_ready;

static int __init a14_usb_setup(char *str)
{
	return kstrtobool(str, &a14_usb_requested);
}
early_param("a14.acpi.usb", a14_usb_setup);

bool qcom_x1e_acpi_usb_enabled(void)
{
	const char *product = dmi_get_system_info(DMI_PRODUCT_NAME);

	return a14_usb_requested && qcom_a14_acpi_ipc_enabled() &&
	       !acpi_disabled && !of_have_populated_dt() && product &&
	       dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") &&
	       strstr(product, "UX3407RA");
}
EXPORT_SYMBOL_GPL(qcom_x1e_acpi_usb_enabled);

#include "x1e-acpi-usb-graph.h"

const struct software_node *qcom_x1e_usb_glink_node(void)
{
	return a14_usb_graph_ready ? A14_USB_GLINK_NODE : NULL;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb_glink_node);

struct a14_usb_domain_data {
	struct generic_pm_domain *domain;
	bool cx;
};

static int a14_usb_domain_probe(struct platform_device *pdev)
{
	const struct a14_usb_domain_data *data = dev_get_platdata(&pdev->dev);
	int ret;

	if (!qcom_x1e_acpi_usb_enabled() || !data || !data->domain)
		return -ENODEV;
	ret = pm_genpd_add_device(data->domain, &pdev->dev);
	if (ret)
		return ret;
	if (data->cx) {
		ret = dev_pm_genpd_set_performance_state(
			&pdev->dev, RPMH_REGULATOR_LEVEL_NOM);
		if (ret)
			goto detach;
	}
	ret = pm_runtime_set_suspended(&pdev->dev);
	if (ret)
		goto detach;
	pm_runtime_enable(&pdev->dev);
	return 0;
detach:
	pm_genpd_remove_device(&pdev->dev);
	return ret;
}

static struct platform_driver a14_usb_domain_driver = {
	.probe = a14_usb_domain_probe,
	.driver = {
		.name = "x1e-usb-domain",
		.suppress_bind_attrs = true,
	},
};

static struct platform_device *a14_usb_cx;
static struct platform_device *a14_usb_gcc;
static struct platform_device *a14_usb_domains[X1E_USB_NUM_DOMAINS];
static struct platform_device *a14_usb4_domains[4];
static struct platform_device *a14_usb_refs[5];
static struct platform_device *a14_usb_icc[8];
static struct platform_device *a14_pcie_mem;
static struct platform_device *a14_usb_voter;
static struct platform_device *a14_lpass_root;
static struct platform_device *a14_usb_phys[8];
static struct platform_device *a14_hdmi_phy;
static struct platform_device *a14_usb_fixed[6];
static struct i2c_client *a14_usb_i2c[3];
static bool a14_usb_clock_mappings;
static unsigned int a14_usb_next_clock;
static bool a14_usb_gpio_mappings;
static bool a14_usb_fixed_ready;

static void a14_usb_unregister(struct platform_device *pdev)
{
	get_device(&pdev->dev);
	platform_device_unregister(pdev);
	device_remove_software_node(&pdev->dev);
	put_device(&pdev->dev);
}

static struct platform_device *
a14_usb_register(struct device *parent, const char *name, int id,
		 const struct resource *res, unsigned int num_res,
		 const struct property_entry *props, const void *data,
		 size_t size, const struct software_node *node,
		 struct device *supplier)
{
	struct platform_device *pdev;
	int ret;

	pdev = platform_device_alloc(name, id);
	if (!pdev)
		return ERR_PTR(-ENOMEM);
	pdev->dev.parent = parent;
	ret = platform_device_add_resources(pdev, res, num_res);
	if (ret)
		goto put;
	if (size) {
		ret = platform_device_add_data(pdev, data, size);
		if (ret)
			goto put;
	}
	if (node)
		ret = device_add_software_node(&pdev->dev, node);
	else if (props)
		ret = device_create_managed_software_node(&pdev->dev, props,
							  NULL);
	if (ret)
		goto put;
	/* Register before adding managed links, but prevent an early probe. */
	if (supplier) {
		ret = device_set_driver_override(&pdev->dev,
						 A14_USB_PROBE_BARRIER);
		if (ret)
			goto put;
	}
	ret = platform_device_add(pdev);
	if (ret)
		goto put;
	if (supplier) {
		if (!device_link_add(&pdev->dev, supplier,
				     DL_FLAG_PM_RUNTIME |
					     DL_FLAG_AUTOPROBE_CONSUMER)) {
			ret = -ENOMEM;
			goto unregister;
		}
		ret = device_set_driver_override(&pdev->dev, "");
		if (ret)
			goto unregister;
		dev_info(&pdev->dev, "native USB: attaching supplier consumer\n");
		ret = device_attach(&pdev->dev);
		if (ret < 0)
			dev_dbg(&pdev->dev, "supplier probe deferred: %d\n",
				ret);
	}
	return pdev;
unregister:
	a14_usb_unregister(pdev);
	return ERR_PTR(ret);
put:
	if (node)
		device_remove_software_node(&pdev->dev);
	platform_device_put(pdev);
	return ERR_PTR(ret);
}

static int a14_usb_rsc_match(struct device *dev, const void *unused)
{
	u32 id;

	return !strcmp(to_platform_device(dev)->name, "rpmh") &&
	       !device_property_read_u32(dev, "qcom,drv-id", &id) && id == 2;
}

static int a14_usb_gpio_match(struct device *dev, const void *parent_name)
{
	return dev->parent && !strcmp(dev_name(dev->parent), parent_name) &&
	       device_property_read_bool(dev, "qcom,a14-acpi-pmic-gpio");
}

static int a14_usb_clock_alias(const char *raw, const char *con,
			       const char *dev)
{
	struct clk *clk;
	int ret;

	clk = clk_get_sys(NULL, raw);
	if (IS_ERR(clk))
		return PTR_ERR(clk) == -ENOENT ? -EPROBE_DEFER : PTR_ERR(clk);
	ret = clk_register_clkdev(clk, con, dev);
	clk_put(clk);
	return ret;
}

struct a14_usb_clock_map {
	const char *source;
	const char *connection;
	const char *consumer;
};
#define UCLK(_src, _con, _dev) { _src, _con, _dev }
static const struct a14_usb_clock_map a14_usb_clocks[] = {
	UCLK("gcc_cfg_noc_usb3_mp_axi_clk", "cfg_noc", "dwc3-qcom.0"),
	UCLK("gcc_usb30_mp_master_clk", "core", "dwc3-qcom.0"),
	UCLK("gcc_aggre_usb3_mp_axi_clk", "iface", "dwc3-qcom.0"),
	UCLK("gcc_usb30_mp_sleep_clk", "sleep", "dwc3-qcom.0"),
	UCLK("gcc_usb30_mp_mock_utmi_clk", "mock_utmi", "dwc3-qcom.0"),
	UCLK("gcc_aggre_usb_noc_axi_clk", "noc_aggr", "dwc3-qcom.0"),
	UCLK("gcc_aggre_noc_usb_north_axi_clk", "noc_aggr_north",
	     "dwc3-qcom.0"),
	UCLK("gcc_aggre_noc_usb_south_axi_clk", "noc_aggr_south",
	     "dwc3-qcom.0"),
	UCLK("gcc_sys_noc_usb_axi_clk", "noc_sys", "dwc3-qcom.0"),
	UCLK("gcc_cfg_noc_usb3_prim_axi_clk", "cfg_noc", "dwc3-qcom.1"),
	UCLK("gcc_usb30_prim_master_clk", "core", "dwc3-qcom.1"),
	UCLK("gcc_aggre_usb3_prim_axi_clk", "iface", "dwc3-qcom.1"),
	UCLK("gcc_usb30_prim_sleep_clk", "sleep", "dwc3-qcom.1"),
	UCLK("gcc_usb30_prim_mock_utmi_clk", "mock_utmi", "dwc3-qcom.1"),
	UCLK("gcc_aggre_usb_noc_axi_clk", "noc_aggr", "dwc3-qcom.1"),
	UCLK("gcc_cfg_noc_usb_anoc_north_ahb_clk", "noc_aggr_north",
	     "dwc3-qcom.1"),
	UCLK("gcc_cfg_noc_usb_anoc_south_ahb_clk", "noc_aggr_south",
	     "dwc3-qcom.1"),
	UCLK("gcc_sys_noc_usb_axi_clk", "noc_sys", "dwc3-qcom.1"),
	UCLK("gcc_cfg_noc_usb3_sec_axi_clk", "cfg_noc", "dwc3-qcom.2"),
	UCLK("gcc_usb30_sec_master_clk", "core", "dwc3-qcom.2"),
	UCLK("gcc_aggre_usb3_sec_axi_clk", "iface", "dwc3-qcom.2"),
	UCLK("gcc_usb30_sec_sleep_clk", "sleep", "dwc3-qcom.2"),
	UCLK("gcc_usb30_sec_mock_utmi_clk", "mock_utmi", "dwc3-qcom.2"),
	UCLK("gcc_aggre_usb_noc_axi_clk", "noc_aggr", "dwc3-qcom.2"),
	UCLK("gcc_aggre_noc_usb_north_axi_clk", "noc_aggr_north",
	     "dwc3-qcom.2"),
	UCLK("gcc_aggre_noc_usb_south_axi_clk", "noc_aggr_south",
	     "dwc3-qcom.2"),
	UCLK("gcc_sys_noc_usb_axi_clk", "noc_sys", "dwc3-qcom.2"),
	UCLK("gcc_usb3_mp_phy_aux_clk", "aux", "x1e-qmp-usb3.0"),
	UCLK("bi_tcxo", "ref", "x1e-qmp-usb3.0"),
	UCLK("gcc_usb3_mp_phy_com_aux_clk", "com_aux", "x1e-qmp-usb3.0"),
	UCLK("gcc_usb3_mp_phy_aux_clk", "aux", "x1e-qmp-usb3.1"),
	UCLK("bi_tcxo", "ref", "x1e-qmp-usb3.1"),
	UCLK("gcc_usb3_mp_phy_com_aux_clk", "com_aux", "x1e-qmp-usb3.1"),
	UCLK("gcc_usb3_prim_phy_aux_clk", "aux", "x1e-qmp-combo.0"),
	UCLK("bi_tcxo", "ref", "x1e-qmp-combo.0"),
	UCLK("gcc_usb3_prim_phy_com_aux_clk", "com_aux", "x1e-qmp-combo.0"),
	UCLK("gcc_usb3_sec_phy_aux_clk", "aux", "x1e-qmp-combo.1"),
	UCLK("bi_tcxo", "ref", "x1e-qmp-combo.1"),
	UCLK("gcc_usb3_sec_phy_com_aux_clk", "com_aux", "x1e-qmp-combo.1"),
	UCLK("gcc_usb3_mp_phy_pipe_0_clk", "pipe", "x1e-qmp-usb3.0"),
	UCLK("gcc_usb3_mp_phy_pipe_1_clk", "pipe", "x1e-qmp-usb3.1"),
	UCLK("gcc_usb3_prim_phy_pipe_clk", "usb3_pipe", "x1e-qmp-combo.0"),
	UCLK("gcc_usb3_sec_phy_pipe_clk", "usb3_pipe", "x1e-qmp-combo.1"),
	UCLK("tcsr_usb3_mp0_clkref_en", "ref", "x1e-snps-eusb2.0"),
	UCLK("tcsr_usb3_mp1_clkref_en", "ref", "x1e-snps-eusb2.1"),
	UCLK("bi_tcxo", "ref", "x1e-snps-eusb2.2"),
	UCLK("bi_tcxo", "ref", "x1e-snps-eusb2.3"),
	UCLK("tcsr_usb2_1_clkref_en", "ref_gate", "x1e-snps-eusb2.3"),
	UCLK("tcsr_usb4_1_clkref_en", "ref_gate", "x1e-qmp-combo.1"),
	UCLK("clk3", NULL, A14_RTM0),
	UCLK("clk4", NULL, A14_RTM1),
	/* HDMI opt-in: SS2 only. */
	UCLK("gcc_usb3_tert_phy_aux_clk", "aux", "x1e-qmp-combo.2"),
	UCLK("bi_tcxo", "ref", "x1e-qmp-combo.2"),
	UCLK("gcc_usb3_tert_phy_com_aux_clk", "com_aux", "x1e-qmp-combo.2"),
	UCLK("gcc_usb3_tert_phy_pipe_clk", "usb3_pipe", "x1e-qmp-combo.2"),
	UCLK("tcsr_usb4_2_clkref_en", "ref_gate", "x1e-qmp-combo.2"),
};
#undef UCLK

static int a14_usb_add_clocks(struct device *parent)
{
	static const u32 refs[] = { TCSR_USB3_MP0_CLKREF_EN,
				    TCSR_USB3_MP1_CLKREF_EN,
				    TCSR_USB2_1_CLKREF_EN,
				    TCSR_USB4_1_CLKREF_EN,
				    TCSR_USB4_2_CLKREF_EN };
	static const u32 offsets[] = {
		0x1510c, 0x15110, 0x15114, 0x15120, 0x15124,
	};
	unsigned int i;
	int ret;

	if (!a14_usb_gcc) {
		a14_usb_gcc = a14_usb_register(parent, "gcc-x1e80100", 3407,
					       NULL, 0, NULL, NULL, 0,
					       A14_USB_GCC_NODE, NULL);
		if (IS_ERR(a14_usb_gcc)) {
			ret = PTR_ERR(a14_usb_gcc);
			a14_usb_gcc = NULL;
			return ret;
		}
	}
	if (!device_is_bound(&a14_usb_gcc->dev))
		return -EPROBE_DEFER;
	for (i = 0; i < ARRAY_SIZE(refs) -
			(!qcom_x1e_acpi_hdmi_enabled()); i++) {
		struct resource res = DEFINE_RES_MEM(0x1fc0000 + offsets[i], 4);
		u32 volts[] = { 880000,
				i < 2 ? 1200000 : 1256000,
				880000,
				i < 2 ? 1200000 : 1256000,
				i < 2 ? 912000 : 880000,
				i < 2 ? 912000 : 880000 };
		struct property_entry props[] = {
			PROPERTY_ENTRY_U32("qcom,usb-reference-index", refs[i]),
			PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt",
						 volts),
			PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
			{}
		};

		if (!a14_usb_refs[i]) {
			a14_usb_refs[i] = a14_usb_register(parent,
							   "tcsrcc-x1e80100", i,
							   &res, 1, props, NULL,
							   0, NULL, NULL);
			if (IS_ERR(a14_usb_refs[i])) {
				ret = PTR_ERR(a14_usb_refs[i]);
				a14_usb_refs[i] = NULL;
				return ret;
			}
		}
		if (!device_is_bound(&a14_usb_refs[i]->dev))
			return -EPROBE_DEFER;
	}
	if (!a14_usb_clock_mappings) {
		for (i = a14_usb_next_clock; i <
		     ARRAY_SIZE(a14_usb_clocks) -
			(qcom_x1e_acpi_hdmi_enabled() ? 0 : 5); i++) {
			ret = a14_usb_clock_alias(a14_usb_clocks[i].source,
						  a14_usb_clocks[i].connection,
						  a14_usb_clocks[i].consumer);
			if (ret)
				return dev_err_probe(parent, ret,
					"USB clock %s -> %s/%s\n",
					a14_usb_clocks[i].source,
					a14_usb_clocks[i].consumer,
					a14_usb_clocks[i].connection ?: "(default)");
			a14_usb_next_clock = i + 1;
		}
		a14_usb_clock_mappings = true;
		dev_info(parent, "native USB clock bindings registered: %zu\n",
			 ARRAY_SIZE(a14_usb_clocks));
	}
	return 0;
}

static const struct a14_usb_clock_map a14_usb4_clocks[] = {
	{ "gcc_usb4_0_master_clk", "master", "qcom_usb4.0" },
	{ "gcc_usb4_0_tmu_clk", "tmu", "qcom_usb4.0" },
	{ "gcc_usb4_0_master_clk_src", "master_src", "qcom_usb4.0" },
	{ "gcc_usb4_0_tmu_clk_src", "tmu_src", "qcom_usb4.0" },
	{ "gcc_gpll7", "pll7", "qcom_usb4.0" },
	{ "gcc_gpll8", "pll8", "qcom_usb4.0" },
	{ "a14_usb_xo", "ref", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_rx0_clk_src", "rx0_src", "qcom_usb4.0" },
	{ "qusb4phy_0_gcc_usb4_rx0_clk", "rx0_phy", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_rx1_clk_src", "rx1_src", "qcom_usb4.0" },
	{ "qusb4phy_0_gcc_usb4_rx1_clk", "rx1_phy", "qcom_usb4.0" },
	{ "gcc_usb4_0_cfg_ahb_clk", "ahb", "qcom_usb4.0" },
	{ "gcc_aggre_usb4_0_axi_clk", "axi", "qcom_usb4.0" },
	{ "gcc_usb4_0_sb_if_clk", "sb", "qcom_usb4.0" },
	{ "gcc_usb4_0_sys_clk", "sys", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_rx0_clk", "phy_rx0", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_rx1_clk", "phy_rx1", "qcom_usb4.0" },
	{ "gcc_usb4_0_dp0_clk", "dp0", "qcom_usb4.0" },
	{ "gcc_usb4_0_dp1_clk", "dp1", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_pcie_pipe_clk", "pcie_pipe", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_usb_pipe_clk", "usb_pipe", "qcom_usb4.0" },
	{ "gcc_cfg_noc_usb_anoc_south_ahb_clk", "noc_aggr_south", "qcom_usb4.0" },
	{ "gcc_cfg_noc_usb_anoc_ahb_clk", "noc_sys", "qcom_usb4.0" },
	{ "gcc_usb4_0_phy_p2rr2p_pipe_clk", "p2rr2p_pipe", "x1e-qmp-combo.0" },
	{ "gcc_usb4_1_master_clk", "master", "qcom_usb4.1" },
	{ "gcc_usb4_1_tmu_clk", "tmu", "qcom_usb4.1" },
	{ "gcc_usb4_1_master_clk_src", "master_src", "qcom_usb4.1" },
	{ "gcc_usb4_1_tmu_clk_src", "tmu_src", "qcom_usb4.1" },
	{ "gcc_gpll7", "pll7", "qcom_usb4.1" },
	{ "gcc_gpll8", "pll8", "qcom_usb4.1" },
	{ "a14_usb_xo", "ref", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_rx0_clk_src", "rx0_src", "qcom_usb4.1" },
	{ "qusb4phy_1_gcc_usb4_rx0_clk", "rx0_phy", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_rx1_clk_src", "rx1_src", "qcom_usb4.1" },
	{ "qusb4phy_1_gcc_usb4_rx1_clk", "rx1_phy", "qcom_usb4.1" },
	{ "gcc_usb4_1_cfg_ahb_clk", "ahb", "qcom_usb4.1" },
	{ "gcc_aggre_usb4_1_axi_clk", "axi", "qcom_usb4.1" },
	{ "gcc_usb4_1_sb_if_clk", "sb", "qcom_usb4.1" },
	{ "gcc_usb4_1_sys_clk", "sys", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_rx0_clk", "phy_rx0", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_rx1_clk", "phy_rx1", "qcom_usb4.1" },
	{ "gcc_usb4_1_dp0_clk", "dp0", "qcom_usb4.1" },
	{ "gcc_usb4_1_dp1_clk", "dp1", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_pcie_pipe_clk", "pcie_pipe", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_usb_pipe_clk", "usb_pipe", "qcom_usb4.1" },
	{ "gcc_cfg_noc_usb_anoc_south_ahb_clk", "noc_aggr_south", "qcom_usb4.1" },
	{ "gcc_cfg_noc_usb_anoc_ahb_clk", "noc_sys", "qcom_usb4.1" },
	{ "gcc_usb4_1_phy_p2rr2p_pipe_clk", "p2rr2p_pipe", "x1e-qmp-combo.1" },
};
static unsigned int a14_usb4_next_clock;

static int a14_usb4_add_clocks(void)
{
	struct x1e_usb_gcc *gcc = platform_get_drvdata(a14_usb_gcc);
	unsigned int i;
	int ret;

	if (!gcc || !gcc->usb4_domains[0])
		return 0;
	for (i = a14_usb4_next_clock; i < ARRAY_SIZE(a14_usb4_clocks); i++) {
		ret = a14_usb_clock_alias(a14_usb4_clocks[i].source,
					  a14_usb4_clocks[i].connection,
					  a14_usb4_clocks[i].consumer);
		if (ret)
			return ret;
		a14_usb4_next_clock = i + 1;
	}
	return 0;
}

/* Factory QcUsb4Filter8380 GPIO states. RX drive is left unchanged;
 * TXA is low at preparation, then high impedance with pull-up.
 * TXB has the 10 mA drive set by the OEM before its mux switches.
 */
#define SB_CFG(name, ...) static unsigned long name[] = { __VA_ARGS__ }
#define SB_PARAM(p, a) PIN_CONF_PACKED(PIN_CONFIG_##p, a)
SB_CFG(a14_sb_reset, SB_PARAM(OUTPUT_ENABLE, 0), SB_PARAM(BIAS_PULL_DOWN, 1));
SB_CFG(a14_sb_stopping, SB_PARAM(OUTPUT_ENABLE, 0));
SB_CFG(a14_sb_rx, SB_PARAM(OUTPUT_ENABLE, 0), SB_PARAM(BIAS_DISABLE, 0));
SB_CFG(a14_sb_txa_prepare, SB_PARAM(DRIVE_STRENGTH, 2),
       SB_PARAM(BIAS_PULL_DOWN, 1), SB_PARAM(LEVEL, 0));
SB_CFG(a14_sb_txa_active, SB_PARAM(DRIVE_STRENGTH, 2),
       SB_PARAM(BIAS_PULL_UP, 1), SB_PARAM(OUTPUT_ENABLE, 0));
SB_CFG(a14_sb_txb_prepare, SB_PARAM(DRIVE_STRENGTH, 10), SB_PARAM(LEVEL, 1));
SB_CFG(a14_sb_txb_active, SB_PARAM(DRIVE_STRENGTH, 10));
#undef SB_CFG
#undef SB_PARAM
#define SB_MUX(dev, state, group, func) \
	PIN_MAP_MUX_GROUP(dev, state, "QCOM0C0C:00", group, func)
#define SB_CONF(dev, state, group, cfg) \
	PIN_MAP_CONFIGS_GROUP(dev, state, "QCOM0C0C:00", group, cfg)
static const struct pinctrl_map a14_usb4_sideband_maps[] = {
	SB_MUX("qcom_usb4.0", "reset", "gpio163", "gpio"),
	SB_CONF("qcom_usb4.0", "reset", "gpio163", a14_sb_reset),
	SB_MUX("qcom_usb4.0", "reset", "gpio164", "gpio"),
	SB_CONF("qcom_usb4.0", "reset", "gpio164", a14_sb_reset),
	SB_MUX("qcom_usb4.0", "reset", "gpio165", "gpio"),
	SB_CONF("qcom_usb4.0", "reset", "gpio165", a14_sb_reset),
	SB_MUX("qcom_usb4.0", "usb4-prepare", "gpio163", "gpio"),
	SB_CONF("qcom_usb4.0", "usb4-prepare", "gpio163", a14_sb_reset),
	SB_MUX("qcom_usb4.0", "usb4-prepare", "gpio164", "usb0_sbtx"),
	SB_CONF("qcom_usb4.0", "usb4-prepare", "gpio164", a14_sb_txa_prepare),
	SB_MUX("qcom_usb4.0", "usb4-prepare", "gpio165", "gpio"),
	SB_CONF("qcom_usb4.0", "usb4-prepare", "gpio165", a14_sb_txb_prepare),
	SB_MUX("qcom_usb4.0", "usb4-active", "gpio163", "usb0_sbrx"),
	SB_CONF("qcom_usb4.0", "usb4-active", "gpio163", a14_sb_rx),
	SB_MUX("qcom_usb4.0", "usb4-active", "gpio164", "usb0_sbtx"),
	SB_CONF("qcom_usb4.0", "usb4-active", "gpio164", a14_sb_txa_active),
	SB_MUX("qcom_usb4.0", "usb4-active", "gpio165", "usb0_sbtx"),
	SB_CONF("qcom_usb4.0", "usb4-active", "gpio165", a14_sb_txb_active),
	SB_CONF("qcom_usb4.0", "usb4-stopping", "gpio163", a14_sb_stopping),
	SB_CONF("qcom_usb4.0", "usb4-stopping", "gpio164", a14_sb_stopping),
	SB_CONF("qcom_usb4.0", "usb4-stopping", "gpio165", a14_sb_stopping),
	SB_MUX("qcom_usb4.1", "reset", "gpio172", "gpio"),
	SB_CONF("qcom_usb4.1", "reset", "gpio172", a14_sb_reset),
	SB_MUX("qcom_usb4.1", "reset", "gpio173", "gpio"),
	SB_CONF("qcom_usb4.1", "reset", "gpio173", a14_sb_reset),
	SB_MUX("qcom_usb4.1", "reset", "gpio174", "gpio"),
	SB_CONF("qcom_usb4.1", "reset", "gpio174", a14_sb_reset),
	SB_MUX("qcom_usb4.1", "usb4-prepare", "gpio172", "gpio"),
	SB_CONF("qcom_usb4.1", "usb4-prepare", "gpio172", a14_sb_reset),
	SB_MUX("qcom_usb4.1", "usb4-prepare", "gpio173", "usb1_sbtx"),
	SB_CONF("qcom_usb4.1", "usb4-prepare", "gpio173", a14_sb_txa_prepare),
	SB_MUX("qcom_usb4.1", "usb4-prepare", "gpio174", "gpio"),
	SB_CONF("qcom_usb4.1", "usb4-prepare", "gpio174", a14_sb_txb_prepare),
	SB_MUX("qcom_usb4.1", "usb4-active", "gpio172", "usb1_sbrx"),
	SB_CONF("qcom_usb4.1", "usb4-active", "gpio172", a14_sb_rx),
	SB_MUX("qcom_usb4.1", "usb4-active", "gpio173", "usb1_sbtx"),
	SB_CONF("qcom_usb4.1", "usb4-active", "gpio173", a14_sb_txa_active),
	SB_MUX("qcom_usb4.1", "usb4-active", "gpio174", "usb1_sbtx"),
	SB_CONF("qcom_usb4.1", "usb4-active", "gpio174", a14_sb_txb_active),
	SB_CONF("qcom_usb4.1", "usb4-stopping", "gpio172", a14_sb_stopping),
	SB_CONF("qcom_usb4.1", "usb4-stopping", "gpio173", a14_sb_stopping),
	SB_CONF("qcom_usb4.1", "usb4-stopping", "gpio174", a14_sb_stopping),
};
#undef SB_MUX
#undef SB_CONF

static bool a14_usb4_pins_ready;

/* Single owner for both router-selection bits. Factory UBF filter maps
 * TCSR at 0x01fc0000 and updates offset 0x1b000, bits 0/1 per port.
 */
static struct regmap *a14_usb4_tcsr;
static DEFINE_MUTEX(a14_usb4_route_lock);
static bool a14_usb4_route_verified[2];
static bool a14_usb4_route_tunneled[2];
static const struct regmap_config a14_usb4_tcsr_config = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_stride = 4,
	.max_register = 0,
	.fast_io = true,
};

static int a14_usb4_add_tcsr(struct device *dev)
{
	struct x1e_usb_gcc *gcc = platform_get_drvdata(a14_usb_gcc);
	struct resource res = DEFINE_RES_MEM_NAMED(0x01fdb000, 4,
						   "a14-usb4-route");
	void __iomem *base;
	struct regmap *map;

	if (!gcc || !gcc->usb4_domains[0] || a14_usb4_tcsr)
		return 0;
	base = devm_ioremap_resource(dev, &res);
	if (IS_ERR(base))
		return PTR_ERR(base);
	map = devm_regmap_init_mmio(dev, base, &a14_usb4_tcsr_config);
	if (IS_ERR(map)) {
		devm_iounmap(dev, base);
		devm_release_mem_region(dev, res.start, resource_size(&res));
		return PTR_ERR(map);
	}
	a14_usb4_tcsr = map;
	return 0;
}

int qcom_x1e_usb4_set_route(struct device *dev, unsigned int port, bool usb4)
{
	unsigned int val;
	int ret;

	if (!dev || dev->bus != &platform_bus_type || port >= 2 ||
	    to_platform_device(dev)->id != port)
		return -EINVAL;
	if (!READ_ONCE(a14_usb_ready) || !a14_usb4_tcsr)
		return -EPROBE_DEFER;

	if (strcmp(to_platform_device(dev)->name, "qcom_usb4") ||
	    !device_property_read_bool(dev, "qcom,a14-usb4-three-irqs")) {
		/*
		 * Only the exact bound board PHY may release its own route
		 * while unwinding a failed takeover. It cannot acquire it.
		 */
		if (usb4 || !a14_usb_phys[6 + port] ||
		    dev != &a14_usb_phys[6 + port]->dev ||
		    !device_property_read_bool(dev, "qcom,a14-usb4-phy"))
			return -EINVAL;
	}
	guard(mutex)(&a14_usb4_route_lock);
	a14_usb4_route_verified[port] = false;
	ret = regmap_update_bits(a14_usb4_tcsr, 0, BIT(port),
				 usb4 ? BIT(port) : 0);
	if (ret)
		return ret;
	ret = regmap_read(a14_usb4_tcsr, 0, &val);
	if (ret)
		return ret;
	if (!!(val & BIT(port)) != usb4)
		return -EIO;
	a14_usb4_route_tunneled[port] = usb4;
	a14_usb4_route_verified[port] = true;
	return 0;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_set_route);

#if IS_BUILTIN(CONFIG_USB)
/* A native SuperSpeed root-port device cannot depend on a USB4 tunnel.
 * Only classify the exact native host/router pair with verified route
 * readback. Unknown, transitioning and tunneled paths retain the link.
 */
bool qcom_x1e_usb4_native_usb3(struct device *hc, struct device *router)
{
	struct platform_device *host, *nhi;
	struct resource *mmio;
	unsigned int port, val;

	if (!qcom_x1e_acpi_usb_enabled() || !READ_ONCE(a14_usb_ready) ||
	    !a14_usb4_tcsr || !hc || !router ||
	    hc->bus != &platform_bus_type || !hc->parent ||
	    hc->parent->bus != &platform_bus_type ||
	    router->bus != &platform_bus_type ||
	    !device_is_bound(router))
		return false;
	if (strcmp(to_platform_device(hc)->name, "xhci-hcd"))
		return false;
	host = to_platform_device(hc->parent);
	nhi = to_platform_device(router);
	if (strcmp(nhi->name, "qcom_usb4") || nhi->id < 0 || nhi->id >= 2 ||
	    !device_property_read_bool(router, "qcom,a14-usb4-three-irqs") ||
	    strcmp(host->name, "dwc3-qcom") || host->id != nhi->id + 1 ||
	    !ACPI_COMPANION(&host->dev) || !ACPI_COMPANION(router))
		return false;
	port = nhi->id;
	mmio = platform_get_resource(host, IORESOURCE_MEM, 0);
	if (!mmio || mmio->start != 0xa600000 + port * 0x200000 ||
	    resource_size(mmio) != 0xfc100)
		return false;

	guard(mutex)(&a14_usb4_route_lock);
	if (!a14_usb4_route_verified[port] || a14_usb4_route_tunneled[port] ||
	    regmap_read(a14_usb4_tcsr, 0, &val))
		return false;
	return !(val & BIT(port));
}
#endif

int qcom_x1e_usb4_check_rx_parent(struct device *dev, unsigned int port,
				 unsigned int lane, struct clk *mux,
				 unsigned int index)
{
	struct x1e_usb_gcc *gcc;

	if (!dev || dev->bus != &platform_bus_type || port >= 2 ||
	    lane >= 2 || index >= 2 || IS_ERR_OR_NULL(mux) ||
	    to_platform_device(dev)->id != port ||
	    strcmp(to_platform_device(dev)->name, "qcom_usb4") ||
	    !device_property_read_bool(dev, "qcom,a14-usb4-three-irqs"))
		return -EINVAL;
	if (!READ_ONCE(a14_usb_ready) || !a14_usb_gcc ||
	    !device_is_bound(&a14_usb_gcc->dev))
		return -EPROBE_DEFER;
	gcc = platform_get_drvdata(a14_usb_gcc);
	if (!gcc || !gcc->usb4_check_rx_parent)
		return -EPROBE_DEFER;

	return gcc->usb4_check_rx_parent(gcc, __clk_get_hw(mux), port, lane,
					index);
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_check_rx_parent);

int qcom_x1e_usb4_measure_window(struct device *dev, unsigned int port,
				  bool active)
{
	struct x1e_usb_gcc *gcc;

	if (!dev || dev->bus != &platform_bus_type || port >= 2 ||
	    to_platform_device(dev)->id != port ||
	    strcmp(to_platform_device(dev)->name, "qcom_usb4") ||
	    !device_property_read_bool(dev, "qcom,a14-usb4-three-irqs"))
		return -EINVAL;
	if (!READ_ONCE(a14_usb_ready) || !a14_usb_gcc ||
	    !device_is_bound(&a14_usb_gcc->dev))
		return -EPROBE_DEFER;
	gcc = platform_get_drvdata(a14_usb_gcc);
	if (!gcc || !gcc->usb4_measure_window)
		return -EPROBE_DEFER;

	return gcc->usb4_measure_window(gcc, port, active);
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_measure_window);

static int a14_usb4_add_pinctrl(void)
{
	struct x1e_usb_gcc *gcc = platform_get_drvdata(a14_usb_gcc);
	int ret;

	if (!gcc || !gcc->usb4_domains[0] || a14_usb4_pins_ready)
		return 0;
	ret = devm_pinctrl_register_mappings(&a14_usb_gcc->dev,
					    a14_usb4_sideband_maps,
					    ARRAY_SIZE(a14_usb4_sideband_maps));
	if (!ret)
		a14_usb4_pins_ready = true;
	return ret;
}

static int a14_usb_add_domains(struct device *parent)
{
	struct x1e_usb_gcc *gcc = platform_get_drvdata(a14_usb_gcc);
	unsigned int i;
	int ret;

	if (!gcc)
		return -EPROBE_DEFER;
	for (i = 0; i < X1E_USB_NUM_DOMAINS -
			(!qcom_x1e_acpi_hdmi_enabled()); i++) {
		struct a14_usb_domain_data data = { .domain = gcc->domains[i] };

		if (!a14_usb_domains[i]) {
			a14_usb_domains[i] = a14_usb_register(
				&a14_usb_cx->dev, "x1e-usb-domain", i, NULL, 0,
				NULL, &data, sizeof(data), NULL, NULL);
			if (IS_ERR(a14_usb_domains[i])) {
				ret = PTR_ERR(a14_usb_domains[i]);
				a14_usb_domains[i] = NULL;
				return ret;
			}
		}
		if (!device_is_bound(&a14_usb_domains[i]->dev))
			return -EPROBE_DEFER;
	}
	for (i = 0; i < ARRAY_SIZE(a14_usb4_domains); i++) {
		struct a14_usb_domain_data data = { .domain = gcc->usb4_domains[i] };

		if (!data.domain)
			continue;
		if (!a14_usb4_domains[i]) {
			struct platform_device *pd;

			pd = a14_usb_register(&a14_usb_cx->dev, "x1e-usb-domain",
					      X1E_USB_NUM_DOMAINS + i, NULL, 0,
					      NULL, &data, sizeof(data), NULL, NULL);
			if (IS_ERR(pd))
				return PTR_ERR(pd);
			a14_usb4_domains[i] = pd;
		}
		if (!device_is_bound(&a14_usb4_domains[i]->dev))
			return -EPROBE_DEFER;
	}
	return 0;
}

static int a14_usb_add_icc(struct device *rsc)
{
	static const char *const names[] = {
		"x1e-cnoc-cfg",	      "x1e-cnoc-main",
		"x1e-gem-noc",	      "x1e-mc-virt",
		"x1e-system-noc",     "x1e-usb-center-anoc",
		"x1e-usb-north-anoc", "x1e-usb-south-anoc"
	};
	static const struct property_entry props[] = {
		PROPERTY_ENTRY_BOOL("qcom,a14-native-icc"), {}
	};
	unsigned int i;
	int ret;

	if (!a14_usb_voter) {
		a14_usb_voter = a14_usb_register(rsc, "bcm_voter", 3407, NULL,
						 0, props, NULL, 0, NULL, NULL);
		if (IS_ERR(a14_usb_voter)) {
			ret = PTR_ERR(a14_usb_voter);
			a14_usb_voter = NULL;
			return ret;
		}
	}
	if (!device_is_bound(&a14_usb_voter->dev))
		return -EPROBE_DEFER;
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		if (!a14_usb_icc[i]) {
			dev_info(rsc, "native USB: registering ICC %s\n", names[i]);
			a14_usb_icc[i] = a14_usb_register(rsc, names[i], 3407,
							  NULL, 0, props, NULL,
							  0, NULL,
							  &a14_usb_voter->dev);
			if (IS_ERR(a14_usb_icc[i])) {
				ret = PTR_ERR(a14_usb_icc[i]);
				a14_usb_icc[i] = NULL;
				return ret;
			}
		}
		if (!device_is_bound(&a14_usb_icc[i]->dev))
			return -EPROBE_DEFER;
	}
	/* PCIe fabric is independent of USB readiness; the GEM supplier is bound. */
	if (IS_BUILTIN(CONFIG_PCI) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH) &&
	    !a14_pcie_mem) {
		a14_pcie_mem = a14_usb_register(rsc, "a14-pcie-mem", 3407,
					       NULL, 0, props, &a14_usb_icc[2],
					       sizeof(a14_usb_icc[2]), NULL,
					       &a14_usb_icc[2]->dev);
		if (IS_ERR(a14_pcie_mem)) {
			dev_warn(rsc, "native PCIe fabric registration failed: %ld\n",
				 PTR_ERR(a14_pcie_mem));
			a14_pcie_mem = NULL;
		}
	}
	if (IS_ENABLED(CONFIG_INTERCONNECT_QCOM_X1E_ACPI_LPASS) &&
	    !a14_lpass_root) {
		static const struct property_entry lpass_props[] = {
			PROPERTY_ENTRY_BOOL("qcom,x1e-acpi-lpass"),
			{ }
		};

		a14_lpass_root = a14_usb_register(&a14_usb_voter->dev,
				"x1e-acpi-lpass-icc", PLATFORM_DEVID_NONE,
				NULL, 0, lpass_props, NULL, 0, NULL,
				&a14_usb_voter->dev);
		if (IS_ERR(a14_lpass_root)) {
			dev_warn(rsc, "optional LPASS provider root failed: %ld\n",
				 PTR_ERR(a14_lpass_root));
			a14_lpass_root = NULL;
		}
	}
	return 0;
}

struct a14_usb_gpio_lookup {
	struct gpiod_lookup_table table;
	struct gpiod_lookup entries[3];
};
static struct a14_usb_gpio_lookup a14_usb_gpios[10];
static struct gpiod_lookup_table a14_usb_orientation = {
	.dev_id = "pmic_glink.ucsi.0",
	.table = { GPIO_LOOKUP_IDX("QCOM0C0C:00", 121, "orientation", 0,
				   GPIO_ACTIVE_HIGH),
		   GPIO_LOOKUP_IDX("QCOM0C0C:00", 123, "orientation", 1,
				   GPIO_ACTIVE_HIGH),
		   {} },
};

static void a14_usb_gpio_lookup(unsigned int n, const char *dev,
				const char *chip, unsigned int pin,
				const char *con, enum gpio_lookup_flags flags)
{
	struct a14_usb_gpio_lookup *lookup = &a14_usb_gpios[n];

	lookup->table.dev_id = dev;
	lookup->entries[0] =
		(struct gpiod_lookup)GPIO_LOOKUP(chip, pin, con, flags);
	gpiod_add_lookup_table(&lookup->table);
}

static struct regulator_consumer_supply a14_retimer_consumers[6][3] = {
	{ REGULATOR_SUPPLY("vdd", A14_RTM0),
	  REGULATOR_SUPPLY("vddar", A14_RTM0),
	  REGULATOR_SUPPLY("vddat", A14_RTM0) },
	{ REGULATOR_SUPPLY("vddio", A14_RTM0) },
	{ REGULATOR_SUPPLY("vdd33", A14_RTM0),
	  REGULATOR_SUPPLY("vdd33-cap", A14_RTM0) },
	{ REGULATOR_SUPPLY("vdd", A14_RTM1),
	  REGULATOR_SUPPLY("vddar", A14_RTM1),
	  REGULATOR_SUPPLY("vddat", A14_RTM1) },
	{ REGULATOR_SUPPLY("vddio", A14_RTM1) },
	{ REGULATOR_SUPPLY("vdd33", A14_RTM1),
	  REGULATOR_SUPPLY("vdd33-cap", A14_RTM1) },
};
static struct regulator_init_data a14_retimer_init[6];
static struct fixed_voltage_config a14_retimer_config[6];

static int a14_usb_add_gpios(struct device *dev)
{
	static const char *const parents[] = { "0-01", "0-05", "0-09" };
	static const char *const fixed_devnames[] = {
		"reg-fixed-voltage.34070", "reg-fixed-voltage.34071",
		"reg-fixed-voltage.34072", "reg-fixed-voltage.34073",
		"reg-fixed-voltage.34074", "reg-fixed-voltage.34075"
	};
	static const char *const rail_names[] = {
		"a14_rtm0_1p15", "a14_rtm0_1p8", "a14_rtm0_3p3",
		"a14_rtm1_1p15", "a14_rtm1_1p8", "a14_rtm1_3p3"
	};
	static const unsigned int voltages[] = { 1150000, 1800000, 3300000 };
	static const unsigned int counts[] = { 3, 1, 2 };
	struct device *gpio_devs[3] = {};
	struct gpio_desc *reset[2];
	const char *labels[3];
	unsigned int i;
	int ret = 0;

	if (a14_usb_fixed_ready)
		return 0;
	if (a14_usb_gpio_mappings)
		goto assert_reset;
	for (i = 0; i < ARRAY_SIZE(parents); i++) {
		gpio_devs[i] = bus_find_device(&platform_bus_type, NULL,
					       parents[i], a14_usb_gpio_match);
		if (!gpio_devs[i] || !device_is_bound(gpio_devs[i])) {
			ret = -EPROBE_DEFER;
			goto put;
		}
		labels[i] = dev_name(gpio_devs[i]);
	}
	/* PMIC GPIO APIs are zero-based; board DT specifiers are one-based. */
	a14_usb_gpio_lookup(0, A14_RTM0, labels[0], 9, "reset",
			    GPIO_ACTIVE_LOW);
	a14_usb_gpio_lookup(1, A14_RTM1, "QCOM0C0C:00", 176, "reset",
			    GPIO_ACTIVE_LOW);
	a14_usb_gpio_lookup(2, A14_PTN, "QCOM0C0C:00", 184, "reset",
			    GPIO_ACTIVE_LOW);
	a14_usb_gpio_lookup(3, fixed_devnames[0], labels[1], 7, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpio_lookup(4, fixed_devnames[1], labels[2], 7, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpio_lookup(5, fixed_devnames[2], labels[0], 10, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpio_lookup(6, fixed_devnames[3], "QCOM0C0C:00", 188, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpio_lookup(7, fixed_devnames[4], "QCOM0C0C:00", 175, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpio_lookup(8, fixed_devnames[5], "QCOM0C0C:00", 186, NULL,
			    GPIO_ACTIVE_HIGH);
	a14_usb_gpios[9].table.dev_id = dev_name(dev);
	a14_usb_gpios[9].entries[0] = (struct gpiod_lookup)GPIO_LOOKUP_IDX(
		labels[0], 9, "retimer-reset", 0, GPIO_ACTIVE_LOW);
	a14_usb_gpios[9].entries[1] = (struct gpiod_lookup)GPIO_LOOKUP_IDX(
		"QCOM0C0C:00", 176, "retimer-reset", 1, GPIO_ACTIVE_LOW);
	gpiod_add_lookup_table(&a14_usb_gpios[9].table);
assert_reset:
	/* Assert reset before fixed-regulator registration can lower a gate. */
	reset[0] = gpiod_get_index(dev, "retimer-reset", 0, GPIOD_OUT_HIGH);
	if (IS_ERR(reset[0])) {
		ret = PTR_ERR(reset[0]);
		goto remove_lookups;
	}
	reset[1] = gpiod_get_index(dev, "retimer-reset", 1, GPIOD_OUT_HIGH);
	if (IS_ERR(reset[1])) {
		ret = PTR_ERR(reset[1]);
		gpiod_put(reset[0]);
		goto remove_lookups;
	}
	for (i = 0; i < ARRAY_SIZE(a14_usb_fixed); i++) {
		struct regulator_init_data *init = &a14_retimer_init[i];
		struct fixed_voltage_config *config = &a14_retimer_config[i];

		init->constraints.name = rail_names[i];
		init->constraints.min_uV = voltages[i % 3];
		init->constraints.max_uV = voltages[i % 3];
		init->constraints.valid_ops_mask = REGULATOR_CHANGE_STATUS;
		init->consumer_supplies = a14_retimer_consumers[i];
		init->num_consumer_supplies = counts[i % 3];
		config->supply_name = rail_names[i];
		config->microvolts = voltages[i % 3];
		config->init_data = init;
		if (!a14_usb_fixed[i]) {
			a14_usb_fixed[i] = a14_usb_register(
				dev, "reg-fixed-voltage", 34070 + i, NULL, 0,
				NULL, config, sizeof(*config), NULL, NULL);
			if (IS_ERR(a14_usb_fixed[i])) {
				ret = PTR_ERR(a14_usb_fixed[i]);
				a14_usb_fixed[i] = NULL;
				break;
			}
		}
	}
	gpiod_put(reset[1]);
	gpiod_put(reset[0]);
	/* Keep mappings across deferral: published regulator devices use them. */
	a14_usb_gpio_mappings = true;
	if (!ret) {
		for (i = 0; i < ARRAY_SIZE(a14_usb_fixed); i++)
			if (!device_is_bound(&a14_usb_fixed[i]->dev)) {
				ret = -EPROBE_DEFER;
				break;
			}
		if (!ret)
			a14_usb_fixed_ready = true;
	}
	goto put;
remove_lookups:
	for (i = 0; i < ARRAY_SIZE(a14_usb_gpios); i++)
		gpiod_remove_lookup_table(&a14_usb_gpios[i].table);
put:
	for (i = 0; i < ARRAY_SIZE(gpio_devs); i++)
		put_device(gpio_devs[i]);
	return ret;
}

struct a14_usb_i2c_check {
	unsigned int index;
	unsigned int seen;
	unsigned int address;
	acpi_handle adapter;
	int error;
};

static acpi_status a14_usb_check_i2c_resource(struct acpi_resource *res,
					      void *data)
{
	struct a14_usb_i2c_check *check = data;
	struct acpi_resource_i2c_serialbus *bus;
	acpi_handle adapter;

	if (res->type != ACPI_RESOURCE_TYPE_SERIAL_BUS ||
	    res->data.common_serial_bus.type != ACPI_RESOURCE_SERIAL_TYPE_I2C)
		return AE_OK;
	if (check->seen++ != check->index)
		return AE_OK;
	bus = &res->data.i2c_serial_bus;
	if (bus->slave_address != check->address ||
	    !bus->resource_source.string_ptr ||
	    ACPI_FAILURE(acpi_get_handle(NULL, bus->resource_source.string_ptr,
					 &adapter)) ||
	    adapter != check->adapter)
		check->error = -EINVAL;
	else
		check->error = 0;
	return AE_OK;
}

static int a14_usb_add_i2c(void)
{
	static const char *const paths[] = { "\\_SB.USB3", "\\_SB.UCS0",
					     "\\_SB.UCS0" };
	static const char *const names[] = { "a14-ptn3222", "a14-ps8830-0",
					     "a14-ps8830-1" };
	static const unsigned int indices[] = { 1, 0, 1 };
	static const char *const adapters[] = { "\\_SB.I2C6", "\\_SB.I2C4",
						"\\_SB.I2C8" };
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(a14_usb_i2c); i++) {
		struct i2c_board_info info = {};
		struct a14_usb_i2c_check check = { .index = indices[i],
						   .address = i ? 8 : 0x4f,
						   .error = -ENODEV };
		struct acpi_device *adev;
		acpi_handle handle;

		if (a14_usb_i2c[i])
			continue;
		if (ACPI_FAILURE(acpi_get_handle(NULL, (acpi_string)paths[i],
						 &handle)))
			return -ENODEV;
		adev = acpi_get_acpi_dev(handle);
		if (!adev)
			return -ENODEV;
		if (ACPI_FAILURE(acpi_get_handle(NULL, (acpi_string)adapters[i],
						 &check.adapter)) ||
		    ACPI_FAILURE(acpi_walk_resources(handle, METHOD_NAME__CRS,
						     a14_usb_check_i2c_resource,
						     &check)))
			check.error = -ENODEV;
		if (check.error) {
			acpi_put_acpi_dev(adev);
			return check.error;
		}
		strscpy(info.type, i ? "ps8830" : "ptn3222", sizeof(info.type));
		info.dev_name = names[i];
		info.fwnode = software_node_fwnode(
			i ? a14_usb_retimer_nodes[i - 1] : A14_USB_PTN_NODE);
		a14_usb_i2c[i] = i2c_acpi_new_device_by_fwnode(
			acpi_fwnode_handle(adev), indices[i], &info);
		acpi_put_acpi_dev(adev);
		if (IS_ERR(a14_usb_i2c[i])) {
			ret = PTR_ERR(a14_usb_i2c[i]);
			a14_usb_i2c[i] = NULL;
			return ret;
		}
		if (a14_usb_i2c[i]->addr != (i ? 8 : 0x4f))
			return -EINVAL;
	}
	return 0;
}

static int a14_usb_add_phys(struct device *parent)
{
	static const resource_size_t bases[] = { 0x88e1000, 0x88e2000,
						 0xfd3000,  0xfd9000,
						 0x88e3000, 0x88e5000,
						 0xfd5000,  0xfda000 };
	static const char *const names[] = {
		"x1e-snps-eusb2", "x1e-snps-eusb2", "x1e-snps-eusb2",
		"x1e-snps-eusb2", "x1e-qmp-usb3",   "x1e-qmp-usb3",
		"x1e-qmp-combo",  "x1e-qmp-combo"
	};
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(a14_usb_phys); i++) {
		struct resource res = DEFINE_RES_MEM(bases[i], i < 4 ? 0x154 :
							       i < 6 ? 0x2000 :
								       0x4000);
		struct device *supplier;
		int id = i < 4 ? i : i < 6 ? i - 4 : i - 6;

		if (a14_usb_phys[i])
			continue;
		supplier =
			i < 4 ? &a14_usb_cx->dev :
				&a14_usb_domains[X1E_USB_MP_PHY0 + i - 4]->dev;
		a14_usb_phys[i] = a14_usb_register(
			parent, names[i], id, &res, 1, NULL, NULL, 0,
			i >= 6 ? a14_usb_combo_nodes[i - 6] :
			i >= 4 ? a14_usb_mp_phy_nodes[i - 4] :
				 a14_usb_snps_nodes[i],
			supplier);
		if (IS_ERR(a14_usb_phys[i])) {
			ret = PTR_ERR(a14_usb_phys[i]);
			a14_usb_phys[i] = NULL;
			return ret;
		}
	}
	/*
	 * The dedicated SS2 HDMI PHY is independent of the other USB PHYs.
	 * Do not stall the DRM component master on a USB2 repeater.
	 */
	if (qcom_x1e_acpi_hdmi_enabled()) {
		struct resource res = DEFINE_RES_MEM(0x00fdf000, 0x4000);

		if (!a14_hdmi_phy) {
			a14_hdmi_phy = a14_usb_register(
				parent, "x1e-qmp-combo", 2, &res, 1,
				a14_hdmi_combo_props, NULL, 0, NULL,
				&a14_usb_domains[X1E_USB_TERTIARY_PHY]->dev);
			if (IS_ERR(a14_hdmi_phy)) {
				ret = PTR_ERR(a14_hdmi_phy);
				a14_hdmi_phy = NULL;
				return ret;
			}
		}
		if (!device_is_bound(&a14_hdmi_phy->dev))
			return dev_err_probe(parent, -EPROBE_DEFER,
					     "HDMI SS2 PHY provider not bound\n");
	}
	/*
	 * USB host children already have per-PHY supplier links and require
	 * valid PHY handles. When HDMI is requested, do not allow a failed
	 * USB2 PHY to prevent the separate HDMI controller from probing.
	 */
	for (i = 0; i < ARRAY_SIZE(a14_usb_phys); i++) {
		if (device_is_bound(&a14_usb_phys[i]->dev))
			continue;
		if (!qcom_x1e_acpi_hdmi_enabled())
			return -EPROBE_DEFER;
		dev_warn(parent, "HDMI independent: USB PHY %s unbound; affected USB hosts defer\n",
			 dev_name(&a14_usb_phys[i]->dev));
	}
	return 0;
}

static int a14_usb_board_probe(struct platform_device *pdev)
{
	struct generic_pm_domain *cx;
	struct device *rsc;
	const char *stage = "RSC";
	int ret;

	if (!qcom_x1e_acpi_usb_enabled() || !a14_usb_graph_ready)
		return -ENODEV;
	rsc = bus_find_device(&platform_bus_type, NULL, NULL,
			      a14_usb_rsc_match);
	if (!rsc)
		return -EPROBE_DEFER;
	if (!device_is_bound(rsc)) {
		ret = -EPROBE_DEFER;
		goto put_rsc;
	}
	stage = "CX power domain";
	if (!a14_usb_cx) {
		struct a14_usb_domain_data data = { .cx = true };

		cx = qcom_x1e_usb_cx_domain();
		if (IS_ERR(cx)) {
			ret = PTR_ERR(cx);
			goto put_rsc;
		}
		data.domain = cx;
		a14_usb_cx = a14_usb_register(&pdev->dev, "x1e-usb-domain",
					      3407, NULL, 0, NULL, &data,
					      sizeof(data), NULL, NULL);
		if (IS_ERR(a14_usb_cx)) {
			ret = PTR_ERR(a14_usb_cx);
			a14_usb_cx = NULL;
			goto put_rsc;
		}
	}
	if (!device_is_bound(&a14_usb_cx->dev)) {
		ret = -EPROBE_DEFER;
		goto put_rsc;
	}
	/* Power the register interface while GCC reads and initializes GDSCs. */
	ret = pm_runtime_resume_and_get(&a14_usb_cx->dev);
	if (ret < 0)
		goto put_rsc;
	stage = "RPMh regulator provider";
	{
		struct device *regulators;

		regulators =
			bus_find_device_by_name(&platform_bus_type, NULL,
						"qcom-rpmh-native-regulators");
		ret = regulators && device_is_bound(regulators) ? 0 :
								  -EPROBE_DEFER;
		put_device(regulators);
	}
	if (!ret) {
		stage = "GCC and reference clocks";
		ret = a14_usb_add_clocks(rsc);
	}
	if (!ret) {
		stage = "USB power domains";
		ret = a14_usb4_add_clocks();
		if (!ret)
			ret = a14_usb4_add_tcsr(&a14_usb_gcc->dev);
		if (!ret)
			ret = a14_usb4_add_pinctrl();
		if (!ret)
			ret = a14_usb_add_domains(&pdev->dev);
	}
	pm_runtime_put_sync(&a14_usb_cx->dev);
	if (ret)
		goto put_rsc;
	stage = "interconnect providers";
	ret = a14_usb_add_icc(rsc);
	if (ret)
		goto put_rsc;
	stage = "retimer GPIO supplies";
	ret = a14_usb_add_gpios(&pdev->dev);
	if (ret)
		goto put_rsc;
	stage = "repeater and retimer I2C clients";
	ret = a14_usb_add_i2c();
	if (ret)
		goto put_rsc;
	stage = "PHY providers";
	ret = a14_usb_add_phys(&pdev->dev);
	if (ret)
		goto put_rsc;
	WRITE_ONCE(a14_usb_ready, true);
	dev_info(
		&pdev->dev,
		"native USB suppliers registered; controllers use real ACPI/IORT resources\n");
put_rsc:
	put_device(rsc);
	return ret ? dev_err_probe(&pdev->dev, ret, "native USB: %s\n", stage) :
		     0;
}

#ifdef CONFIG_PM_SLEEP
static bool a14_usb_sleep_clients_quiescent(void)
{
	static const char * const names[] = {
		"dwc3-qcom.0", "dwc3-qcom.1", "dwc3-qcom.2",
		"qcom_usb4.0", "qcom_usb4.1",
	};
	unsigned int i;

	if (!READ_ONCE(a14_usb_ready) || !a14_usb_cx)
		return false;
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, names[i]);
		bool ready;

		if (!dev)
			return false;
		ready = device_is_bound(dev) && !dev->of_node && dev->power.is_suspended &&
			!device_may_wakeup(dev) && !device_wakeup_path(dev);
		put_device(dev);
		if (!ready)
			return false;
	}
	return true;
}

static int a14_usb_board_suspend_late(struct device *dev)
{
	if (!a14_usb_sleep_clients_quiescent() || a14_usb_cx->dev.parent != dev)
		return 0;
	return qcom_a14_usb_cx_system_sleep(&a14_usb_cx->dev, true);
}

static int a14_usb_board_resume_early(struct device *dev)
{
	if (!a14_usb_cx || a14_usb_cx->dev.parent != dev)
		return 0;
	return qcom_a14_usb_cx_system_sleep(&a14_usb_cx->dev, false);
}

static const struct dev_pm_ops a14_usb_board_pm = {
	.suspend_late = a14_usb_board_suspend_late,
	.resume_early = a14_usb_board_resume_early,
};
#endif

static struct platform_driver a14_usb_board_driver = {
	.probe = a14_usb_board_probe,
	.driver = {
		.name = "x1e-acpi-usb", .suppress_bind_attrs = true,
#ifdef CONFIG_PM_SLEEP
		.pm = &a14_usb_board_pm,
#endif
	},
};

struct a14_usb_host_data {
	struct platform_device *child;
	unsigned int wake_irqs[6];
	unsigned int num_wake;
};

static void a14_usb_host_release(void *data)
{
	struct a14_usb_host_data *host = data;
	unsigned int i;

	if (host->child)
		a14_usb_unregister(host->child);
	for (i = 0; i < host->num_wake; i++)
		qcom_pdc_acpi_free_irq(host->wake_irqs[i]);
}

/* Keep ownership while suppliers defer; generic xHCI lacks this PHY graph. */
static int a14_usb_claim_host(struct platform_device *pdev)
{
	int ret;

	ret = device_set_driver_override(&pdev->dev, pdev->dev.driver->name);
	if (ret)
		return ret;
	return READ_ONCE(a14_usb_ready) ? 0 : -EPROBE_DEFER;
}

/*
 * Firmware maps the role-switch containers (URS0/URS1), while the USB child
 * describes the root hub. Keep that child companion, but configure DMA using
 * the named owner and its firmware input ID. Handle lookup also avoids _SB
 * padding differences in the generic IORT path-string comparison.
 */
static int a14_usb_host_dma(struct platform_device *child,
			    struct acpi_device *owner, unsigned int index)
{
	static const u32 input_ids[] = { 0x80030060, 0x80030000, 0x80030020 };
	static const u32 stream_ids[] = { 0x1400, 0x1420, 0x1460 };
	struct device *dev = &child->dev;
	struct iommu_fwspec *fwspec;
	enum dev_dma_attr attr;
	u64 limit;
	int ret;

	if (!owner || index >= ARRAY_SIZE(input_ids))
		return -EINVAL;
	attr = iort_named_component_dma_attr(owner->handle);
	if (attr != DEV_DMA_NON_COHERENT ||
	    acpi_get_dma_attr(ACPI_COMPANION(dev)) != attr)
		return -EINVAL;
	ret = iort_named_component_dma_limit(owner->handle, &limit);
	if (ret)
		return ret;

	mutex_lock(&iommu_probe_device_lock);
	ret = iort_iommu_configure_ids(dev, owner->handle, &input_ids[index], 1);
	if (!ret) {
		fwspec = dev_iommu_fwspec_get(dev);
		if (!fwspec || fwspec->num_ids != 1 ||
		    fwspec->ids[0] != stream_ids[index])
			ret = -EINVAL;
	}
	if (ret)
		iommu_fwspec_abort(dev);
	mutex_unlock(&iommu_probe_device_lock);
	if (ret)
		return ret;

	/* xHCI may widen dma_mask later; the firmware bus aperture still applies. */
	dev->coherent_dma_mask = limit;
	dev->dma_mask = &dev->coherent_dma_mask;
	dev->bus_dma_limit = limit;
	dev_info(&child->dev,
		 "native USB DMA owner=%s input=%#x sid=%#x limit=%#llx noncoherent\n",
		 acpi_device_bid(owner), input_ids[index], stream_ids[index], limit);
	return 0;
}

static const char * const a14_usb4_reset_names[] = {
	"core",
	"sys",
	"rx0",
	"rx1",
	"usb_pipe",
	"pcie_pipe",
	"tmu",
	"hia_master",
	"dp0",
	"dp1",
};
static const struct software_node_ref_args a14_usb4_reset_refs_0[] = {
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_USB4_SYS_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_RX_CLK_0_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_RX_CLK_1_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_USB_PIPE_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_PCIE_PIPE_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_TMU_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_HIA_MSTR_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_DP0_MAX_PCLK_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_0_MISC_DP1_MAX_PCLK_BCR),
};
static const struct property_entry a14_usb4_props_0[] = {
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb4_reset_refs_0),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb4_reset_names),
	PROPERTY_ENTRY_STRING("firmware-name", "qcom/x1e80100/usb4.bin"),
	PROPERTY_ENTRY_BOOL("qcom,a14-usb4-three-irqs"),
	{}
};
static const struct software_node_ref_args a14_usb4_reset_refs_1[] = {
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_USB4_SYS_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_RX_CLK_0_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_RX_CLK_1_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_USB_PIPE_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_PCIE_PIPE_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_TMU_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_HIA_MSTR_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_DP0_MAX_PCLK_BCR),
	SOFTWARE_NODE_REFERENCE(A14_USB_GCC_NODE, GCC_USB4_1_MISC_DP1_MAX_PCLK_BCR),
};
static const struct property_entry a14_usb4_props_1[] = {
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb4_reset_refs_1),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb4_reset_names),
	PROPERTY_ENTRY_STRING("firmware-name", "qcom/x1e80100/usb4.bin"),
	PROPERTY_ENTRY_BOOL("qcom,a14-usb4-three-irqs"),
	{}
};

int qcom_x1e_usb4_add_properties(struct platform_device *child, unsigned int port)
{
	if (!child || port >= 2 || child->id != port ||
	    strcmp(child->name, "qcom_usb4") || device_is_registered(&child->dev))
		return -EINVAL;
	if (!READ_ONCE(a14_usb_ready) || !a14_usb4_pins_ready ||
	    !a14_usb4_tcsr ||
	    a14_usb4_next_clock != ARRAY_SIZE(a14_usb4_clocks))
		return -EPROBE_DEFER;
	return device_create_managed_software_node(&child->dev,
		port ? a14_usb4_props_1 : a14_usb4_props_0, NULL);
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_add_properties);

/* USB4 ACPI ports use the parent named component in IORT. */
int qcom_x1e_usb4_prepare_dma(struct platform_device *child,
			      struct platform_device *owner, unsigned int port)
{
	static const u32 input[] = { 0x80030080, 0x800300a0 };
	static const u32 sid[] = { 0x1440, 0x1480 };
	static const char * const names[] = { "PRT0", "PRT1" };
	struct acpi_device *acpi_owner, *acpi_port;
	struct device *dev;
	struct iommu_fwspec *fwspec;
	acpi_handle expected_owner, expected_port;
	u64 limit, adr;
	int ret;

	if (!a14_usb4_requested || !child || !owner ||
	    port >= ARRAY_SIZE(input) || !qcom_x1e_acpi_usb_enabled())
		return -EINVAL;
	dev = &child->dev;
	if (device_is_registered(dev) || dev->parent != &owner->dev ||
	    child->id != port || strcmp(child->name, "qcom_usb4"))
		return -EINVAL;
	acpi_owner = ACPI_COMPANION(&owner->dev);
	acpi_port = ACPI_COMPANION(dev);
	if (!acpi_owner || !acpi_port ||
	    ACPI_FAILURE(acpi_get_handle(NULL, "\\_SB.UBF0", &expected_owner)) ||
	    acpi_owner->handle != expected_owner ||
	    ACPI_FAILURE(acpi_get_handle(expected_owner, (acpi_string)names[port],
					 &expected_port)) ||
	    acpi_port->handle != expected_port ||
	    ACPI_FAILURE(acpi_evaluate_integer(expected_port, "_ADR", NULL, &adr)) ||
	    adr != port)
		return -ENODEV;
	if (iort_named_component_dma_attr(expected_owner) != DEV_DMA_NON_COHERENT ||
	    acpi_get_dma_attr(acpi_port) != DEV_DMA_NON_COHERENT)
		return -EINVAL;
	ret = iort_named_component_dma_limit(expected_owner, &limit);
	if (ret)
		return ret;
	if (limit != DMA_BIT_MASK(40))
		return -EINVAL;

	mutex_lock(&iommu_probe_device_lock);
	if (dev_iommu_fwspec_get(dev)) {
		ret = -EBUSY;
		goto unlock;
	}
	ret = iort_iommu_configure_ids(dev, expected_owner, &input[port], 1);
	if (!ret) {
		fwspec = dev_iommu_fwspec_get(dev);
		if (!fwspec || fwspec->num_ids != 1 || fwspec->ids[0] != sid[port])
			ret = -EINVAL;
	}
	if (ret)
		iommu_fwspec_abort(dev);
unlock:
	mutex_unlock(&iommu_probe_device_lock);
	if (ret)
		return ret;
	dev->coherent_dma_mask = limit;
	dev->dma_mask = &dev->coherent_dma_mask;
	dev->bus_dma_limit = limit;
	return 0;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_prepare_dma);

/* The board providers have machine lifetime. The tunnel is not a permanent
 * runtime-PM supplier: the router FSM owns its independent runtime vote.
 */
int qcom_x1e_usb4_link_suppliers(struct device *dev, unsigned int port,
				struct device **tunnel)
{
	struct device *suppliers[4];
	unsigned int i;

	if (!dev || !tunnel || port >= 2 || !device_is_registered(dev) ||
	    device_is_bound(dev))
		return -EINVAL;
	*tunnel = NULL;
	if (!READ_ONCE(a14_usb_ready) || !a14_usb_cx ||
	    !a14_usb4_domains[port] || !a14_usb4_domains[port + 2] ||
	    !a14_usb_phys[6 + port] || !a14_usb_gcc)
		return -EPROBE_DEFER;
	suppliers[0] = &a14_usb_cx->dev;
	suppliers[1] = &a14_usb4_domains[port]->dev;
	suppliers[2] = &a14_usb_phys[6 + port]->dev;
	suppliers[3] = &a14_usb_gcc->dev;
	for (i = 0; i < ARRAY_SIZE(suppliers); i++)
		if (!device_is_bound(suppliers[i]))
			return -EPROBE_DEFER;
	if (!device_is_bound(&a14_usb4_domains[port + 2]->dev))
		return -EPROBE_DEFER;
	/* The publisher keeps a probe barrier until all links exist and
	 * unregisters the child on failure, which removes any partial links.
	 */
	for (i = 0; i < ARRAY_SIZE(suppliers); i++)
		if (!device_link_add(dev, suppliers[i], DL_FLAG_PM_RUNTIME |
					       DL_FLAG_AUTOPROBE_CONSUMER))
			return -ENOMEM;
	*tunnel = &a14_usb4_domains[port + 2]->dev;
	return 0;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_link_suppliers);

/* Hamoa vendor windows. Router base and accessed offsets are checked
 * against the OEM filter; lengths are the non-overlapping RFC subwindows.
 * Do not expose the unqualified PCIe adapter window on native ACPI.
 */
static const struct {
	const char *name;
	u32 offset, size;
} a14_usb4_mmio[] = {
	{ "router_cs", 0x0, 0x70 },
	{ "nhi", 0x3f000, 0x40000 },
	{ "port_group", 0xd000, 0x1000 },
	{ "pcie_cfg", 0x82000, 0x1000 },
	{ "sideband", 0x12000, 0x1000 },
	{ "usb_cfg", 0x81000, 0x1000 },
	{ "uc_ram", 0x13000, 0xe000 },
	{ "router_cfg", 0x8000, 0x70 },
	{ "uc_per", 0x21000, 0x2000 },
	{ "lane0_cs", 0x2000, 0x1000 },
	{ "cfg", 0x7f000, 0x1000 },
};
static const char * const a14_usb4_irq_names[] = { "ring_data", "wake", "fw" };

static int a14_usb4_validate_resources(const struct resource *res,
				       unsigned int count, unsigned int port)
{
	unsigned long mem_seen = 0, irq_seen = 0;
	resource_size_t base;
	unsigned int i, j;

	if (!res || port >= 2 ||
	    count != ARRAY_SIZE(a14_usb4_mmio) + ARRAY_SIZE(a14_usb4_irq_names))
		return -EINVAL;
	base = 0x15600000 + port * 0x100000;
	if (!res[0].name || strcmp(res[0].name, "router_cs") ||
	    resource_type(&res[0]) != IORESOURCE_MEM)
		return -EINVAL;
	for (i = 0; i < count; i++) {
		if (!res[i].name || res[i].end < res[i].start)
			return -EINVAL;
		if (resource_type(&res[i]) == IORESOURCE_MEM) {
			for (j = 0; j < ARRAY_SIZE(a14_usb4_mmio); j++) {
				if (strcmp(res[i].name, a14_usb4_mmio[j].name))
					continue;
				if (test_and_set_bit(j, &mem_seen) ||
				    res[i].start != base + a14_usb4_mmio[j].offset ||
				    resource_size(&res[i]) != a14_usb4_mmio[j].size)
					return -EINVAL;
				break;
			}
			if (j == ARRAY_SIZE(a14_usb4_mmio))
				return -EINVAL;
		} else if (resource_type(&res[i]) == IORESOURCE_IRQ) {
			if (!res[i].start || res[i].start != res[i].end ||
			    !irq_get_irq_data(res[i].start))
				return -EINVAL;
			for (j = 0; j < ARRAY_SIZE(a14_usb4_irq_names); j++) {
				if (strcmp(res[i].name, a14_usb4_irq_names[j]))
					continue;
				if (test_and_set_bit(j, &irq_seen))
					return -EINVAL;
				break;
			}
			if (j == ARRAY_SIZE(a14_usb4_irq_names))
				return -EINVAL;
		} else {
			return -EINVAL;
		}
		for (j = 0; j < i; j++)
			if (!strcmp(res[i].name, res[j].name) ||
			    (resource_type(&res[i]) == resource_type(&res[j]) &&
			     resource_overlaps(&res[i], &res[j])))
				return -EINVAL;
	}
	return mem_seen == GENMASK(ARRAY_SIZE(a14_usb4_mmio) - 1, 0) &&
	       irq_seen == GENMASK(ARRAY_SIZE(a14_usb4_irq_names) - 1, 0) ? 0 : -EINVAL;
}

/* Compare the named NHI and wake resources to the actual port _CRS. */
static int a14_usb4_validate_acpi(struct acpi_device *adev,
				 const struct resource *res, unsigned int count,
				 unsigned int port)
{
	static const unsigned int gsis[][3] = {
		{ 0x1f8, 0x11f, 0x263 }, { 0x27d, 0x22b, 0x27f },
	};
	resource_size_t base = 0x1563f000 + port * 0x100000;
	struct resource_entry *entry;
	const struct resource *nhi = NULL, *ring = NULL, *wake = NULL, *fw = NULL;
	unsigned int mem_count = 0, irq_count = 0, i;
	LIST_HEAD(list);
	int ret;

	if (port >= ARRAY_SIZE(gsis))
		return -EINVAL;
	for (i = 0; i < count; i++) {
		if (!strcmp(res[i].name, "nhi"))
			nhi = &res[i];
		else if (!strcmp(res[i].name, "ring_data"))
			ring = &res[i];
		else if (!strcmp(res[i].name, "wake"))
			wake = &res[i];
		else if (!strcmp(res[i].name, "fw"))
			fw = &res[i];
	}
	if (!nhi || !ring || !wake || !fw ||
	    resource_type(nhi) != IORESOURCE_MEM ||
	    resource_type(ring) != IORESOURCE_IRQ ||
	    resource_type(wake) != IORESOURCE_IRQ ||
	    resource_type(fw) != IORESOURCE_IRQ)
		return -EINVAL;
	ret = acpi_dev_get_resources(adev, &list, NULL, NULL);
	if (ret < 0)
		return ret;
	ret = -EINVAL;
	resource_list_for_each_entry(entry, &list) {
		const struct resource *r = entry->res;
		struct irq_data *irq;

		if (resource_type(r) == IORESOURCE_MEM) {
			if (++mem_count != 1 || r->start != base ||
			    resource_size(r) != 0xbffff ||
			    !resource_contains(r, nhi))
				goto out;
			continue;
		}
		if (resource_type(r) != IORESOURCE_IRQ)
			continue;
		if (irq_count >= ARRAY_SIZE(gsis[port]) ||
		    r->start != r->end)
			goto out;
		irq = irq_get_irq_data(r->start);
		if (!irq || irq->hwirq != gsis[port][irq_count])
			goto out;
		if (irq_count == 0 && (ring->start != r->start ||
				       !(r->flags & IORESOURCE_IRQ_HIGHLEVEL)))
			goto out;
		if (irq_count == 1 && (wake->start != r->start ||
				       !(r->flags & IORESOURCE_IRQ_HIGHEDGE)))
			goto out;
		if (irq_count == 2 && (fw->start != r->start ||
				       !(r->flags & IORESOURCE_IRQ_HIGHLEVEL)))
			goto out;
		irq_count++;
	}
	if (mem_count == 1 && irq_count == ARRAY_SIZE(gsis[port]))
		ret = 0;
out:
	acpi_dev_free_resource_list(&list);
	return ret;
}

static int a14_usb4_check_clock(const char *name,
				const char * const *parents, unsigned int count)
{
	struct clk_hw *hw, *parent;
	struct clk *clk;
	unsigned int i;
	int ret = 0;

	clk = clk_get_sys(NULL, name);
	if (IS_ERR(clk))
		return PTR_ERR(clk) == -ENOENT ? -EPROBE_DEFER : PTR_ERR(clk);

	hw = __clk_get_hw(clk);
	if (clk_hw_get_num_parents(hw) != count) {
		ret = -EINVAL;
		goto out;
	}
	for (i = 0; i < count; i++) {
		parent = clk_hw_get_parent_by_index(hw, i);
		if (!parent) {
			ret = -EPROBE_DEFER;
			break;
		}
		if (strcmp(clk_hw_get_name(parent), parents[i])) {
			ret = -EINVAL;
			break;
		}
	}
out:
	clk_put(clk);
	return ret;
}

static int a14_usb4_sources_ready(unsigned int port)
{
	static const struct {
		const char *suffix;
		const char *parent[2];
		unsigned int count;
	} inputs[] = {
		{ "phy_dp0_clk_src", { "gcc_usb4_%u_phy_dp0_gmux_clk_src" }, 1 },
		{ "phy_dp1_clk_src", { "gcc_usb4_%u_phy_dp1_gmux_clk_src" }, 1 },
		{ "phy_p2rr2p_pipe_clk_src", { "usb4_%u_phy_gcc_usb4_pcie_pipe_clk" }, 1 },
		{ "phy_pcie_pipe_mux_clk_src", { "gcc_usb4_%u_phy_pcie_pipegmux_clk_src" }, 1 },
		{ "phy_rx0_clk_src", { "qusb4phy_%u_gcc_usb4_rx0_clk", "a14_usb_xo" }, 2 },
		{ "phy_rx1_clk_src", { "qusb4phy_%u_gcc_usb4_rx1_clk", "a14_usb_xo" }, 2 },
		{ "phy_sys_clk_src", { "gcc_usb4_%u_phy_sys_pipegmux_clk_src",
				      "usb4_%u_phy_gcc_usb4_pcie_pipe_clk" }, 2 },
	};
	const char *parents[3], *which;
	char names[3][64], clock[64];
	unsigned int i, j;
	int ret;

	if (port >= 2)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(inputs); i++) {
		snprintf(clock, sizeof(clock), "gcc_usb4_%u_%s", port,
			 inputs[i].suffix);
		for (j = 0; j < inputs[i].count; j++) {
			snprintf(names[j], sizeof(names[j]), inputs[i].parent[j], port);
			parents[j] = names[j];
		}
		ret = a14_usb4_check_clock(clock, parents, inputs[i].count);
		if (ret)
			return ret;
	}

	which = port ? "sec" : "prim";
	snprintf(clock, sizeof(clock), "gcc_usb34_%s_phy_pipe_clk_src", which);
	snprintf(names[0], sizeof(names[0]), "gcc_usb3_%s_phy_pipe_clk_src", which);
	snprintf(names[1], sizeof(names[1]), "usb4_%u_phy_gcc_usb4rtr_max_pipe_clk", port);
	snprintf(names[2], sizeof(names[2]), "gcc_usb4_%u_phy_pipegmux_clk_src", port);
	for (j = 0; j < ARRAY_SIZE(parents); j++)
		parents[j] = names[j];

	return a14_usb4_check_clock(clock, parents, ARRAY_SIZE(parents));
}

struct platform_device *qcom_x1e_usb4_register_router(
		struct platform_device *owner, unsigned int port,
		const struct resource *resources, unsigned int count)
{
	static const char * const names[] = { "PRT0", "PRT1" };
	struct platform_device *child;
	struct acpi_device *adev;
	struct device *tunnel;
	struct iommu_domain *domain;
	acpi_handle handle;
	int ret;

	if (!a14_usb4_requested || !owner || port >= 2 ||
	    !ACPI_HANDLE(&owner->dev))
		return ERR_PTR(-EINVAL);
	if (!READ_ONCE(a14_usb_ready) || !a14_usb4_pins_ready ||
	    !a14_usb4_tcsr || !a14_usb_phys[6 + port] ||
	    !device_is_bound(&a14_usb_phys[6 + port]->dev) ||
	    !device_property_read_bool(&a14_usb_phys[6 + port]->dev,
				       "qcom,a14-usb4-phy"))
		return ERR_PTR(-EPROBE_DEFER);
	ret = a14_usb4_sources_ready(port);
	if (ret)
		return ERR_PTR(ret);
	ret = a14_usb4_validate_resources(resources, count, port);
	if (ret)
		return ERR_PTR(ret);
	if (ACPI_FAILURE(acpi_get_handle(ACPI_HANDLE(&owner->dev),
				       (acpi_string)names[port], &handle)))
		return ERR_PTR(-ENODEV);
	adev = acpi_get_acpi_dev(handle);
	if (!adev)
		return ERR_PTR(-ENODEV);
	ret = a14_usb4_validate_acpi(adev, resources, count, port);
	if (ret)
		goto put_adev;
	child = platform_device_alloc("qcom_usb4", port);
	if (!child) {
		ret = -ENOMEM;
		goto put_adev;
	}
	child->dev.parent = &owner->dev;
	ACPI_COMPANION_SET(&child->dev, adev);
	ret = platform_device_add_resources(child, resources, count);
	if (ret)
		goto put_child;
	ret = qcom_x1e_usb4_add_properties(child, port);
	if (ret)
		goto put_child;
	ret = device_set_driver_override(&child->dev, A14_USB_PROBE_BARRIER);
	if (ret)
		goto put_child;
	ret = qcom_x1e_usb4_prepare_dma(child, owner, port);
	if (ret)
		goto put_child;
	ret = platform_device_add(child);
	if (ret)
		goto abort_dma;
	/* Never advertise a router as DMA-protected with an identity domain. */
	domain = iommu_get_domain_for_dev(&child->dev);
	if (!domain || !iommu_is_dma_domain(domain)) {
		ret = -EPROBE_DEFER;
		goto unregister;
	}
	ret = qcom_x1e_usb4_link_suppliers(&child->dev, port, &tunnel);
	if (ret)
		goto unregister;
	ret = device_set_driver_override(&child->dev, "qcom_usb4");
	if (ret)
		goto unregister;
	ret = device_attach(&child->dev);
	if (ret < 0 && ret != -EPROBE_DEFER)
		goto unregister;
	acpi_put_acpi_dev(adev);
	return child;
unregister:
	platform_device_unregister(child);
	goto put_adev;
abort_dma:
	mutex_lock(&iommu_probe_device_lock);
	iommu_fwspec_abort(&child->dev);
	mutex_unlock(&iommu_probe_device_lock);
put_child:
	platform_device_put(child);
put_adev:
	acpi_put_acpi_dev(adev);
	return ERR_PTR(ret);
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_register_router);

struct x1e_usb4_icc {
	struct device *dev;
	unsigned int port;
	struct icc_path *mem;
	struct icc_path *cfg;
	struct mutex lock;
	bool mem_active;
	bool cfg_active;
};

static void a14_usb4_icc_release(void *data)
{
	struct x1e_usb4_icc *icc = data;
	int ret;

	ret = qcom_x1e_usb4_icc_vote(icc, false);
	if (ret)
		dev_err(icc->dev, "USB4 ICC release failed: %d\n", ret);
	icc_put(icc->cfg);
	icc_put(icc->mem);
}

/* UBF D0 memory/config bandwidth targets, in kB/s. UBF's original
 * package also manages USB3. The native router votes its dedicated USB4
 * fabric endpoints; the USB3 controller keeps its own independent votes.
 */
struct x1e_usb4_icc *qcom_x1e_usb4_icc_get(struct device *dev, unsigned int port)
{
	struct x1e_usb4_icc *icc;
	int ret;

	if (!a14_usb4_requested || !dev || port >= 2)
		return ERR_PTR(-EINVAL);
	if (!READ_ONCE(a14_usb_ready))
		return ERR_PTR(-EPROBE_DEFER);
	icc = devm_kzalloc(dev, sizeof(*icc), GFP_KERNEL);
	if (!icc)
		return ERR_PTR(-ENOMEM);
	icc->dev = dev;
	icc->port = port;
	mutex_init(&icc->lock);
	icc->mem = qcom_icc_a14_usb4_get(dev, port, false);
	if (IS_ERR_OR_NULL(icc->mem))
		return ERR_PTR(icc->mem ? PTR_ERR(icc->mem) : -ENODEV);
	icc->cfg = qcom_icc_a14_usb4_get(dev, port, true);
	if (IS_ERR_OR_NULL(icc->cfg)) {
		ret = icc->cfg ? PTR_ERR(icc->cfg) : -ENODEV;
		icc_put(icc->mem);
		return ERR_PTR(ret);
	}
	ret = devm_add_action_or_reset(dev, a14_usb4_icc_release, icc);
	return ret ? ERR_PTR(ret) : icc;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_icc_get);

int qcom_x1e_usb4_icc_vote(struct x1e_usb4_icc *icc, bool active)
{
	bool old_mem;
	int ret = 0, rollback;

	if (IS_ERR_OR_NULL(icc))
		return -EINVAL;
	mutex_lock(&icc->lock);
	old_mem = icc->mem_active;
	if (old_mem != active) {
		ret = qcom_icc_a14_usb4_set_bw(icc->dev, icc->port, false,
					    icc->mem, active);
		if (ret)
			goto out;
		icc->mem_active = active;
	}
	if (icc->cfg_active != active) {
		ret = qcom_icc_a14_usb4_set_bw(icc->dev, icc->port, true,
					    icc->cfg, active);
		if (!ret) {
			icc->cfg_active = active;
		} else if (icc->mem_active != old_mem) {
			rollback = qcom_icc_a14_usb4_set_bw(icc->dev, icc->port, false,
						      icc->mem, old_mem);
			if (!rollback)
				icc->mem_active = old_mem;
			else
				ret = rollback;
		}
	}
out:
	mutex_unlock(&icc->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb4_icc_vote);

static int a14_usb_host_probe(struct platform_device *pdev)
{
	static const unsigned int host_gsis[] = { 339, 387, 389 };
	static const unsigned int pins[][6] = { { 52, 51, 54, 53, 55, 56 },
						{ 61, 15, 17 },
						{ 60, 11, 47 } };
	static const char *const multi_names[] = { "dp_hs_phy_1", "dm_hs_phy_1",
						   "dp_hs_phy_2", "dm_hs_phy_2",
						   "ss_phy_1",	  "ss_phy_2" };
	static const char *const single_names[] = { "dp_hs_phy_irq",
						    "dm_hs_phy_irq",
						    "ss_phy_irq" };
	static const char *const paths[] = { "\\_SB.USB3", "\\_SB.URS0.USB0",
					     "\\_SB.URS1.USB1" };
	const struct acpi_device_id *match = acpi_match_device(
		pdev->dev.driver->acpi_match_table, &pdev->dev);
	struct a14_usb_host_data *host;
	struct resource resources[8], *mmio;
	struct resource_entry *entry;
	struct platform_device *child;
	struct acpi_device *adev;
	acpi_handle handle;
	LIST_HEAD(list);
	unsigned int i, index, n = 1;
	int irq = -ENXIO, ret;

	if (!qcom_x1e_acpi_usb_enabled() || !match)
		return -ENODEV;
	ret = a14_usb_claim_host(pdev);
	if (ret)
		return ret;
	index = match->driver_data;
	if (index == 3)
		return 0; /* UCS0 is the namespace owner; UCSI uses PMIC GLINK. */
	mmio = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!mmio || mmio->start != 0xa400000 + index * 0x200000 ||
	    resource_size(mmio) < 0xfc100)
		return -EINVAL;
	if (ACPI_FAILURE(
		    acpi_get_handle(NULL, (acpi_string)paths[index], &handle)))
		return -ENODEV;
	adev = acpi_get_acpi_dev(handle);
	if (!adev)
		return -ENODEV;
	ret = acpi_dev_get_resources(adev, &list, NULL, NULL);
	if (ret < 0)
		goto put_adev;
	resource_list_for_each_entry(entry, &list) {
		struct irq_data *data;

		if (resource_type(entry->res) != IORESOURCE_IRQ)
			continue;
		data = irq_get_irq_data(entry->res->start);
		if (data && data->hwirq == host_gsis[index])
			irq = entry->res->start;
	}
	acpi_dev_free_resource_list(&list);
	if (irq < 0) {
		ret = irq;
		goto put_adev;
	}
	host = devm_kzalloc(&pdev->dev, sizeof(*host), GFP_KERNEL);
	if (!host) {
		ret = -ENOMEM;
		goto put_adev;
	}
	resources[0] = (struct resource)DEFINE_RES_MEM(mmio->start, 0xfc100);
	resources[n++] = (struct resource)DEFINE_RES_IRQ_NAMED(irq, "dwc_usb3");
	for (i = 0; i < (index ? 3 : 6); i++) {
		unsigned int type = i < (index ? 2 : 4) ? IRQ_TYPE_EDGE_BOTH :
							  IRQ_TYPE_LEVEL_HIGH;

		irq = qcom_pdc_acpi_alloc_irq(pins[index][i], type);
		if (irq < 0) {
			ret = irq;
			goto release;
		}
		host->wake_irqs[host->num_wake++] = irq;
		resources[n++] = (struct resource)DEFINE_RES_IRQ_NAMED(
			irq, index ? single_names[i] : multi_names[i]);
	}
	child = platform_device_alloc("dwc3-qcom", index);
	if (!child) {
		ret = -ENOMEM;
		goto release;
	}
	child->dev.parent = &pdev->dev;
	/* Preserve root-hub discovery and _CCA; DMA belongs to the container. */
	ACPI_COMPANION_SET(&child->dev, adev);
	ret = device_add_software_node(&child->dev, a14_usb_host_nodes[index]);
	if (ret)
		goto put_child;
	ret = platform_device_add_resources(child, resources, n);
	if (ret)
		goto put_child;
	ret = device_set_driver_override(&child->dev, A14_USB_PROBE_BARRIER);
	if (ret)
		goto put_child;
	ret = a14_usb_host_dma(child, ACPI_COMPANION(&pdev->dev), index);
	if (ret)
		goto put_child;
	ret = platform_device_add(child);
	if (ret)
		goto put_child;
	if (!device_link_add(&child->dev, &a14_usb_domains[index]->dev,
			     DL_FLAG_PM_RUNTIME | DL_FLAG_AUTOPROBE_CONSUMER)) {
		ret = -ENOMEM;
		goto unregister_child;
	}
	/* The direct runtime links keep PHY suppliers awake throughout probe,
	 * including the gap between phy_init() and phy_power_on(). Generic
	 * PHY references alone end at phy_init() and cannot cover that gap.
	 */
	for (i = 0; i < ARRAY_SIZE(a14_usb_phys); i++) {
		bool connected =
			index == 0 ? (i == 0 || i == 1 || i == 4 || i == 5) :
			index == 1 ? (i == 2 || i == 6) :
				     (i == 3 || i == 7);

		if (connected &&
		    !device_link_add(&child->dev, &a14_usb_phys[i]->dev,
				     DL_FLAG_PM_RUNTIME |
					     DL_FLAG_AUTOPROBE_CONSUMER)) {
			ret = -ENOMEM;
			goto unregister_child;
		}
	}
	ret = device_set_driver_override(&child->dev, "");
	if (ret)
		goto unregister_child;
	ret = device_attach(&child->dev);
	if (ret < 0)
		dev_dbg(&child->dev, "controller probe deferred: %d\n", ret);
	host->child = child;
	ret = devm_add_action_or_reset(&pdev->dev, a14_usb_host_release, host);
	acpi_put_acpi_dev(adev);
	return ret;
unregister_child:
	a14_usb_unregister(child);
	goto release;
put_child:
	mutex_lock(&iommu_probe_device_lock);
	iommu_fwspec_abort(&child->dev);
	mutex_unlock(&iommu_probe_device_lock);
	device_remove_software_node(&child->dev);
	platform_device_put(child);
release:
	a14_usb_host_release(host);
put_adev:
	acpi_put_acpi_dev(adev);
	return ret;
}

static const struct acpi_device_id a14_usb_host_ids[] = { { "QCOM0D08", 0 },
							  { "QCOM0C8B", 1 },
							  { "QCOM0C8C", 2 },
							  { "QCOM0CA4", 3 },
							  {} };

static struct platform_driver a14_usb_host_driver = {
	.probe = a14_usb_host_probe,
	.driver = { .name = "x1e-acpi-usb-host",
		    .acpi_match_table = a14_usb_host_ids,
		    .suppress_bind_attrs = true },
};

#define A14_USB4_RESOURCE_COUNT (ARRAY_SIZE(a14_usb4_mmio) + \
				 ARRAY_SIZE(a14_usb4_irq_names))

static int a14_usb4_collect_resources(struct acpi_device *adev,
				     unsigned int port, struct resource *res)
{
	struct resource_entry *entry;
	resource_size_t base;
	unsigned int i, irq = 0;
	LIST_HEAD(list);
	int ret;

	if (!adev || !res || port >= 2)
		return -EINVAL;
	base = 0x15600000 + port * 0x100000;
	for (i = 0; i < ARRAY_SIZE(a14_usb4_mmio); i++) {
		res[i].start = base + a14_usb4_mmio[i].offset;
		res[i].end = res[i].start + a14_usb4_mmio[i].size - 1;
		res[i].flags = IORESOURCE_MEM;
		res[i].name = a14_usb4_mmio[i].name;
	}

	ret = acpi_dev_get_resources(adev, &list, NULL, NULL);
	if (ret < 0)
		return ret;
	ret = -EINVAL;
	resource_list_for_each_entry(entry, &list) {
		const struct resource *r = entry->res;

		if (resource_type(r) != IORESOURCE_IRQ)
			continue;
		if (irq >= ARRAY_SIZE(a14_usb4_irq_names) || r->start != r->end)
			goto out;
		i = ARRAY_SIZE(a14_usb4_mmio) + irq;
		res[i].start = r->start;
		res[i].end = r->end;
		res[i].flags = r->flags;
		res[i].name = a14_usb4_irq_names[irq++];
	}
	if (irq != ARRAY_SIZE(a14_usb4_irq_names))
		goto out;
	ret = a14_usb4_validate_resources(res, A14_USB4_RESOURCE_COUNT, port);
	if (!ret)
		ret = a14_usb4_validate_acpi(adev, res, A14_USB4_RESOURCE_COUNT, port);
out:
	acpi_dev_free_resource_list(&list);
	return ret;
}

struct a14_usb4_fabric {
	struct platform_device *ports[2];
};

static void a14_usb4_fabric_release(void *data)
{
	struct a14_usb4_fabric *fabric = data;
	int i;

	for (i = ARRAY_SIZE(fabric->ports) - 1; i >= 0; i--)
		if (fabric->ports[i])
			platform_device_unregister(fabric->ports[i]);
}

static int a14_usb4_fabric_probe(struct platform_device *pdev)
{
	static const char * const names[] = { "PRT0", "PRT1" };
	struct resource (*res)[A14_USB4_RESOURCE_COUNT];
	struct device *dev = &pdev->dev;
	struct a14_usb4_fabric *fabric;
	struct acpi_device *adev;
	acpi_handle owner, child;
	u64 adr;
	unsigned int port;
	int ret;

	if (!a14_usb4_requested || !qcom_x1e_acpi_usb_enabled() ||
	    ACPI_FAILURE(acpi_get_handle(NULL, "\\_SB.UBF0", &owner)) ||
	    owner != ACPI_HANDLE(dev))
		return -ENODEV;
	if (!READ_ONCE(a14_usb_ready))
		return -EPROBE_DEFER;

	/* Do not activate unqualified resource-provider configurations. */
	if (!a14_usb4_tcsr || !a14_usb4_pins_ready ||
	    !a14_usb4_domains[0] || !a14_usb4_domains[1])
		return -ENODEV;

	res = devm_kcalloc(dev, ARRAY_SIZE(names), sizeof(*res), GFP_KERNEL);
	if (!res)
		return -ENOMEM;

	/* Validate both ports before publishing either child. */
	for (port = 0; port < ARRAY_SIZE(names); port++) {
		if (!a14_usb_phys[6 + port] ||
		    !device_is_bound(&a14_usb_phys[6 + port]->dev) ||
		    !device_property_read_bool(&a14_usb_phys[6 + port]->dev,
					       "qcom,a14-usb4-phy"))
			return -EPROBE_DEFER;
		ret = a14_usb4_sources_ready(port);
		if (ret)
			return dev_err_probe(dev, ret, "USB4 port %u clock graph\n", port);
		if (ACPI_FAILURE(acpi_get_handle(owner,
					       (acpi_string)names[port], &child)) ||
		    ACPI_FAILURE(acpi_evaluate_integer(child, "_ADR", NULL, &adr)) ||
		    adr != port)
			return -ENODEV;
		adev = acpi_get_acpi_dev(child);
		if (!adev)
			return -ENODEV;
		ret = a14_usb4_collect_resources(adev, port, res[port]);
		acpi_put_acpi_dev(adev);
		if (ret)
			return dev_err_probe(dev, ret, "USB4 port %u resources\n", port);
	}

	fabric = devm_kzalloc(dev, sizeof(*fabric), GFP_KERNEL);
	if (!fabric)
		return -ENOMEM;
	for (port = 0; port < ARRAY_SIZE(names); port++) {
		struct platform_device *router;

		router = qcom_x1e_usb4_register_router(pdev, port, res[port],
						      A14_USB4_RESOURCE_COUNT);
		if (IS_ERR(router)) {
			ret = PTR_ERR(router);
			a14_usb4_fabric_release(fabric);
			return ret;
		}
		fabric->ports[port] = router;
	}
	return devm_add_action_or_reset(dev, a14_usb4_fabric_release, fabric);
}

static const struct acpi_device_id a14_usb4_fabric_ids[] = {
	{ "QCOM0C6D", 0 },
	{}
};

static struct platform_driver a14_usb4_fabric_driver = {
	.probe = a14_usb4_fabric_probe,
	.driver = {
		.name = "x1e-acpi-usb4-fabric",
		.acpi_match_table = a14_usb4_fabric_ids,
		.suppress_bind_attrs = true,
	},
};

static int __init a14_usb_init(void)
{
	struct platform_device *board;
	int ret;

	if (!qcom_x1e_acpi_usb_enabled())
		return 0;
	if (a14_usb4_requested)
		a14_usb4_enable_graph();
	ret = software_node_register_node_group(a14_usb_graph);
	if (ret)
		return ret;
	a14_usb_graph_ready = true;
	gpiod_add_lookup_table(&a14_usb_orientation);
	ret = platform_driver_register(&a14_usb_domain_driver);
	if (ret)
		return ret;
	ret = platform_driver_register(&a14_usb_board_driver);
	if (ret)
		return ret;
	/* Bind before generic PNP0D15 xHCI can claim the multiport wrapper. */
	ret = platform_driver_register(&a14_usb_host_driver);
	if (ret)
		return ret;
	if (a14_usb4_requested) {
		ret = platform_driver_register(&a14_usb4_fabric_driver);
		if (ret)
			return ret;
	}
	board = platform_device_register_simple("x1e-acpi-usb",
						PLATFORM_DEVID_NONE, NULL, 0);
	return PTR_ERR_OR_ZERO(board);
}
subsys_initcall(a14_usb_init);
