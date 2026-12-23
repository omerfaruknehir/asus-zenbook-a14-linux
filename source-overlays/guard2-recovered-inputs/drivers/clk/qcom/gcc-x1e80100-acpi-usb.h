/* SPDX-License-Identifier: GPL-2.0-only */
/* Native X1E USB subset. Included after the real SoC descriptors. */
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/pm_domain.h>
#include <linux/soc/qcom/x1e-usb.h>

#include "gcc-x1e80100-usb4-mux.h"
#include "gcc-x1e80100-usb4-output.h"

#include <linux/soc/qcom/a14-qup.h>
#if IS_BUILTIN(CONFIG_CLK_X1E80100_GCC)
/* Opt-in until the APSS inherited wrapper votes are independently qualified. */
static bool a14_qup_trial = true;
static bool a14_qup0_wrapper_trial = true;
static unsigned int a14_qup0_adopted;
static int __init a14_qup0_wrapper_setup(char *arg)
{
 return !kstrtobool(arg, &a14_qup0_wrapper_trial);
}
__setup("a14.qup0_wrapper_ownership=", a14_qup0_wrapper_setup);
static int __init a14_qup_trial_setup(char *arg)
{
 return !kstrtobool(arg, &a14_qup_trial);
}
__setup("a14.qup_ownership=", a14_qup_trial_setup);
bool a14_qup_trial_enabled(void)
{
 return a14_qup_trial && dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") && dmi_match(DMI_BOARD_NAME, "UX3407RA");
}
static const struct { const struct clk_branch *branch; const char *name; bool wrapper; } a14_qup_gates[] = {
	{ &gcc_qupv3_wrap0_core_2x_clk, "a14_qup0_core_2x", true },
	{ &gcc_qupv3_wrap0_core_clk, "a14_qup0_core", true },
	{ &gcc_qupv3_wrap0_s0_clk, "a14_qup0_se0", false },
	{ &gcc_qupv3_wrap0_s1_clk, "a14_qup0_se1", false },
	{ &gcc_qupv3_wrap0_s3_clk, "a14_qup0_se3", false },
	{ &gcc_qupv3_wrap0_s4_clk, "a14_qup0_se4", false },
	{ &gcc_qupv3_wrap0_s5_clk, "a14_qup0_se5", false },
	{ &gcc_qupv3_wrap0_s7_clk, "a14_qup0_se7", false },
	{ &gcc_qupv3_wrap_0_m_ahb_clk, "a14_qup0_m_ahb", true },
	{ &gcc_qupv3_wrap_0_s_ahb_clk, "a14_qup0_s_ahb", true },
};
struct a14_qup_gate {
 struct clk_branch branch;
 bool inherited, wrapper, adopted;
};
static DEFINE_MUTEX(a14_qup_registry_lock);
static struct a14_qup_gate *a14_qup_registered[ARRAY_SIZE(a14_qup_gates)];
static bool a14_qup_gate_may_disable(bool inherited, bool wrapper, bool adopted)
{
 return !inherited || (!wrapper && adopted);
}
/* APSS vote-bank bits and branch halt state are different observations.
 * An unowned engine on this wrapper must prevent local vote withdrawal.
 */
static bool a14_qup0_wrapper_ready(unsigned int adopted, unsigned int votes,
                                   unsigned int halted)
{
 return adopted == (BIT(10) | BIT(11) | BIT(13) | BIT(14) | BIT(15) | BIT(17)) &&
        !(votes & GENMASK(17, 10)) && halted == GENMASK(7, 0);
}
static bool a14_qup0_wrapper_quiescent(struct a14_qup_gate *gate)
{
 static const struct clk_branch * const engines[] = {
  &gcc_qupv3_wrap0_s0_clk, &gcc_qupv3_wrap0_s1_clk,
  &gcc_qupv3_wrap0_s2_clk, &gcc_qupv3_wrap0_s3_clk,
  &gcc_qupv3_wrap0_s4_clk, &gcc_qupv3_wrap0_s5_clk,
  &gcc_qupv3_wrap0_s6_clk, &gcc_qupv3_wrap0_s7_clk,
 };
 struct regmap *map = gate->branch.clkr.regmap;
 unsigned int i, val, votes, halted = 0;
 if (!a14_qup0_wrapper_trial || !gate->wrapper || !gate->inherited ||
     gate->branch.clkr.enable_reg != 0x52020 ||
     !(gate->branch.clkr.enable_mask & GENMASK(9, 6)))
  return false;
 if (regmap_read(map, 0x52020, &votes)) return false;
 for (i = 0; i < ARRAY_SIZE(engines); i++) {
  if (regmap_read(map, engines[i]->halt_reg, &val)) return false;
  if (val & CBCR_CLK_OFF) halted |= BIT(i);
 }
 if (!a14_qup0_wrapper_ready(READ_ONCE(a14_qup0_adopted), votes, halted)) {
  pr_info_ratelimited("A14 QUP0 wrapper handoff retained: adopted=%#x engine_votes=%#x halted=%#x\n",
                      READ_ONCE(a14_qup0_adopted), (unsigned int)(votes & GENMASK(17, 10)), halted);
  return false;
 }
 return true;
}
static int a14_qup_gate_enable(struct clk_hw *hw)
{
 return clk_branch2_ops.enable(hw);
}
static void a14_qup_gate_disable(struct clk_hw *hw)
{
 struct clk_branch *branch = container_of(to_clk_regmap(hw), struct clk_branch, clkr);
 struct a14_qup_gate *gate = container_of(branch, struct a14_qup_gate, branch);
 bool handoff = a14_qup0_wrapper_quiescent(gate);
 unsigned int val;
 if (a14_qup_gate_may_disable(gate->inherited, gate->wrapper, READ_ONCE(gate->adopted)) || handoff) {
  clk_branch2_ops.disable(hw);
  if (handoff && !regmap_read(branch->clkr.regmap, branch->clkr.enable_reg, &val) &&
      !(val & branch->clkr.enable_mask))
   pr_info_ratelimited("A14 QUP0 wrapper APSS vote released: %s\n", clk_hw_get_name(hw));
 }

}
static int a14_qup_gate_is_enabled(struct clk_hw *hw)
{
 return clk_branch2_ops.is_enabled(hw);
}
static const struct clk_ops a14_qup_gate_ops = {
 .enable = a14_qup_gate_enable,
 .disable = a14_qup_gate_disable,
 .is_enabled = a14_qup_gate_is_enabled,
};
static void a14_qup_unregister_gate(void *data)
{
 struct a14_qup_gate *gate = data;
 unsigned int i;
 mutex_lock(&a14_qup_registry_lock);
 for (i = 0; i < ARRAY_SIZE(a14_qup_registered); i++)
  if (a14_qup_registered[i] == gate) {
  if (!gate->wrapper)
   WRITE_ONCE(a14_qup0_adopted, READ_ONCE(a14_qup0_adopted) & ~gate->branch.clkr.enable_mask);
  a14_qup_registered[i] = NULL;
 }
 mutex_unlock(&a14_qup_registry_lock);
}
bool a14_qup_engine_adopt(struct clk *clk)
{
 unsigned int i;
 struct clk_hw *hw = __clk_get_hw(clk);
 mutex_lock(&a14_qup_registry_lock);
 for (i = 0; i < ARRAY_SIZE(a14_qup_registered); i++) {
  struct a14_qup_gate *gate = a14_qup_registered[i];
  if (gate && !gate->wrapper && &gate->branch.clkr.hw == hw) {
   WRITE_ONCE(gate->adopted, true);
   WRITE_ONCE(a14_qup0_adopted, READ_ONCE(a14_qup0_adopted) | gate->branch.clkr.enable_mask);
   break;
  }
 }
 mutex_unlock(&a14_qup_registry_lock);
 return i < ARRAY_SIZE(a14_qup_registered);
}
void a14_qup_engine_retire(struct clk *clk)
{
 unsigned int i;
 struct clk_hw *hw = __clk_get_hw(clk);
 mutex_lock(&a14_qup_registry_lock);
 for (i = 0; i < ARRAY_SIZE(a14_qup_registered); i++) {
  struct a14_qup_gate *gate = a14_qup_registered[i];
  if (gate && !gate->wrapper && &gate->branch.clkr.hw == hw) {
   WRITE_ONCE(a14_qup0_adopted, READ_ONCE(a14_qup0_adopted) & ~gate->branch.clkr.enable_mask);
   WRITE_ONCE(gate->adopted, false);
   break;
  }
 }
 mutex_unlock(&a14_qup_registry_lock);
}
static int a14_qup_register_gates(struct device *dev, struct regmap *map)
{
 unsigned int i;
 int ret;
 if (!a14_qup_trial_enabled()) return 0;
 for (i = 0; i < ARRAY_SIZE(a14_qup_gates); i++) {
  const typeof(*a14_qup_gates) *desc = &a14_qup_gates[i];
  struct a14_qup_gate *owner;
  struct clk_branch *gate;
  struct clk_init_data *init;
  unsigned int boot;
  owner = devm_kzalloc(dev, sizeof(*owner), GFP_KERNEL);
  if (!owner) return -ENOMEM;
  owner->branch = *desc->branch;
  owner->wrapper = desc->wrapper;
  gate = &owner->branch;
  init = devm_kmemdup(dev, gate->clkr.hw.init, sizeof(*init), GFP_KERNEL);
  if (!init) return -ENOMEM;
  init->name = desc->name;
  init->num_parents = 0;
  init->parent_hws = NULL;
  init->parent_names = NULL;
  init->parent_data = NULL;
  init->flags = CLK_IGNORE_UNUSED;
  init->ops = &a14_qup_gate_ops;
  gate->clkr.hw.init = init;
  ret = regmap_read(map, gate->clkr.enable_reg, &boot);
  if (ret) return ret;
  owner->inherited = !!(boot & gate->clkr.enable_mask);
  ret = devm_clk_register_regmap(dev, &gate->clkr);
  if (ret) return ret;
  ret = devm_clk_hw_register_clkdev_full(dev, &gate->clkr.hw, desc->name, NULL);
  if (ret) return ret;
  /* Inherited votes are protected in disable(), including probe unwind. */
  mutex_lock(&a14_qup_registry_lock);
  if (a14_qup_registered[i]) {
   mutex_unlock(&a14_qup_registry_lock);
   return -EBUSY;
  }
  a14_qup_registered[i] = owner;
  mutex_unlock(&a14_qup_registry_lock);
  ret = devm_add_action_or_reset(dev, a14_qup_unregister_gate, owner);
  if (ret) return ret;
 }
 dev_info(dev, "native QUP0: six I2C engine leases, inherited wrapper votes held\n");
 return 0;
}
#else
static int a14_qup_register_gates(struct device *dev, struct regmap *map) { return 0; }
#endif


/* The native firmware can leave the shared master RCG on XO before
 * the router takes ownership. Retain that exact restorable idle state.
 */
static const struct freq_tbl x1e_native_usb4_master_rates[] = {
	F(19200000, P_BI_TCXO, 1, 0, 0),
	F(175000000, P_GCC_GPLL8_OUT_MAIN, 4, 0, 0),
	F(350000000, P_GCC_GPLL8_OUT_MAIN, 2, 0, 0),
	{ }
};

struct x1e_usb_clock_template {
	const void *object;
	size_t size;
	size_t regmap_offset;
};
#define X1E_USB_CLOCK(_clock) \
	{ &_clock, sizeof(_clock), offsetof(typeof(_clock), clkr) }
static const struct x1e_usb_clock_template x1e_usb_clock_templates[] = {
	X1E_USB_CLOCK(gcc_usb30_mp_master_clk_src),
	X1E_USB_CLOCK(gcc_usb30_mp_mock_utmi_clk_src),
	X1E_USB_CLOCK(gcc_usb30_prim_master_clk_src),
	X1E_USB_CLOCK(gcc_usb30_prim_mock_utmi_clk_src),
	X1E_USB_CLOCK(gcc_usb30_sec_master_clk_src),
	X1E_USB_CLOCK(gcc_usb30_sec_mock_utmi_clk_src),
	X1E_USB_CLOCK(gcc_usb3_mp_phy_aux_clk_src),
	X1E_USB_CLOCK(gcc_usb3_prim_phy_aux_clk_src),
	X1E_USB_CLOCK(gcc_usb3_sec_phy_aux_clk_src),
	X1E_USB_CLOCK(gcc_usb30_mp_mock_utmi_postdiv_clk_src),
	X1E_USB_CLOCK(gcc_usb30_prim_mock_utmi_postdiv_clk_src),
	X1E_USB_CLOCK(gcc_usb30_sec_mock_utmi_postdiv_clk_src),
	X1E_USB_CLOCK(gcc_aggre_noc_usb_north_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_noc_usb_south_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_usb3_mp_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_usb3_prim_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_usb3_sec_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_usb_noc_axi_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb3_mp_axi_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb3_prim_axi_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb3_sec_axi_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb_anoc_ahb_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb_anoc_north_ahb_clk),
	X1E_USB_CLOCK(gcc_cfg_noc_usb_anoc_south_ahb_clk),
	X1E_USB_CLOCK(gcc_sys_noc_usb_axi_clk),
	X1E_USB_CLOCK(gcc_usb30_mp_master_clk),
	X1E_USB_CLOCK(gcc_usb30_mp_mock_utmi_clk),
	X1E_USB_CLOCK(gcc_usb30_mp_sleep_clk),
	X1E_USB_CLOCK(gcc_usb30_prim_master_clk),
	X1E_USB_CLOCK(gcc_usb30_prim_mock_utmi_clk),
	X1E_USB_CLOCK(gcc_usb30_prim_sleep_clk),
	X1E_USB_CLOCK(gcc_usb30_sec_master_clk),
	X1E_USB_CLOCK(gcc_usb30_sec_mock_utmi_clk),
	X1E_USB_CLOCK(gcc_usb30_sec_sleep_clk),
	X1E_USB_CLOCK(gcc_usb3_mp_phy_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_mp_phy_com_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_mp_phy_pipe_0_clk),
	X1E_USB_CLOCK(gcc_usb3_mp_phy_pipe_1_clk),
	X1E_USB_CLOCK(gcc_usb3_prim_phy_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_prim_phy_com_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_prim_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb34_prim_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb3_prim_phy_pipe_clk),
	X1E_USB_CLOCK(gcc_usb3_sec_phy_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_sec_phy_com_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_sec_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb34_sec_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb3_sec_phy_pipe_clk),
	/* Dedicated SS2/HDMI PHY: registered only in opt-in mode. */
	X1E_USB_CLOCK(gcc_usb3_tert_phy_aux_clk_src),
	X1E_USB_CLOCK(gcc_usb3_tert_phy_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_tert_phy_com_aux_clk),
	X1E_USB_CLOCK(gcc_usb3_tert_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb34_tert_phy_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb3_tert_phy_pipe_clk),
	/* USB4 router and PCIe tunnel resources. */
	X1E_USB_CLOCK(gcc_gpll7),
	X1E_USB_CLOCK(gcc_gpll8),
	X1E_USB_CLOCK(gcc_usb4_0_phy_dp0_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_dp1_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_p2rr2p_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_pcie_pipe_mux_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_rx0_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_rx1_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_sys_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_dp0_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_dp1_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_p2rr2p_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_pcie_pipe_mux_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_rx0_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_rx1_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_sys_clk_src),
	X1E_USB_CLOCK(gcc_pcie_0_aux_clk_src),
	X1E_USB_CLOCK(gcc_pcie_1_aux_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_master_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_phy_pcie_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_sb_if_clk_src),
	X1E_USB_CLOCK(gcc_usb4_0_tmu_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_master_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_phy_pcie_pipe_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_sb_if_clk_src),
	X1E_USB_CLOCK(gcc_usb4_1_tmu_clk_src),
	X1E_USB_CLOCK(gcc_aggre_usb4_0_axi_clk),
	X1E_USB_CLOCK(gcc_aggre_usb4_1_axi_clk),
	X1E_USB_CLOCK(gcc_cnoc_pcie_tunnel_clk),
	X1E_USB_CLOCK(gcc_pcie_0_aux_clk),
	X1E_USB_CLOCK(gcc_pcie_0_cfg_ahb_clk),
	X1E_USB_CLOCK(gcc_pcie_0_mstr_axi_clk),
	X1E_USB_CLOCK(gcc_pcie_0_pipe_clk),
	X1E_USB_CLOCK(gcc_pcie_0_slv_axi_clk),
	X1E_USB_CLOCK(gcc_pcie_0_slv_q2a_axi_clk),
	X1E_USB_CLOCK(gcc_pcie_1_aux_clk),
	X1E_USB_CLOCK(gcc_pcie_1_cfg_ahb_clk),
	X1E_USB_CLOCK(gcc_pcie_1_mstr_axi_clk),
	X1E_USB_CLOCK(gcc_pcie_1_pipe_clk),
	X1E_USB_CLOCK(gcc_pcie_1_slv_axi_clk),
	X1E_USB_CLOCK(gcc_pcie_1_slv_q2a_axi_clk),
	X1E_USB_CLOCK(gcc_usb4_0_cfg_ahb_clk),
	X1E_USB_CLOCK(gcc_usb4_0_dp0_clk),
	X1E_USB_CLOCK(gcc_usb4_0_dp1_clk),
	X1E_USB_CLOCK(gcc_usb4_0_master_clk),
	X1E_USB_CLOCK(gcc_usb4_0_phy_p2rr2p_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_0_phy_pcie_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_0_phy_rx0_clk),
	X1E_USB_CLOCK(gcc_usb4_0_phy_rx1_clk),
	X1E_USB_CLOCK(gcc_usb4_0_phy_usb_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_0_sb_if_clk),
	X1E_USB_CLOCK(gcc_usb4_0_sys_clk),
	X1E_USB_CLOCK(gcc_usb4_0_tmu_clk),
	X1E_USB_CLOCK(gcc_usb4_1_cfg_ahb_clk),
	X1E_USB_CLOCK(gcc_usb4_1_dp0_clk),
	X1E_USB_CLOCK(gcc_usb4_1_dp1_clk),
	X1E_USB_CLOCK(gcc_usb4_1_master_clk),
	X1E_USB_CLOCK(gcc_usb4_1_phy_p2rr2p_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_1_phy_pcie_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_1_phy_rx0_clk),
	X1E_USB_CLOCK(gcc_usb4_1_phy_rx1_clk),
	X1E_USB_CLOCK(gcc_usb4_1_phy_usb_pipe_clk),
	X1E_USB_CLOCK(gcc_usb4_1_sb_if_clk),
	X1E_USB_CLOCK(gcc_usb4_1_sys_clk),
	X1E_USB_CLOCK(gcc_usb4_1_tmu_clk),
};
#undef X1E_USB_CLOCK

#define X1E_USB4_CLOCKS 65
static bool x1e_usb_clock_selected(struct device *dev, unsigned int i)
{
	unsigned int usb4 = ARRAY_SIZE(x1e_usb_clock_templates) - X1E_USB4_CLOCKS;

	if (i >= usb4)
		return device_property_read_bool(dev, "qcom,a14-usb4-resources");
	return i < usb4 - 6 || qcom_x1e_acpi_hdmi_enabled();
}

static const struct {
	u32 start, end;
} x1e_usb_gcc_ranges[] = {
	{ 0x12000, 0x12008 }, { 0x1200c, 0x12014 }, { 0x17000, 0x17014 },
	{ 0x17018, 0x1701c }, { 0x17024, 0x1704c }, { 0x17158, 0x17178 },
	{ 0x17284, 0x17294 }, { 0x17298, 0x1729c }, { 0x172a0, 0x172c0 },
	{ 0x173cc, 0x173d4 }, { 0x19000, 0x19008 }, { 0x1900c, 0x1901c },
	{ 0x2a000, 0x2a004 }, { 0x2a010, 0x2a014 }, { 0x2a024, 0x2a034 },
	{ 0x2d014, 0x2d018 }, { 0x2d024, 0x2d030 }, { 0x2d034, 0x2d038 },
	{ 0x2d174, 0x2d178 }, { 0x2d17c, 0x2d180 }, { 0x39000, 0x39014 },
	{ 0x39018, 0x3901c }, { 0x39024, 0x39094 }, { 0x50000, 0x50004 },
	{ 0x50010, 0x50014 }, { 0x50024, 0x50034 }, { 0x52018, 0x5201c },
	{ 0x52028, 0x5202c }, { 0x54000, 0x54008 }, { 0x5400c, 0x5401c },
	{ 0x7d01c, 0x7d020 }, /* USB QTB clock vote must outlive DWC3. */
	{ 0xa1000, 0xa1014 }, { 0xa1018, 0xa101c }, { 0xa1024, 0xa1094 },
	{ 0xa2060, 0xa2094 }, { 0xa3020, 0xa3028 },
};

static const struct {
	u32 start, end;
} x1e_usb4_gcc_ranges[] = {
	{ 0x7000, 0x7020 },
	{ 0x8000, 0x8020 },
	{ 0x2b000, 0x2b00c },
	{ 0x2b018, 0x2b01c },
	{ 0x2b024, 0x2b038 },
	{ 0x2b044, 0x2b04c },
	{ 0x2b054, 0x2b058 },
	{ 0x2b060, 0x2b064 },
	{ 0x2b06c, 0x2b084 },
	{ 0x2b088, 0x2b0a0 },
	{ 0x2b0a4, 0x2b0b4 },
	{ 0x2b0bc, 0x2b0c4 },
	{ 0x2b0d4, 0x2b0dc },
	{ 0x2b0e4, 0x2b0fc },
	{ 0x2b104, 0x2b10c },
	{ 0x2b114, 0x2b11c },
	{ 0x2c000, 0x2c00c },
	{ 0x2c018, 0x2c020 },
	{ 0x2c028, 0x2c02c },
	{ 0x2c034, 0x2c03c },
	{ 0x2c044, 0x2c048 },
	{ 0x2c180, 0x2c194 },
	{ 0x52010, 0x52014 },
	{ 0x52020, 0x52024 },
	{ 0x52030, 0x52034 },
	{ X1E_MEASURE_DIV, X1E_MEASURE_XO + 4 },
	{ X1E_MEASURE_MUX, X1E_MEASURE_MUX + 4 },
	{ X1E_MEASURE_CTL, X1E_MEASURE_CTL + 4 },
	{ 0x9f000, 0x9f00c },
	{ 0x9f018, 0x9f01c },
	{ 0x9f024, 0x9f038 },
	{ 0x9f044, 0x9f04c },
	{ 0x9f054, 0x9f058 },
	{ 0x9f060, 0x9f064 },
	{ 0x9f06c, 0x9f084 },
	{ 0x9f088, 0x9f0a0 },
	{ 0x9f0a4, 0x9f0b4 },
	{ 0x9f0bc, 0x9f0c4 },
	{ 0x9f0d4, 0x9f0dc },
	{ 0x9f0e4, 0x9f0fc },
	{ 0x9f104, 0x9f10c },
	{ 0x9f114, 0x9f11c },
	{ 0xa0000, 0xa000c },
	{ 0xa0018, 0xa0020 },
	{ 0xa0028, 0xa002c },
	{ 0xa0034, 0xa003c },
	{ 0xa0044, 0xa0048 },
	{ 0xa0180, 0xa0194 },
	{ 0xa02b4, 0xa02b8 },
	{ 0xad0f8, 0xad0fc },
	{ 0xae0f8, 0xae0fc },
};

static struct gdsc *const x1e_usb4_gdsc_templates[] = {
	&gcc_usb4_0_gdsc,
	&gcc_usb4_1_gdsc,
	&gcc_pcie_0_tunnel_gdsc,
	&gcc_pcie_1_tunnel_gdsc,
};

static struct gdsc *const x1e_usb_gdsc_templates[] = {
	&gcc_usb30_mp_gdsc,	   &gcc_usb30_prim_gdsc,
	&gcc_usb30_sec_gdsc,	   &gcc_usb3_mp_ss0_phy_gdsc,
	&gcc_usb3_mp_ss1_phy_gdsc, &gcc_usb_0_phy_gdsc,
	&gcc_usb_1_phy_gdsc,
	&gcc_usb_2_phy_gdsc,
};

static bool x1e_usb_gcc_writeable(struct device *dev, unsigned int reg)
{
	unsigned int i;

	if (a14_qup_trial_enabled() && reg == 0x52020)
		return true;

	/* These firmware dividers have read-only CCF operations. */
	if (reg == gcc_usb30_mp_mock_utmi_postdiv_clk_src.reg ||
	    reg == gcc_usb30_prim_mock_utmi_postdiv_clk_src.reg ||
	    reg == gcc_usb30_sec_mock_utmi_postdiv_clk_src.reg)
		return false;

	for (i = 0; i < ARRAY_SIZE(x1e_usb_gcc_ranges) -
			(qcom_x1e_acpi_hdmi_enabled() ? 0 : 2); i++)
		if (reg >= x1e_usb_gcc_ranges[i].start &&
		    reg < x1e_usb_gcc_ranges[i].end)
			return true;
	if (device_property_read_bool(dev, "qcom,a14-usb4-resources"))
		for (i = 0; i < ARRAY_SIZE(x1e_usb4_gcc_ranges); i++)
			if (reg >= x1e_usb4_gcc_ranges[i].start && reg < x1e_usb4_gcc_ranges[i].end)
				return true;
	return false;
}

static const struct regmap_config x1e_usb_gcc_config = {
	.reg_bits = 32,
	.reg_stride = 4,
	.val_bits = 32,
	.max_register = 0x1ffffc,
	.fast_io = true,
	.writeable_reg = x1e_usb_gcc_writeable,
};

struct x1e_usb_clock {
	const struct clk_regmap *original;
	struct clk_regmap *clock;
	struct clk_init_data *init;
};

static const struct clk_hw *
x1e_usb_parent_hw(const struct clk_hw *old, const struct x1e_usb_clock *clocks,
		  struct clk_hw *pll, struct clk_hw *even)
{
	unsigned int i;

	if (old == &gcc_gpll0.clkr.hw)
		return pll;
	if (old == &gcc_gpll0_out_even.clkr.hw)
		return even;
	for (i = 0; i < ARRAY_SIZE(x1e_usb_clock_templates); i++)
		if (clocks[i].original && old == &clocks[i].original->hw)
			return &clocks[i].clock->hw;
	return NULL;
}

static int x1e_usb_external_parent(struct clk_parent_data *parent,
				   struct clk_hw *xo)
{
	switch (parent->index) {
	case DT_BI_TCXO:
		*parent = (struct clk_parent_data){ .hw = xo };
		return 0;
	case DT_SLEEP_CLK:
		*parent = (struct clk_parent_data){ .name = "a14_usb_sleep" };
		return 0;
	case DT_USB3_PHY_0_WRAPPER_GCC_USB30_PIPE:
		*parent = (struct clk_parent_data){
			.name = "x1e-qmp-combo.0::pipe_clk",
		};
		return 0;
	case DT_USB3_PHY_1_WRAPPER_GCC_USB30_PIPE:
		*parent = (struct clk_parent_data){
			.name = "x1e-qmp-combo.1::pipe_clk",
		};
		return 0;
	case DT_USB3_PHY_2_WRAPPER_GCC_USB30_PIPE:
		if (!qcom_x1e_acpi_hdmi_enabled())
			return -EINVAL;
		*parent = (struct clk_parent_data){
			.name = "x1e-qmp-combo.2::pipe_clk",
		};
		return 0;
	case DT_GCC_USB4_0_PHY_DP0_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_0_phy_dp0_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_0_PHY_DP1_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_0_phy_dp1_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_0_PHY_PCIE_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_0_phy_pcie_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_0_PHY_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_0_phy_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_0_PHY_SYS_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_0_phy_sys_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_1_PHY_DP0_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_1_phy_dp0_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_1_PHY_DP1_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_1_phy_dp1_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_1_PHY_PCIE_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_1_phy_pcie_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_1_PHY_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_1_phy_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_1_PHY_SYS_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_1_phy_sys_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_2_PHY_DP0_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_2_phy_dp0_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_2_PHY_DP1_GMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_2_phy_dp1_gmux_clk_src" };
		return 0;
	case DT_GCC_USB4_2_PHY_PCIE_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_2_phy_pcie_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_2_PHY_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_2_phy_pipegmux_clk_src" };
		return 0;
	case DT_GCC_USB4_2_PHY_SYS_PIPEGMUX_CLK_SRC:
		*parent = (struct clk_parent_data){ .name = "gcc_usb4_2_phy_sys_pipegmux_clk_src" };
		return 0;
	case DT_QUSB4PHY_0_GCC_USB4_RX0_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_0_gcc_usb4_rx0_clk" };
		return 0;
	case DT_QUSB4PHY_0_GCC_USB4_RX1_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_0_gcc_usb4_rx1_clk" };
		return 0;
	case DT_QUSB4PHY_1_GCC_USB4_RX0_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_1_gcc_usb4_rx0_clk" };
		return 0;
	case DT_QUSB4PHY_1_GCC_USB4_RX1_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_1_gcc_usb4_rx1_clk" };
		return 0;
	case DT_QUSB4PHY_2_GCC_USB4_RX0_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_2_gcc_usb4_rx0_clk" };
		return 0;
	case DT_QUSB4PHY_2_GCC_USB4_RX1_CLK:
		*parent = (struct clk_parent_data){ .name = "qusb4phy_2_gcc_usb4_rx1_clk" };
		return 0;
	case DT_USB4_0_PHY_GCC_USB4_PCIE_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_0_phy_gcc_usb4_pcie_pipe_clk" };
		return 0;
	case DT_USB4_0_PHY_GCC_USB4RTR_MAX_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_0_phy_gcc_usb4rtr_max_pipe_clk" };
		return 0;
	case DT_USB4_1_PHY_GCC_USB4_PCIE_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_1_phy_gcc_usb4_pcie_pipe_clk" };
		return 0;
	case DT_USB4_1_PHY_GCC_USB4RTR_MAX_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_1_phy_gcc_usb4rtr_max_pipe_clk" };
		return 0;
	case DT_USB4_2_PHY_GCC_USB4_PCIE_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_2_phy_gcc_usb4_pcie_pipe_clk" };
		return 0;
	case DT_USB4_2_PHY_GCC_USB4RTR_MAX_PIPE_CLK:
		*parent = (struct clk_parent_data){ .name = "usb4_2_phy_gcc_usb4rtr_max_pipe_clk" };
		return 0;
	default:
		return -EINVAL;
	}
}

static void x1e_usb_remove_domain(void *data)
{
	struct generic_pm_domain *domain = data;

	WARN_ON(pm_genpd_remove(domain));
}

static int x1e_usb_gcc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct x1e_usb_gcc *provider;
	struct qcom_reset_controller *reset;
	struct x1e_usb_clock *clocks;
	struct clk_hw *xo, *pll, *even, *sleep;
	struct clk *cxo;
	struct regmap *regmap;
	void __iomem *base;
	u32 mode, l, alpha, user;
	u64 rate;
	unsigned int i, j;
	int ret;

	cxo = devm_clk_get(dev, "bi_tcxo");
	if (IS_ERR(cxo))
		return dev_err_probe(dev, PTR_ERR(cxo) == -ENOENT ?
					 -EPROBE_DEFER : PTR_ERR(cxo),
				     "USB input clock bi_tcxo\n");
	if (clk_get_rate(cxo) != 38400000)
		return dev_err_probe(dev, -EINVAL, "unexpected X1E CXO rate\n");

	/* The display and GPU own other GCC pages. Claim only this subset. */
	for (i = 0; i < ARRAY_SIZE(x1e_usb_gcc_ranges) -
			(qcom_x1e_acpi_hdmi_enabled() ? 0 : 2); i++)
		if (!devm_request_mem_region(
			    dev, 0x100000 + x1e_usb_gcc_ranges[i].start,
			    x1e_usb_gcc_ranges[i].end -
				    x1e_usb_gcc_ranges[i].start,
			    dev_name(dev)))
			return dev_err_probe(dev, -EBUSY,
					     "USB GCC region %#x-%#x is busy\n",
					     0x100000 + x1e_usb_gcc_ranges[i].start,
					     0x100000 + x1e_usb_gcc_ranges[i].end - 1);
	if (device_property_read_bool(dev, "qcom,a14-usb4-resources")) {
		if (!devm_request_mem_region(dev, 0x100000 + X1E_MEASURE_STATUS,
					     4, dev_name(dev)))
			return -EBUSY;
		for (i = 0; i < ARRAY_SIZE(x1e_usb4_gcc_ranges); i++)
			if (!devm_request_mem_region(dev, 0x100000 + x1e_usb4_gcc_ranges[i].start,
								x1e_usb4_gcc_ranges[i].end - x1e_usb4_gcc_ranges[i].start, dev_name(dev)))
				return dev_err_probe(dev, -EBUSY, "USB4 GCC region %#x busy\n", x1e_usb4_gcc_ranges[i].start);
	}
	if (a14_qup_trial_enabled()) {
		if (!device_property_read_bool(dev, "qcom,a14-usb4-resources") &&
		    !devm_request_mem_region(dev, 0x152020, 4, dev_name(dev)))
			return -EBUSY;
	}
	base = devm_ioremap(dev, 0x100000, 0x200000);
	if (!base)
		return -ENOMEM;
	regmap = devm_regmap_init_mmio(dev, base, &x1e_usb_gcc_config);
	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	/* Observe the shared PLL, never reprogram it or alter its boot vote. */
	mode = readl(base);
	l = readl(base + 0x10);
	alpha = readl(base + 0x14);
	user = readl(base + 0x18);
	rate = 19200000ULL * (l & 0xffff) +
	       ((19200000ULL * (alpha & 0xffff)) >> 16);
	if (!(mode & BIT(31)) || rate != 600000000 || ((user >> 10) & 0xf) != 1)
		return dev_err_probe(
			dev, -EINVAL,
			"unqualified USB GPLL0: mode=%#x l=%#x alpha=%#x user=%#x rate=%llu\n",
			mode, l, alpha, user, rate);
	/*
	 * Match the DT probe's permanent USB QTB vote. SMMU invalidation
	 * still needs this path after DWC3 disables its own NoC clocks.
	 * Preserve every other CBCR bit and never drop this lifetime vote.
	 */
	ret = regmap_update_bits(regmap, 0x7d01c, CBCR_CLOCK_ENABLE,
				 CBCR_CLOCK_ENABLE);
	if (ret)
		return dev_err_probe(dev, ret, "USB QTB clock vote failed\n");
	ret = regmap_read(regmap, 0x7d01c, &mode);
	if (ret)
		return dev_err_probe(dev, ret, "USB QTB clock readback failed\n");
	if (!(mode & CBCR_CLOCK_ENABLE))
		return dev_err_probe(dev, -EIO, "USB QTB clock vote not retained\n");
	dev_info(dev, "native USB QTB clock: cbcr=%#x lifetime vote enabled\n",
		 mode);

	xo = devm_clk_hw_register_fixed_factor(dev, "a14_usb_xo",
					       "bi_tcxo", 0, 1, 2);
	if (IS_ERR(xo))
		return PTR_ERR(xo);
	/* Board-described always-on sleep oscillator, not a controllable vote. */
	sleep = devm_clk_hw_register_fixed_rate(dev, "a14_usb_sleep", NULL, 0,
						32764);
	if (IS_ERR(sleep))
		return PTR_ERR(sleep);
	pll = devm_clk_hw_register_fixed_rate(dev, "a14_usb_gpll0", NULL, 0,
					      rate);
	if (IS_ERR(pll))
		return PTR_ERR(pll);
	even = devm_clk_hw_register_fixed_factor(dev, "a14_usb_gpll0_even",
						 "a14_usb_gpll0", 0, 1, 2);
	if (IS_ERR(even))
		return PTR_ERR(even);

	provider = devm_kzalloc(dev, sizeof(*provider), GFP_KERNEL);
	clocks = devm_kcalloc(dev, ARRAY_SIZE(x1e_usb_clock_templates),
			      sizeof(*clocks), GFP_KERNEL);
	reset = devm_kzalloc(dev, sizeof(*reset), GFP_KERNEL);
	if (!provider || !clocks || !reset)
		return -ENOMEM;

	if (device_property_read_bool(dev, "qcom,a14-usb4-resources")) {
		ret = devm_clk_hw_register_clkdev_full(dev, xo, "a14_usb_xo", NULL);
		if (ret)
			return ret;
		ret = x1e_usb4_register_outputs(dev, regmap, provider);
		if (ret)
			return dev_err_probe(dev, ret, "USB4 physical clocks\n");
	}

	/* Clone the entire connected subset before resolving internal parents. */
	for (i = 0; i < ARRAY_SIZE(x1e_usb_clock_templates); i++) {
		const struct x1e_usb_clock_template *template = &x1e_usb_clock_templates[i];
		void *object;

		if (!x1e_usb_clock_selected(dev, i))
			continue;
		object = devm_kmemdup(dev, template->object, template->size, GFP_KERNEL);

		if (!object)
			return -ENOMEM;
		clocks[i].original = template->object + template->regmap_offset;
		clocks[i].clock = object + template->regmap_offset;
		clocks[i].init = devm_kmemdup(dev, clocks[i].original->hw.init,
					      sizeof(*clocks[i].init),
					      GFP_KERNEL);
		if (!clocks[i].init)
			return -ENOMEM;
		clocks[i].clock->hw.init = clocks[i].init;
		if (clocks[i].original == &gcc_usb4_0_master_clk_src.clkr ||
		    clocks[i].original == &gcc_usb4_1_master_clk_src.clkr) {
			struct clk_rcg2 *master = container_of(clocks[i].clock,
							       struct clk_rcg2, clkr);

			master->freq_tbl = x1e_native_usb4_master_rates;
		} else if (clocks[i].original == &gcc_usb4_0_phy_rx0_clk_src.clkr) {
			provider->usb4_rx_mux[0][0] = &clocks[i].clock->hw;
			clocks[i].init->ops = &x1e_usb4_checked_mux_ops;
		} else if (clocks[i].original == &gcc_usb4_0_phy_rx1_clk_src.clkr) {
			provider->usb4_rx_mux[0][1] = &clocks[i].clock->hw;
			clocks[i].init->ops = &x1e_usb4_checked_mux_ops;
		} else if (clocks[i].original == &gcc_usb4_1_phy_rx0_clk_src.clkr) {
			provider->usb4_rx_mux[1][0] = &clocks[i].clock->hw;
			clocks[i].init->ops = &x1e_usb4_checked_mux_ops;
		} else if (clocks[i].original == &gcc_usb4_1_phy_rx1_clk_src.clkr) {
			provider->usb4_rx_mux[1][1] = &clocks[i].clock->hw;
			clocks[i].init->ops = &x1e_usb4_checked_mux_ops;
		} else if (clocks[i].original == &gcc_usb4_0_phy_sys_clk_src.clkr ||
			   clocks[i].original == &gcc_usb4_1_phy_sys_clk_src.clkr) {
			clocks[i].init->ops = &x1e_usb4_checked_mux_ops;
		}
	}
	for (i = 0; i < ARRAY_SIZE(x1e_usb_clock_templates); i++) {
		struct clk_init_data *init = clocks[i].init;

		if (!init)
			continue;
		if (init->parent_data && init->num_parents) {
			struct clk_parent_data *parents;

			parents = devm_kmemdup(dev, init->parent_data,
					       sizeof(*parents) *
						       init->num_parents,
					       GFP_KERNEL);
			if (!parents)
				return -ENOMEM;
			for (j = 0; j < init->num_parents; j++) {
				if (parents[j].hw) {
					parents[j].hw = x1e_usb_parent_hw(
						parents[j].hw, clocks, pll,
						even);
					if (!parents[j].hw)
						return dev_err_probe(dev, -EINVAL,
							"USB clock %s missing parent %u\n",
							init->name, j);
				} else {
					ret = x1e_usb_external_parent(
						&parents[j], xo);
					if (ret)
						return dev_err_probe(dev, ret,
							"USB clock %s external parent %u\n",
							init->name, j);
				}
			}
			init->parent_data = parents;
		} else if (init->parent_hws) {
			const struct clk_hw **parents;

			parents = devm_kcalloc(dev, init->num_parents,
					       sizeof(*parents), GFP_KERNEL);
			if (!parents)
				return -ENOMEM;
			for (j = 0; j < init->num_parents; j++) {
				parents[j] = x1e_usb_parent_hw(
					init->parent_hws[j], clocks, pll, even);
				if (!parents[j])
					return dev_err_probe(dev, -EINVAL,
						"USB clock %s missing parent %u\n",
						init->name, j);
			}
			init->parent_hws = parents;
		}
	}
	for (i = 0; i < ARRAY_SIZE(x1e_usb_clock_templates); i++) {
		if (!clocks[i].clock)
			continue;
		ret = devm_clk_register_regmap(dev, clocks[i].clock);
		if (ret)
			return dev_err_probe(dev, ret, "USB clock %s registration\n",
					     clocks[i].init->name);
		ret = devm_clk_hw_register_clkdev_full(dev, &clocks[i].clock->hw,
						       clocks[i].init->name, NULL);
		if (ret)
			return ret;
	}
	ret = a14_qup_register_gates(dev, regmap);
	if (ret)
		return ret;
	reset->rcdev.dev = dev;
	reset->rcdev.owner = THIS_MODULE;
	reset->rcdev.ops = &qcom_reset_ops;
	reset->rcdev.nr_resets = ARRAY_SIZE(gcc_x1e80100_resets);
	reset->regmap = regmap;
	reset->reset_map = gcc_x1e80100_resets;
	ret = devm_reset_controller_register(dev, &reset->rcdev);
	if (ret)
		return ret;
	for (i = 0; i < X1E_USB_NUM_DOMAINS -
			(!qcom_x1e_acpi_hdmi_enabled()); i++) {
		struct gdsc *domain;

		domain = devm_kmemdup(dev, x1e_usb_gdsc_templates[i],
				      sizeof(*domain), GFP_KERNEL);
		if (!domain)
			return -ENOMEM;
		ret = gdsc_register_acpi(domain, regmap);
		if (ret)
			return dev_err_probe(dev, ret, "USB domain %s registration\n",
					     domain->pd.name);
		ret = devm_add_action_or_reset(dev, x1e_usb_remove_domain,
					       &domain->pd);
		if (ret)
			return ret;
		provider->domains[i] = &domain->pd;
	}
	if (device_property_read_bool(dev, "qcom,a14-usb4-resources")) {
		for (i = 0; i < ARRAY_SIZE(x1e_usb4_gdsc_templates); i++) {
			struct gdsc *domain = devm_kmemdup(dev, x1e_usb4_gdsc_templates[i], sizeof(*domain), GFP_KERNEL);

			if (!domain)
				return -ENOMEM;
			ret = gdsc_register_acpi(domain, regmap);
			if (ret)
				return ret;
			ret = devm_add_action_or_reset(dev, x1e_usb_remove_domain, &domain->pd);
			if (ret)
				return ret;
			provider->usb4_domains[i] = &domain->pd;
		}
	}
	if (device_property_read_bool(dev, "qcom,a14-usb4-resources")) {
		for (i = 0; i < 2; i++)
			for (j = 0; j < 2; j++)
				if (!provider->usb4_rx_mux[i][j])
					return -EINVAL;
		provider->usb4_check_rx_parent = x1e_usb4_check_rx_parent;
	}
	platform_set_drvdata(pdev, provider);
	dev_info(
		dev,
		"native USB GCC: %zu managed clocks, 7 domains; shared PLL unchanged\n",
		ARRAY_SIZE(x1e_usb_clock_templates));
	return 0;
}
