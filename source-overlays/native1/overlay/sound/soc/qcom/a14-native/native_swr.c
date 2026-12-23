#include "a14_native.h"
// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2019, Linaro Limited

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/debugfs.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/reset.h>
#include <linux/slab.h>
#include <linux/pm_wakeirq.h>
#include <linux/slimbus.h>
#include <linux/soundwire/sdw.h>
#include <linux/soundwire/sdw_registers.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include "bus.h"

#define SWRM_COMP_SW_RESET					0x008
#define SWRM_COMP_STATUS					0x014
#define SWRM_LINK_MANAGER_EE					0x018
#define SWRM_EE_CPU0						0
#define SWRM_EE_CPU1						1
#define SWRM_EE_CPU						SWRM_EE_CPU1
#define SWRM_FRM_GEN_ENABLED					BIT(0)
#define SWRM_VERSION_1_3_0					0x01030000
#define SWRM_VERSION_1_5_1					0x01050001
#define SWRM_VERSION_1_7_0					0x01070000
#define SWRM_VERSION_2_0_0					0x02000000
#define SWRM_VERSION_3_1_0					0x03010000
#define SWRM_COMP_HW_VERSION					0x00
#define SWRM_COMP_CFG_ADDR					0x04
#define SWRM_COMP_CFG_IRQ_LEVEL_OR_PULSE_MSK			BIT(1)
#define SWRM_COMP_CFG_ENABLE_MSK				BIT(0)
#define SWRM_COMP_PARAMS					0x100
#define SWRM_COMP_PARAMS_WR_FIFO_DEPTH				GENMASK(14, 10)
#define SWRM_COMP_PARAMS_RD_FIFO_DEPTH				GENMASK(19, 15)
#define SWRM_COMP_PARAMS_DOUT_PORTS_MASK			GENMASK(4, 0)
#define SWRM_COMP_PARAMS_DIN_PORTS_MASK				GENMASK(9, 5)
#define SWRM_V3_COMP_PARAMS_WR_FIFO_DEPTH			GENMASK(17, 10)
#define SWRM_V3_COMP_PARAMS_RD_FIFO_DEPTH			GENMASK(23, 18)

#define SWRM_COMP_MASTER_ID					0x104
#define SWRM_V1_3_INTERRUPT_STATUS				0x200
#define SWRM_V2_0_INTERRUPT_STATUS				0x5000
#define SWRM_INTERRUPT_STATUS_RMSK				GENMASK(16, 0)
#define SWRM_INTERRUPT_STATUS_SLAVE_PEND_IRQ			BIT(0)
#define SWRM_INTERRUPT_STATUS_NEW_SLAVE_ATTACHED		BIT(1)
#define SWRM_INTERRUPT_STATUS_CHANGE_ENUM_SLAVE_STATUS		BIT(2)
#define SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET			BIT(3)
#define SWRM_INTERRUPT_STATUS_RD_FIFO_OVERFLOW			BIT(4)
#define SWRM_INTERRUPT_STATUS_RD_FIFO_UNDERFLOW			BIT(5)
#define SWRM_INTERRUPT_STATUS_WR_CMD_FIFO_OVERFLOW		BIT(6)
#define SWRM_INTERRUPT_STATUS_CMD_ERROR				BIT(7)
#define SWRM_INTERRUPT_STATUS_DOUT_PORT_COLLISION		BIT(8)
#define SWRM_INTERRUPT_STATUS_READ_EN_RD_VALID_MISMATCH		BIT(9)
#define SWRM_INTERRUPT_STATUS_SPECIAL_CMD_ID_FINISHED		BIT(10)
#define SWRM_INTERRUPT_STATUS_AUTO_ENUM_FAILED			BIT(11)
#define SWRM_INTERRUPT_STATUS_AUTO_ENUM_TABLE_IS_FULL		BIT(12)
#define SWRM_INTERRUPT_STATUS_BUS_RESET_FINISHED_V2		BIT(13)
#define SWRM_INTERRUPT_STATUS_CLK_STOP_FINISHED_V2		BIT(14)
#define SWRM_INTERRUPT_STATUS_EXT_CLK_STOP_WAKEUP		BIT(16)
#define SWRM_INTERRUPT_STATUS_CMD_IGNORED_AND_EXEC_CONTINUED	BIT(19)
#define SWRM_INTERRUPT_MAX					17
#define SWRM_V1_3_INTERRUPT_MASK_ADDR				0x204
#define SWRM_V1_3_INTERRUPT_CLEAR				0x208
#define SWRM_V2_0_INTERRUPT_CLEAR				0x5008
#define SWRM_V1_3_INTERRUPT_CPU_EN				0x210
#define SWRM_V2_0_INTERRUPT_CPU_EN				0x5004
#define SWRM_V1_3_CMD_FIFO_WR_CMD				0x300
#define SWRM_V2_0_CMD_FIFO_WR_CMD				0x5020
#define SWRM_V1_3_CMD_FIFO_RD_CMD				0x304
#define SWRM_V2_0_CMD_FIFO_RD_CMD				0x5024
#define SWRM_CMD_FIFO_CMD					0x308
#define SWRM_CMD_FIFO_FLUSH					0x1
#define SWRM_V1_3_CMD_FIFO_STATUS				0x30C
#define SWRM_V2_0_CMD_FIFO_STATUS				0x5050
#define SWRM_RD_CMD_FIFO_CNT_MASK				GENMASK(20, 16)
#define SWRM_WR_CMD_FIFO_CNT_MASK				GENMASK(12, 8)
#define SWRM_CMD_FIFO_CFG_ADDR					0x314
#define SWRM_CONTINUE_EXEC_ON_CMD_IGNORE			BIT(31)
#define SWRM_RD_WR_CMD_RETRIES					0x7
#define SWRM_V1_3_CMD_FIFO_RD_FIFO_ADDR				0x318
#define SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR				0x5040
#define SWRM_RD_FIFO_CMD_ID_MASK				GENMASK(11, 8)
#define SWRM_ENUMERATOR_CFG_ADDR				0x500
#define SWRM_ENUMERATOR_SLAVE_DEV_ID_1(m)		(0x530 + 0x8 * (m))
#define SWRM_ENUMERATOR_SLAVE_DEV_ID_2(m)		(0x534 + 0x8 * (m))
#define SWRM_MCP_FRAME_CTRL_BANK_ADDR(m)		(0x101C + 0x40 * (m))
#define SWRM_MCP_FRAME_CTRL_BANK_COL_CTRL_BMSK			GENMASK(2, 0)
#define SWRM_MCP_FRAME_CTRL_BANK_ROW_CTRL_BMSK			GENMASK(7, 3)
#define SWRM_MCP_BUS_CTRL					0x1044
#define SWRM_MCP_BUS_CLK_START					BIT(1)
#define SWRM_MCP_CFG_ADDR					0x1048
#define SWRM_MCP_CFG_MAX_NUM_OF_CMD_NO_PINGS_BMSK		GENMASK(21, 17)
#define SWRM_DEF_CMD_NO_PINGS					0x1f
#define SWRM_MCP_STATUS						0x104C
#define SWRM_MCP_STATUS_BANK_NUM_MASK				BIT(0)
#define SWRM_MCP_SLV_STATUS					0x1090
#define SWRM_MCP_SLV_STATUS_MASK				GENMASK(1, 0)
#define SWRM_MCP_SLV_STATUS_SZ					2

#define SWRM_DPn_PORT_CTRL_BANK(offset, n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)
#define SWRM_DPn_PORT_CTRL_2_BANK(offset, n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)
#define SWRM_DPn_BLOCK_CTRL_1(offset, n)	(offset + 0x100 * (n - 1))
#define SWRM_DPn_BLOCK_CTRL2_BANK(offset, n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)
#define SWRM_DPn_PORT_HCTRL_BANK(offset,  n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)
#define SWRM_DPn_BLOCK_CTRL3_BANK(offset, n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)
#define SWRM_DPn_SAMPLECTRL2_BANK(offset, n, m)	(offset + 0x100 * (n - 1) + 0x40 * m)

#define SWR_V1_3_MSTR_MAX_REG_ADDR				0x1740
#define SWR_V2_0_MSTR_MAX_REG_ADDR				0x50ac

#define SWRM_V2_0_CLK_CTRL					0x5060
#define SWRM_V2_0_CLK_CTRL_CLK_START				BIT(0)
#define SWRM_V2_0_LINK_STATUS					0x5064
#define SWRM_V2_REG_EE_STRIDE					0x1000

#define SWRM_DP_PORT_CTRL_EN_CHAN_SHFT				0x18
#define SWRM_DP_PORT_CTRL_OFFSET2_SHFT				0x10
#define SWRM_DP_PORT_CTRL_OFFSET1_SHFT				0x08
#define SWRM_AHB_BRIDGE_WR_DATA_0				0xc85
#define SWRM_AHB_BRIDGE_WR_ADDR_0				0xc89
#define SWRM_AHB_BRIDGE_RD_ADDR_0				0xc8d
#define SWRM_AHB_BRIDGE_RD_DATA_0				0xc91

#define SWRM_REG_VAL_PACK(data, dev, id, reg)	\
			((reg) | ((id) << 16) | ((dev) << 20) | ((data) << 24))

#define MAX_FREQ_NUM						1
#define TIMEOUT_MS						100
#define QCOM_SWRM_MAX_RD_LEN					0x1
#define DEFAULT_CLK_FREQ					9600000
#define SWR_INVALID_PARAM					0xFF
#define SWR_HSTOP_MAX_VAL					0xF
#define SWR_HSTART_MIN_VAL					0x0
#define SWR_BROADCAST_CMD_ID					0x0F
#define SWR_MAX_CMD_ID						14
#define MAX_FIFO_RD_RETRY					3
#define SWR_OVERFLOW_RETRY_COUNT				30
#define SWRM_LINK_STATUS_RETRY_CNT				100

enum {
	MASTER_ID_WSA = 1,
	MASTER_ID_RX,
	MASTER_ID_TX
};

struct qcom_swrm_port_config {
	u16 si;
	u8 off1;
	u8 off2;
	u8 bp_mode;
	u8 hstart;
	u8 hstop;
	u8 word_length;
	u8 blk_group_count;
	u8 lane_control;
};

/*
 * Internal IDs for different register layouts.  Only few registers differ per
 * each variant, so the list of IDs below does not include all of registers.
 */
enum {
	SWRM_REG_FRAME_GEN_ENABLED,
	SWRM_REG_INTERRUPT_STATUS,
	SWRM_REG_INTERRUPT_MASK_ADDR,
	SWRM_REG_INTERRUPT_CLEAR,
	SWRM_REG_INTERRUPT_CPU_EN,
	SWRM_REG_CMD_FIFO_WR_CMD,
	SWRM_REG_CMD_FIFO_RD_CMD,
	SWRM_REG_CMD_FIFO_STATUS,
	SWRM_REG_CMD_FIFO_RD_FIFO_ADDR,
	SWRM_OFFSET_DP_PORT_CTRL_BANK,
	SWRM_OFFSET_DP_PORT_CTRL_2_BANK,
	SWRM_OFFSET_DP_BLOCK_CTRL_1,
	SWRM_OFFSET_DP_BLOCK_CTRL2_BANK,
	SWRM_OFFSET_DP_PORT_HCTRL_BANK,
	SWRM_OFFSET_DP_BLOCK_CTRL3_BANK,
	SWRM_OFFSET_DP_SAMPLECTRL2_BANK,
};

struct qcom_swrm_ctrl {
	struct sdw_bus bus;
	struct device *dev;
	struct regmap *regmap;
	u32 max_reg;
	const unsigned int *reg_layout;
	void __iomem *mmio;
	struct reset_control *audio_cgcr;
#ifdef CONFIG_DEBUG_FS
	struct dentry *debugfs;
#endif
	struct completion broadcast;
	struct completion enumeration;
	/* Port alloc/free lock */
	struct mutex port_lock;
	struct clk *hclk;
	int irq;
	u32 ee;
	unsigned int version;
	int wake_irq;
	int num_din_ports;
	int num_dout_ports;
	int nports;
	int cols_index;
	int rows_index;
	unsigned long port_mask;
	u32 intr_mask;
	u8 rcmd_id;
	u8 wcmd_id;
	/* Port numbers are 1 - 14 */
	struct qcom_swrm_port_config *pconfig;
	struct sdw_stream_runtime **sruntime;
	enum sdw_slave_status status[SDW_MAX_DEVICES + 1];
	int (*reg_read)(struct qcom_swrm_ctrl *ctrl, int reg, u32 *val);
	int (*reg_write)(struct qcom_swrm_ctrl *ctrl, int reg, int val);
	u32 slave_status;
	u32 wr_fifo_depth;
	bool clock_stop_not_supported;
	/* Per-Slave SCP_ADDRPAGE1/2 shadow; -1 = unknown. */
	s16 page1_cache[SDW_MAX_DEVICES + 1];
	s16 page2_cache[SDW_MAX_DEVICES + 1];
	unsigned int reg_layout_local[SWRM_OFFSET_DP_SAMPLECTRL2_BANK + 1];
};

struct qcom_swrm_data {
	u32 default_cols;
	u32 default_rows;
	bool sw_clk_gate_required;
	u32 max_reg;
	const unsigned int *reg_layout;
	u32 ee;
};

static const unsigned int swrm_v1_3_reg_layout[] = {
	[SWRM_REG_FRAME_GEN_ENABLED] = SWRM_COMP_STATUS,
	[SWRM_REG_INTERRUPT_STATUS] = SWRM_V1_3_INTERRUPT_STATUS,
	[SWRM_REG_INTERRUPT_MASK_ADDR] = SWRM_V1_3_INTERRUPT_MASK_ADDR,
	[SWRM_REG_INTERRUPT_CLEAR] = SWRM_V1_3_INTERRUPT_CLEAR,
	[SWRM_REG_INTERRUPT_CPU_EN] = SWRM_V1_3_INTERRUPT_CPU_EN,
	[SWRM_REG_CMD_FIFO_WR_CMD] = SWRM_V1_3_CMD_FIFO_WR_CMD,
	[SWRM_REG_CMD_FIFO_RD_CMD] = SWRM_V1_3_CMD_FIFO_RD_CMD,
	[SWRM_REG_CMD_FIFO_STATUS] = SWRM_V1_3_CMD_FIFO_STATUS,
	[SWRM_REG_CMD_FIFO_RD_FIFO_ADDR] = SWRM_V1_3_CMD_FIFO_RD_FIFO_ADDR,
	[SWRM_OFFSET_DP_PORT_CTRL_BANK]		= 0x1124,
	[SWRM_OFFSET_DP_PORT_CTRL_2_BANK]	= 0x1128,
	[SWRM_OFFSET_DP_BLOCK_CTRL_1]		= 0x112c,
	[SWRM_OFFSET_DP_BLOCK_CTRL2_BANK]	= 0x1130,
	[SWRM_OFFSET_DP_PORT_HCTRL_BANK]	= 0x1134,
	[SWRM_OFFSET_DP_BLOCK_CTRL3_BANK]	= 0x1138,
	[SWRM_OFFSET_DP_SAMPLECTRL2_BANK]	= 0x113c,
};

static const struct qcom_swrm_data swrm_v1_3_data = {
	.default_rows = 48,
	.default_cols = 16,
	.max_reg = SWR_V1_3_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v1_3_reg_layout,
	.ee = SWRM_EE_CPU,
};

static const struct qcom_swrm_data swrm_v1_5_data = {
	.default_rows = 50,
	.default_cols = 16,
	.max_reg = SWR_V1_3_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v1_3_reg_layout,
	.ee = SWRM_EE_CPU,
};

static const struct qcom_swrm_data swrm_v1_6_data = {
	.default_rows = 50,
	.default_cols = 16,
	.sw_clk_gate_required = true,
	.max_reg = SWR_V1_3_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v1_3_reg_layout,
	.ee = SWRM_EE_CPU,
};

static const unsigned int swrm_v2_0_reg_layout[] = {
	[SWRM_REG_FRAME_GEN_ENABLED] = SWRM_V2_0_LINK_STATUS,
	[SWRM_REG_INTERRUPT_STATUS] = SWRM_V2_0_INTERRUPT_STATUS,
	[SWRM_REG_INTERRUPT_MASK_ADDR] = 0, /* Not present */
	[SWRM_REG_INTERRUPT_CLEAR] = SWRM_V2_0_INTERRUPT_CLEAR,
	[SWRM_REG_INTERRUPT_CPU_EN] = SWRM_V2_0_INTERRUPT_CPU_EN,
	[SWRM_REG_CMD_FIFO_WR_CMD] = SWRM_V2_0_CMD_FIFO_WR_CMD,
	[SWRM_REG_CMD_FIFO_RD_CMD] = SWRM_V2_0_CMD_FIFO_RD_CMD,
	[SWRM_REG_CMD_FIFO_STATUS] = SWRM_V2_0_CMD_FIFO_STATUS,
	[SWRM_REG_CMD_FIFO_RD_FIFO_ADDR] = SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR,
	[SWRM_OFFSET_DP_PORT_CTRL_BANK]		= 0x1124,
	[SWRM_OFFSET_DP_PORT_CTRL_2_BANK]	= 0x1128,
	[SWRM_OFFSET_DP_BLOCK_CTRL_1]		= 0x112c,
	[SWRM_OFFSET_DP_BLOCK_CTRL2_BANK]	= 0x1130,
	[SWRM_OFFSET_DP_PORT_HCTRL_BANK]	= 0x1134,
	[SWRM_OFFSET_DP_BLOCK_CTRL3_BANK]	= 0x1138,
	[SWRM_OFFSET_DP_SAMPLECTRL2_BANK]	= 0x113c,
};

static const struct qcom_swrm_data swrm_v2_0_data = {
	.default_rows = 50,
	.default_cols = 16,
	.sw_clk_gate_required = true,
	.max_reg = SWR_V2_0_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v2_0_reg_layout,
	.ee = SWRM_EE_CPU,
};

static const unsigned int swrm_v3_0_reg_layout[] = {
	[SWRM_REG_FRAME_GEN_ENABLED] = SWRM_V2_0_LINK_STATUS,
	[SWRM_REG_INTERRUPT_STATUS] = SWRM_V2_0_INTERRUPT_STATUS,
	[SWRM_REG_INTERRUPT_MASK_ADDR] = 0, /* Not present */
	[SWRM_REG_INTERRUPT_CLEAR] = SWRM_V2_0_INTERRUPT_CLEAR,
	[SWRM_REG_INTERRUPT_CPU_EN] = SWRM_V2_0_INTERRUPT_CPU_EN,
	[SWRM_REG_CMD_FIFO_WR_CMD] = SWRM_V2_0_CMD_FIFO_WR_CMD,
	[SWRM_REG_CMD_FIFO_RD_CMD] = SWRM_V2_0_CMD_FIFO_RD_CMD,
	[SWRM_REG_CMD_FIFO_STATUS] = SWRM_V2_0_CMD_FIFO_STATUS,
	[SWRM_REG_CMD_FIFO_RD_FIFO_ADDR] = SWRM_V2_0_CMD_FIFO_RD_FIFO_ADDR,
	[SWRM_OFFSET_DP_PORT_CTRL_BANK]		= 0x1224,
	[SWRM_OFFSET_DP_PORT_CTRL_2_BANK]	= 0x1228,
	[SWRM_OFFSET_DP_BLOCK_CTRL_1]		= 0x122c,
	[SWRM_OFFSET_DP_BLOCK_CTRL2_BANK]	= 0x1230,
	[SWRM_OFFSET_DP_PORT_HCTRL_BANK]	= 0x1234,
	[SWRM_OFFSET_DP_BLOCK_CTRL3_BANK]	= 0x1238,
	[SWRM_OFFSET_DP_SAMPLECTRL2_BANK]	= 0x123c,
};

static const struct qcom_swrm_data swrm_v3_0_data = {
	.default_rows = 50,
	.default_cols = 16,
	.sw_clk_gate_required = true,
	.max_reg = SWR_V2_0_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v3_0_reg_layout,
	.ee = SWRM_EE_CPU,
};

static const struct qcom_swrm_data swrm_shikra_data = {
	.default_rows = 50,
	.default_cols = 16,
	.sw_clk_gate_required = true,
	.max_reg = SWR_V2_0_MSTR_MAX_REG_ADDR,
	.reg_layout = swrm_v3_0_reg_layout,
	.ee = SWRM_EE_CPU0,
};
#define to_qcom_sdw(b)	container_of(b, struct qcom_swrm_ctrl, bus)

static void qcom_swrm_set_ee_register_layout(struct qcom_swrm_ctrl *ctrl,
					     const struct qcom_swrm_data *data)
{
	int ee_offset;

	memcpy(ctrl->reg_layout_local, data->reg_layout,
	       sizeof(ctrl->reg_layout_local));
	ctrl->reg_layout = ctrl->reg_layout_local;

	if (ctrl->version < SWRM_VERSION_2_0_0)
		return;

	/*
	 * The register layout constants are defined for EE1 (the default for
	 * most Qualcomm SoCs). For SoCs where the SoundWire master is assigned
	 * to EE0, the interrupt, FIFO and status register windows are shifted
	 * by one EE stride (0x1000) relative to the EE1 base addresses.
	 */
	ee_offset = ((int)ctrl->ee - SWRM_EE_CPU) * SWRM_V2_REG_EE_STRIDE;
	if (!ee_offset)
		return;

	ctrl->reg_layout_local[SWRM_REG_FRAME_GEN_ENABLED] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_INTERRUPT_STATUS] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_INTERRUPT_CLEAR] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_INTERRUPT_CPU_EN] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_CMD_FIFO_WR_CMD] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_CMD_FIFO_RD_CMD] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_CMD_FIFO_STATUS] += ee_offset;
	ctrl->reg_layout_local[SWRM_REG_CMD_FIFO_RD_FIFO_ADDR] += ee_offset;
}

static int qcom_swrm_ahb_reg_read(struct qcom_swrm_ctrl *ctrl, int reg,
				  u32 *val)
{
	struct regmap *wcd_regmap = ctrl->regmap;
	int ret;

	/* pg register + offset */
	ret = regmap_bulk_write(wcd_regmap, SWRM_AHB_BRIDGE_RD_ADDR_0,
			  (u8 *)&reg, 4);
	if (ret < 0)
		return SDW_CMD_FAIL;

	ret = regmap_bulk_read(wcd_regmap, SWRM_AHB_BRIDGE_RD_DATA_0,
			       val, 4);
	if (ret < 0)
		return SDW_CMD_FAIL;

	return SDW_CMD_OK;
}

static int qcom_swrm_ahb_reg_write(struct qcom_swrm_ctrl *ctrl,
				   int reg, int val)
{
	struct regmap *wcd_regmap = ctrl->regmap;
	int ret;
	/* pg register + offset */
	ret = regmap_bulk_write(wcd_regmap, SWRM_AHB_BRIDGE_WR_DATA_0,
			  (u8 *)&val, 4);
	if (ret)
		return SDW_CMD_FAIL;

	/* write address register */
	ret = regmap_bulk_write(wcd_regmap, SWRM_AHB_BRIDGE_WR_ADDR_0,
			  (u8 *)&reg, 4);
	if (ret)
		return SDW_CMD_FAIL;

	return SDW_CMD_OK;
}

static int qcom_swrm_cpu_reg_read(struct qcom_swrm_ctrl *ctrl, int reg,
				  u32 *val)
{
	*val = readl(ctrl->mmio + reg);
	return SDW_CMD_OK;
}

static int qcom_swrm_cpu_reg_write(struct qcom_swrm_ctrl *ctrl, int reg,
				   int val)
{
	writel(val, ctrl->mmio + reg);
	return SDW_CMD_OK;
}

static u32 swrm_get_packed_reg_val(u8 *cmd_id, u8 cmd_data,
				   u8 dev_addr, u16 reg_addr)
{
	u32 val;
	u8 id = *cmd_id;

	if (id != SWR_BROADCAST_CMD_ID) {
		if (id < SWR_MAX_CMD_ID)
			id += 1;
		else
			id = 0;
		*cmd_id = id;
	}
	val = SWRM_REG_VAL_PACK(cmd_data, dev_addr, id, reg_addr);

	return val;
}

static int swrm_wait_for_rd_fifo_avail(struct qcom_swrm_ctrl *ctrl)
{
	u32 fifo_outstanding_data, value;
	int fifo_retry_count = SWR_OVERFLOW_RETRY_COUNT;

	do {
		/* Check for fifo underflow during read */
		ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
			       &value);
		fifo_outstanding_data = FIELD_GET(SWRM_RD_CMD_FIFO_CNT_MASK, value);

		/* Check if read data is available in read fifo */
		if (fifo_outstanding_data > 0)
			return 0;

		usleep_range(500, 510);
	} while (fifo_retry_count--);

	if (fifo_outstanding_data == 0) {
		dev_err_ratelimited(ctrl->dev, "%s err read underflow\n", __func__);
		return -EIO;
	}

	return 0;
}

static int swrm_wait_for_wr_fifo_avail(struct qcom_swrm_ctrl *ctrl)
{
	u32 fifo_outstanding_cmds, value;
	int fifo_retry_count = SWR_OVERFLOW_RETRY_COUNT;

	do {
		/* Check for fifo overflow during write */
		ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
			       &value);
		fifo_outstanding_cmds = FIELD_GET(SWRM_WR_CMD_FIFO_CNT_MASK, value);

		/* Check for space in write fifo before writing */
		if (fifo_outstanding_cmds < ctrl->wr_fifo_depth)
			return 0;

		usleep_range(500, 510);
	} while (fifo_retry_count--);

	if (fifo_outstanding_cmds == ctrl->wr_fifo_depth) {
		dev_err_ratelimited(ctrl->dev, "%s err write overflow\n", __func__);
		return -EIO;
	}

	return 0;
}

static bool swrm_wait_for_wr_fifo_done(struct qcom_swrm_ctrl *ctrl)
{
	u32 fifo_outstanding_cmds, value;
	int fifo_retry_count = SWR_OVERFLOW_RETRY_COUNT;

	/* Check for fifo overflow during write */
	ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS], &value);
	fifo_outstanding_cmds = FIELD_GET(SWRM_WR_CMD_FIFO_CNT_MASK, value);

	if (fifo_outstanding_cmds) {
		while (fifo_retry_count) {
			usleep_range(500, 510);
			ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS], &value);
			fifo_outstanding_cmds = FIELD_GET(SWRM_WR_CMD_FIFO_CNT_MASK, value);
			fifo_retry_count--;
			if (fifo_outstanding_cmds == 0)
				return true;
		}
	} else {
		return true;
	}


	return false;
}

static int qcom_swrm_cmd_fifo_wr_cmd(struct qcom_swrm_ctrl *ctrl, u8 cmd_data,
				     u8 dev_addr, u16 reg_addr)
{

	u32 val;
	int ret = 0;
	u8 cmd_id = 0x0;

	if (dev_addr == SDW_BROADCAST_DEV_NUM) {
		cmd_id = SWR_BROADCAST_CMD_ID;
		val = swrm_get_packed_reg_val(&cmd_id, cmd_data,
					      dev_addr, reg_addr);
	} else {
		val = swrm_get_packed_reg_val(&ctrl->wcmd_id, cmd_data,
					      dev_addr, reg_addr);
	}

	if (swrm_wait_for_wr_fifo_avail(ctrl))
		return SDW_CMD_FAIL_OTHER;

	if (cmd_id == SWR_BROADCAST_CMD_ID)
		reinit_completion(&ctrl->broadcast);

	/* A queued command does not imply a peripheral response. */
	ret = ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_WR_CMD], val);
	if (ret)
		return SDW_CMD_FAIL_OTHER;

	if (ctrl->version <= SWRM_VERSION_1_3_0)
		usleep_range(150, 155);

	if (cmd_id == SWR_BROADCAST_CMD_ID) {
		swrm_wait_for_wr_fifo_done(ctrl);
		/*
		 * sleep for 10ms for MSM soundwire variant to allow broadcast
		 * command to complete.
		 */
		ret = wait_for_completion_timeout(&ctrl->broadcast,
						  msecs_to_jiffies(TIMEOUT_MS));
		if (!ret)
			ret = SDW_CMD_IGNORED;
		else
			ret = SDW_CMD_OK;

	} else {
		ret = SDW_CMD_OK;
	}
	return ret;
}

static int qcom_swrm_cmd_fifo_rd_cmd(struct qcom_swrm_ctrl *ctrl,
				     u8 dev_addr, u16 reg_addr,
				     u32 len, u8 *rval)
{
	u32 cmd_data, cmd_id, val;
	int retry, ret;

	val = swrm_get_packed_reg_val(&ctrl->rcmd_id, len, dev_addr, reg_addr);

	for (retry = 0; retry < MAX_FIFO_RD_RETRY; retry++) {
		/* The read command also consumes a write FIFO entry. */
		if (swrm_wait_for_wr_fifo_avail(ctrl))
			return SDW_CMD_FAIL_OTHER;

		usleep_range(100, 105);
		ret = ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_RD_CMD], val);
		if (ret)
			return SDW_CMD_FAIL_OTHER;

		usleep_range(250, 255);
		if (swrm_wait_for_rd_fifo_avail(ctrl))
			return SDW_CMD_FAIL_OTHER;

		ret = ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_CMD_FIFO_RD_FIFO_ADDR],
				     &cmd_data);
		if (ret)
			return SDW_CMD_FAIL_OTHER;

		cmd_id = FIELD_GET(SWRM_RD_FIFO_CMD_ID_MASK, cmd_data);
		if (cmd_id == ctrl->rcmd_id) {
			*rval = cmd_data & 0xff;
			return SDW_CMD_OK;
		}

		if (retry < MAX_FIFO_RD_RETRY - 1) {
			usleep_range(500, 505);
			ret = ctrl->reg_write(ctrl, SWRM_CMD_FIFO_CMD, SWRM_CMD_FIFO_FLUSH);
			if (ret)
				return SDW_CMD_FAIL_OTHER;
		}
	}

	dev_err(ctrl->dev, "failed to read fifo: reg: 0x%x, rcmd_id: 0x%x,\
		dev_num: 0x%x, cmd_data: 0x%x\n",
		reg_addr, ctrl->rcmd_id, dev_addr, cmd_data);

	return SDW_CMD_IGNORED;
}

static int qcom_swrm_get_alert_slave_dev_num(struct qcom_swrm_ctrl *ctrl)
{
	u32 val, status;
	int dev_num;

	ctrl->reg_read(ctrl, SWRM_MCP_SLV_STATUS, &val);

	for (dev_num = 1; dev_num <= SDW_MAX_DEVICES; dev_num++) {
		status = (val >> (dev_num * SWRM_MCP_SLV_STATUS_SZ));

		if ((status & SWRM_MCP_SLV_STATUS_MASK) == SDW_SLAVE_ALERT) {
			ctrl->status[dev_num] = status & SWRM_MCP_SLV_STATUS_MASK;
			return dev_num;
		}
	}

	return -EINVAL;
}

static void qcom_swrm_get_device_status(struct qcom_swrm_ctrl *ctrl)
{
	u32 val;
	int i;

	ctrl->reg_read(ctrl, SWRM_MCP_SLV_STATUS, &val);
	ctrl->slave_status = val;

	for (i = 1; i <= SDW_MAX_DEVICES; i++) {
		u32 s;

		s = (val >> (i * 2));
		s &= SWRM_MCP_SLV_STATUS_MASK;
		ctrl->status[i] = s;
	}
}

static void qcom_swrm_set_slave_dev_num(struct sdw_bus *bus,
					struct sdw_slave *slave, int devnum)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	u32 status;

	ctrl->reg_read(ctrl, SWRM_MCP_SLV_STATUS, &status);
	status = (status >> (devnum * SWRM_MCP_SLV_STATUS_SZ));
	status &= SWRM_MCP_SLV_STATUS_MASK;

	if (status == SDW_SLAVE_ATTACHED) {
		if (slave)
			slave->dev_num = devnum;
		mutex_lock(&bus->bus_lock);
		set_bit(devnum, bus->assigned);
		mutex_unlock(&bus->bus_lock);

		/* Re-attach resets SCP_ADDRPAGE1/2 to defaults; invalidate. */
		ctrl->page1_cache[devnum] = -1;
		ctrl->page2_cache[devnum] = -1;
	}
}

static int qcom_swrm_enumerate(struct sdw_bus *bus)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	struct sdw_slave *slave, *_s;
	struct sdw_slave_id id;
	u32 val1, val2;
	bool found;
	u64 addr;
	int i;
	char *buf1 = (char *)&val1, *buf2 = (char *)&val2;

	for (i = 1; i <= SDW_MAX_DEVICES; i++) {
		/* do not continue if the status is Not Present  */
		if (!ctrl->status[i])
			continue;

		/*SCP_Devid5 - Devid 4*/
		ctrl->reg_read(ctrl, SWRM_ENUMERATOR_SLAVE_DEV_ID_1(i), &val1);

		/*SCP_Devid3 - DevId 2 Devid 1 Devid 0*/
		ctrl->reg_read(ctrl, SWRM_ENUMERATOR_SLAVE_DEV_ID_2(i), &val2);

		if (!val1 && !val2)
			break;

		addr = buf2[1] | (buf2[0] << 8) | (buf1[3] << 16) |
			((u64)buf1[2] << 24) | ((u64)buf1[1] << 32) |
			((u64)buf1[0] << 40);

		sdw_extract_slave_id(bus, addr, &id);
		found = false;
		ctrl->clock_stop_not_supported = false;
		/* Now compare with entries */
		list_for_each_entry_safe(slave, _s, &bus->slaves, node) {
			if (sdw_compare_devid(slave, id) == 0) {
				qcom_swrm_set_slave_dev_num(bus, slave, i);
				if (slave->prop.clk_stop_mode1)
					ctrl->clock_stop_not_supported = true;

				found = true;
				break;
			}
		}

		if (!found) {
			qcom_swrm_set_slave_dev_num(bus, NULL, i);
			sdw_slave_add(bus, &id, NULL);
		}
	}

	complete(&ctrl->enumeration);
	return 0;
}

static irqreturn_t qcom_swrm_wake_irq_handler(int irq, void *dev_id)
{
	struct qcom_swrm_ctrl *ctrl = dev_id;
	int ret;

	ret = pm_runtime_get_sync(ctrl->dev);
	if (ret < 0 && ret != -EACCES) {
		dev_err_ratelimited(ctrl->dev,
				    "pm_runtime_get_sync failed in %s, ret %d\n",
				    __func__, ret);
		pm_runtime_put_noidle(ctrl->dev);
		return ret;
	}

	if (ctrl->wake_irq > 0) {
		if (!irqd_irq_disabled(irq_get_irq_data(ctrl->wake_irq)))
			disable_irq_nosync(ctrl->wake_irq);
	}

	pm_runtime_mark_last_busy(ctrl->dev);
	pm_runtime_put_autosuspend(ctrl->dev);

	return IRQ_HANDLED;
}

static irqreturn_t qcom_swrm_irq_handler(int irq, void *dev_id)
{
	struct qcom_swrm_ctrl *ctrl = dev_id;
	u32 value, intr_sts, intr_sts_masked, slave_status;
	u32 i;
	int devnum;
	int ret = IRQ_HANDLED;
	clk_prepare_enable(ctrl->hclk);

	ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_STATUS],
		       &intr_sts);
	intr_sts_masked = intr_sts & ctrl->intr_mask;

	do {
		for (i = 0; i < SWRM_INTERRUPT_MAX; i++) {
			value = intr_sts_masked & BIT(i);
			if (!value)
				continue;

			switch (value) {
			case SWRM_INTERRUPT_STATUS_SLAVE_PEND_IRQ:
				devnum = qcom_swrm_get_alert_slave_dev_num(ctrl);
				if (devnum < 0) {
					dev_err_ratelimited(ctrl->dev,
					    "no slave alert found.spurious interrupt\n");
				} else {
					sdw_handle_slave_status(&ctrl->bus, ctrl->status);
				}

				break;
			case SWRM_INTERRUPT_STATUS_NEW_SLAVE_ATTACHED:
			case SWRM_INTERRUPT_STATUS_CHANGE_ENUM_SLAVE_STATUS:
				dev_dbg_ratelimited(ctrl->dev, "SWR new slave attached\n");
				ctrl->reg_read(ctrl, SWRM_MCP_SLV_STATUS, &slave_status);
				if (ctrl->slave_status == slave_status) {
					dev_dbg(ctrl->dev, "Slave status not changed %x\n",
						slave_status);
				} else {
					qcom_swrm_get_device_status(ctrl);
					qcom_swrm_enumerate(&ctrl->bus);
					sdw_handle_slave_status(&ctrl->bus, ctrl->status);
				}
				break;
			case SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET:
				dev_err_ratelimited(ctrl->dev,
						"%s: SWR bus clsh detected\n",
						__func__);
				ctrl->intr_mask &= ~SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET;
				ctrl->reg_write(ctrl,
						ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
						ctrl->intr_mask);
				break;
			case SWRM_INTERRUPT_STATUS_RD_FIFO_OVERFLOW:
				ctrl->reg_read(ctrl,
					       ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
					       &value);
				dev_err_ratelimited(ctrl->dev,
					"%s: SWR read FIFO overflow fifo status 0x%x\n",
					__func__, value);
				break;
			case SWRM_INTERRUPT_STATUS_RD_FIFO_UNDERFLOW:
				ctrl->reg_read(ctrl,
					       ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
					       &value);
				dev_err_ratelimited(ctrl->dev,
					"%s: SWR read FIFO underflow fifo status 0x%x\n",
					__func__, value);
				break;
			case SWRM_INTERRUPT_STATUS_WR_CMD_FIFO_OVERFLOW:
				ctrl->reg_read(ctrl,
					       ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
					       &value);
				dev_err(ctrl->dev,
					"%s: SWR write FIFO overflow fifo status %x\n",
					__func__, value);
				ctrl->reg_write(ctrl, SWRM_CMD_FIFO_CMD, 0x1);
				break;
			case SWRM_INTERRUPT_STATUS_CMD_ERROR:
				ctrl->reg_read(ctrl,
					       ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
					       &value);
				dev_err_ratelimited(ctrl->dev,
					"%s: SWR CMD error, fifo status 0x%x, flushing fifo\n",
					__func__, value);
				ctrl->reg_write(ctrl, SWRM_CMD_FIFO_CMD, 0x1);
				break;
			case SWRM_INTERRUPT_STATUS_DOUT_PORT_COLLISION:
				dev_err_ratelimited(ctrl->dev,
						"%s: SWR Port collision detected\n",
						__func__);
				ctrl->intr_mask &= ~SWRM_INTERRUPT_STATUS_DOUT_PORT_COLLISION;
				ctrl->reg_write(ctrl,
						ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
						ctrl->intr_mask);
				break;
			case SWRM_INTERRUPT_STATUS_READ_EN_RD_VALID_MISMATCH:
				dev_err_ratelimited(ctrl->dev,
					"%s: SWR read enable valid mismatch\n",
					__func__);
				ctrl->intr_mask &=
					~SWRM_INTERRUPT_STATUS_READ_EN_RD_VALID_MISMATCH;
				ctrl->reg_write(ctrl,
						ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
						ctrl->intr_mask);
				break;
			case SWRM_INTERRUPT_STATUS_SPECIAL_CMD_ID_FINISHED:
				complete(&ctrl->broadcast);
				break;
			case SWRM_INTERRUPT_STATUS_BUS_RESET_FINISHED_V2:
				break;
			case SWRM_INTERRUPT_STATUS_CLK_STOP_FINISHED_V2:
				break;
			case SWRM_INTERRUPT_STATUS_EXT_CLK_STOP_WAKEUP:
				break;
			case SWRM_INTERRUPT_STATUS_CMD_IGNORED_AND_EXEC_CONTINUED:
				ctrl->reg_read(ctrl,
					       ctrl->reg_layout[SWRM_REG_CMD_FIFO_STATUS],
					       &value);
				dev_err(ctrl->dev,
					"%s: SWR CMD ignored, fifo status %x\n",
					__func__, value);

				/* Wait 3.5ms to clear */
				usleep_range(3500, 3505);
				break;
			default:
				dev_err_ratelimited(ctrl->dev,
						"%s: SWR unknown interrupt value: %d\n",
						__func__, value);
				ret = IRQ_NONE;
				break;
			}
		}
		ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CLEAR],
				intr_sts);
		ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_STATUS],
			       &intr_sts);
		intr_sts_masked = intr_sts & ctrl->intr_mask;
	} while (intr_sts_masked);

	clk_disable_unprepare(ctrl->hclk);
	return ret;
}

static bool swrm_wait_for_frame_gen_enabled(struct qcom_swrm_ctrl *ctrl)
{
	int retry = SWRM_LINK_STATUS_RETRY_CNT;
	int comp_sts;

	do {
		ctrl->reg_read(ctrl, ctrl->reg_layout[SWRM_REG_FRAME_GEN_ENABLED],
			       &comp_sts);
		if (comp_sts & SWRM_FRM_GEN_ENABLED)
			return true;

		usleep_range(500, 510);
	} while (retry--);

	dev_err(ctrl->dev, "%s: link status not %s\n", __func__,
		comp_sts & SWRM_FRM_GEN_ENABLED ? "connected" : "disconnected");

	return false;
}


static bool a14_wsa_manager(struct qcom_swrm_ctrl *ctrl)
{
	return ctrl->dev && to_platform_device(ctrl->dev)->id == 0;
}

static int a14_io_status(int ret)
{
	return ret > 0 ? -EIO : ret;
}

static int a14_wsa_frame_word(struct qcom_swrm_ctrl *ctrl, u32 *word)
{
	struct sdw_bus *bus = &ctrl->bus;

	if (!a14_wsa_manager(ctrl))
		return 0;
	if (ctrl->num_din_ports != 4 || ctrl->num_dout_ports != 9 ||
	    ctrl->nports != 13 || !ctrl->reg_layout ||
	    ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_BANK] != 0x1124 ||
	    ctrl->cols_index != 7 || ctrl->rows_index != 1 ||
	    bus->params.row != 50 || bus->params.max_dr_freq != 2 * DEFAULT_CLK_FREQ ||
	    bus->params.curr_dr_freq != 2 * DEFAULT_CLK_FREQ)
		return -EUCLEAN;
	if (bus->params.col == 16)
		*word = 0x0005000f;
	else if (bus->params.col == 2)
		*word = 0x002f0008;
	else
		return -EUCLEAN;
	return 1;
}

#define A14_FRAME_VERIFY_MASK 0x00ff07ffu
#define A14_FRAME_CHANGE_MASK 0x00ff00ffu

static int a14_frame_write_checked(struct qcom_swrm_ctrl *ctrl, unsigned int bank,
				   u32 word)
{
	u32 val = 0;
	int reg = SWRM_MCP_FRAME_CTRL_BANK_ADDR(bank);
	int ret;

	ret = a14_io_status(ctrl->reg_write(ctrl, reg, word));
	if (ret)
		return ret;
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;
	return ((val ^ word) & A14_FRAME_VERIFY_MASK) ? -EUCLEAN : 0;
}

static int a14_frame_reset_write(struct qcom_swrm_ctrl *ctrl, u32 legacy_word)
{
	u32 word = 0;
	int ret = a14_wsa_frame_word(ctrl, &word);

	if (ret < 0)
		return ret;
	if (!ret)
		return a14_io_status(ctrl->reg_write(ctrl,
					 SWRM_MCP_FRAME_CTRL_BANK_ADDR(0), legacy_word));
	ret = a14_frame_write_checked(ctrl, 0, word);
	return ret ? ret : a14_frame_write_checked(ctrl, 1, word);
}

static int a14_frame_sync(struct qcom_swrm_ctrl *ctrl, bool reset)
{
	struct sdw_bus *bus = &ctrl->bus;
	u32 word = 0, val = 0, bank, first, count;
	int ret = a14_wsa_frame_word(ctrl, &word);

	if (ret <= 0)
		return ret;
	ret = a14_io_status(ctrl->reg_read(ctrl, SWRM_MCP_STATUS, &val));
	if (ret)
		return ret;
	bank = val & SWRM_MCP_STATUS_BANK_NUM_MASK;
	if (!reset && (bus->params.curr_bank != bank ||
		       bus->params.next_bank != (bank ^ 1)))
		return -EUCLEAN;
	first = reset ? 0 : bank;
	count = reset ? 2 : 1;
	while (count--) {
		ret = a14_io_status(ctrl->reg_read(ctrl,
				SWRM_MCP_FRAME_CTRL_BANK_ADDR(first++), &val));
		if (ret)
			return ret;
		if ((val ^ word) & A14_FRAME_VERIFY_MASK)
			return -EUCLEAN;
	}
	ret = a14_io_status(ctrl->reg_read(ctrl, SWRM_MCP_STATUS, &val));
	if (ret)
		return ret;
	if ((val & SWRM_MCP_STATUS_BANK_NUM_MASK) != bank)
		return -EUCLEAN;
	if (reset) {
		bus->params.curr_bank = bank;
		bus->params.next_bank = bank ^ 1;
	}
	return 0;
}

static int qcom_swrm_init(struct qcom_swrm_ctrl *ctrl)
{
	u32 val;
	int ret;

	/* Clear Rows and Cols */
	val = FIELD_PREP(SWRM_MCP_FRAME_CTRL_BANK_ROW_CTRL_BMSK, ctrl->rows_index);
	val |= FIELD_PREP(SWRM_MCP_FRAME_CTRL_BANK_COL_CTRL_BMSK, ctrl->cols_index);

	ret = a14_io_status(reset_control_reset(ctrl->audio_cgcr));
	if (ret && a14_wsa_manager(ctrl))
		return ret;

	ret = a14_frame_reset_write(ctrl, val);
	if (ret)
		return ret;

	/* Enable Auto enumeration */
	ctrl->reg_write(ctrl, SWRM_ENUMERATOR_CFG_ADDR, 1);

	ctrl->intr_mask = SWRM_INTERRUPT_STATUS_RMSK;
	/* Mask soundwire interrupts */
	if (ctrl->version < SWRM_VERSION_2_0_0)
		ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_MASK_ADDR],
				SWRM_INTERRUPT_STATUS_RMSK);

	/* Configure No pings */
	ctrl->reg_read(ctrl, SWRM_MCP_CFG_ADDR, &val);
	u32p_replace_bits(&val, SWRM_DEF_CMD_NO_PINGS, SWRM_MCP_CFG_MAX_NUM_OF_CMD_NO_PINGS_BMSK);
	ctrl->reg_write(ctrl, SWRM_MCP_CFG_ADDR, val);

	if (ctrl->version == SWRM_VERSION_1_7_0) {
		ctrl->reg_write(ctrl, SWRM_LINK_MANAGER_EE, ctrl->ee);
		ctrl->reg_write(ctrl, SWRM_MCP_BUS_CTRL,
				SWRM_MCP_BUS_CLK_START << ctrl->ee);
	} else if (ctrl->version >= SWRM_VERSION_2_0_0) {
		ctrl->reg_write(ctrl, SWRM_LINK_MANAGER_EE, ctrl->ee);
		ctrl->reg_write(ctrl, SWRM_V2_0_CLK_CTRL +
				((int)ctrl->ee - SWRM_EE_CPU) * SWRM_V2_REG_EE_STRIDE,
				SWRM_V2_0_CLK_CTRL_CLK_START);
	} else {
		ctrl->reg_write(ctrl, SWRM_MCP_BUS_CTRL, SWRM_MCP_BUS_CLK_START);
	}

	/* Configure number of retries of a read/write cmd */
	if (ctrl->version >= SWRM_VERSION_1_5_1) {
		ctrl->reg_write(ctrl, SWRM_CMD_FIFO_CFG_ADDR,
				SWRM_RD_WR_CMD_RETRIES |
				SWRM_CONTINUE_EXEC_ON_CMD_IGNORE);
	} else {
		ctrl->reg_write(ctrl, SWRM_CMD_FIFO_CFG_ADDR,
				SWRM_RD_WR_CMD_RETRIES);
	}

	/* COMP Enable */
	ctrl->reg_write(ctrl, SWRM_COMP_CFG_ADDR, SWRM_COMP_CFG_ENABLE_MSK);

	/* Set IRQ to PULSE */
	ctrl->reg_write(ctrl, SWRM_COMP_CFG_ADDR,
			SWRM_COMP_CFG_IRQ_LEVEL_OR_PULSE_MSK);

	ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CLEAR],
			0xFFFFFFFF);

	/* enable CPU IRQs for the selected EE window */
	ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
			SWRM_INTERRUPT_STATUS_RMSK);

	/* Set IRQ to PULSE */
	ctrl->reg_write(ctrl, SWRM_COMP_CFG_ADDR,
			SWRM_COMP_CFG_IRQ_LEVEL_OR_PULSE_MSK |
			SWRM_COMP_CFG_ENABLE_MSK);

	if (!swrm_wait_for_frame_gen_enabled(ctrl) && a14_wsa_manager(ctrl))
		return -ETIMEDOUT;
	ctrl->slave_status = 0;
	ret = a14_io_status(ctrl->reg_read(ctrl, SWRM_COMP_PARAMS, &val));
	if (ret)
		return ret;

	if (ctrl->version >= SWRM_VERSION_3_1_0)
		ctrl->wr_fifo_depth = FIELD_GET(SWRM_V3_COMP_PARAMS_WR_FIFO_DEPTH, val);
	else
		ctrl->wr_fifo_depth = FIELD_GET(SWRM_COMP_PARAMS_WR_FIFO_DEPTH, val);

	return 0;
}

static int qcom_swrm_read_prop(struct sdw_bus *bus)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);

	if (ctrl->version >= SWRM_VERSION_2_0_0) {
		bus->multi_link = true;
		bus->hw_sync_min_links = 3;
	}

	return 0;
}

static enum sdw_command_response qcom_swrm_xfer_msg(struct sdw_bus *bus,
						    struct sdw_msg *msg)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	int ret, i, len;

	if (msg->page) {
		if (ctrl->page1_cache[msg->dev_num] != msg->addr_page1) {
			ret = qcom_swrm_cmd_fifo_wr_cmd(ctrl, msg->addr_page1,
							msg->dev_num,
							SDW_SCP_ADDRPAGE1);
			if (ret)
				return ret;

			ctrl->page1_cache[msg->dev_num] = msg->addr_page1;
		}

		if (ctrl->page2_cache[msg->dev_num] != msg->addr_page2) {
			ret = qcom_swrm_cmd_fifo_wr_cmd(ctrl, msg->addr_page2,
							msg->dev_num,
							SDW_SCP_ADDRPAGE2);
			if (ret)
				return ret;

			ctrl->page2_cache[msg->dev_num] = msg->addr_page2;
		}
	}

	if (msg->flags == SDW_MSG_FLAG_READ) {
		for (i = 0; i < msg->len;) {
			len = min(msg->len - i, QCOM_SWRM_MAX_RD_LEN);

			ret = qcom_swrm_cmd_fifo_rd_cmd(ctrl, msg->dev_num,
							msg->addr + i, len,
						       &msg->buf[i]);
			if (ret)
				return ret;

			i = i + len;
		}
	} else if (msg->flags == SDW_MSG_FLAG_WRITE) {
		for (i = 0; i < msg->len; i++) {
			ret = qcom_swrm_cmd_fifo_wr_cmd(ctrl, msg->buf[i],
							msg->dev_num,
						       msg->addr + i);
			if (ret)
				return ret;
		}
	}

	return SDW_CMD_OK;
}

static int qcom_swrm_pre_bank_switch(struct sdw_bus *bus)
{
	u32 reg = SWRM_MCP_FRAME_CTRL_BANK_ADDR(bus->params.next_bank);
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	u32 val;

	int ret;

	if (a14_wsa_manager(ctrl))
		return -EUCLEAN;
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;

	u32p_replace_bits(&val, ctrl->cols_index, SWRM_MCP_FRAME_CTRL_BANK_COL_CTRL_BMSK);
	u32p_replace_bits(&val, ctrl->rows_index, SWRM_MCP_FRAME_CTRL_BANK_ROW_CTRL_BMSK);

	return ctrl->reg_write(ctrl, reg, val);
}


static int a14_frame_select_cols(struct sdw_bus *bus,
				struct sdw_stream_runtime *stream,
				enum sdw_bank_switch_phase phase,
				unsigned int *cols)
{
	struct sdw_master_runtime *m_rt;
	unsigned int found = 0, count = 0, selected;

	if (!stream || !cols || (unsigned int)phase > SDW_BANK_DEPREPARE ||
	    stream->m_rt_count < 1 || stream->m_rt_count > 64 ||
	    (bus->multi_link && stream->m_rt_count >= bus->hw_sync_min_links) ||
	    (unsigned int)bus->params.curr_bank > SDW_BANK1 ||
	    bus->params.next_bank != (bus->params.curr_bank ^ 1))
		return -EUCLEAN;
	selected = phase <= SDW_BANK_ENABLE ? 16 : 2;
	list_for_each_entry(m_rt, &bus->m_rt_list, bus_node) {
		enum sdw_stream_state state;

		if (++count > 64 || m_rt->bus != bus || !m_rt->stream)
			return -EUCLEAN;
		state = m_rt->stream->state;
		if (state < SDW_STREAM_ALLOCATED || state > SDW_STREAM_DEPREPARED)
			return -EUCLEAN;
		if (m_rt->stream != stream) {
			if (state == SDW_STREAM_PREPARED || state == SDW_STREAM_ENABLED)
				selected = 16;
			continue;
		}
		if (++found != 1)
			return -EUCLEAN;
		switch (phase) {
		case SDW_BANK_PREPARE:
			if (state != SDW_STREAM_CONFIGURED && state != SDW_STREAM_DISABLED &&
			    state != SDW_STREAM_DEPREPARED)
				return -EUCLEAN;
			break;
		case SDW_BANK_ENABLE:
			if (state != SDW_STREAM_PREPARED && state != SDW_STREAM_DISABLED)
				return -EUCLEAN;
			break;
		case SDW_BANK_DISABLE:
			if (state != SDW_STREAM_DISABLED)
				return -EUCLEAN;
			break;
		case SDW_BANK_DEPREPARE:
			if (state != SDW_STREAM_DEPREPARED)
				return -EUCLEAN;
			break;
		}
	}
	if (found != 1)
		return -EUCLEAN;
	*cols = selected;
	return 0;
}

static int a14_native_frame_phase(struct sdw_bus *bus,
				  struct sdw_stream_runtime *stream,
				  enum sdw_bank_switch_phase phase,
				  unsigned int *cols)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	unsigned int selected, port, bank = bus->params.next_bank;
	u32 word = 0, val = 0;
	int ret, reg;

	ret = a14_wsa_frame_word(ctrl, &word);
	if (ret < 0)
		return ret;
	if (!ret)
		return qcom_swrm_pre_bank_switch(bus);
	ret = a14_frame_select_cols(bus, stream, phase, &selected);
	if (ret)
		return ret;
	if (selected == 2) {
		for (port = 1; port <= ctrl->nports; port++) {
			reg = SWRM_DPn_PORT_CTRL_BANK(
				ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_BANK], port, bank);
			ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
			if (ret)
				return ret;
			if (val & 0xff000000u) {
				selected = 16;
				break;
			}
		}
	}
	reg = SWRM_MCP_FRAME_CTRL_BANK_ADDR(bank);
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;
	if (val & 0x700)
		return -EUCLEAN;
	word = (val & ~A14_FRAME_CHANGE_MASK) |
	       (selected == 2 ? 0x002f0008 : 0x0005000f);
	ret = a14_frame_write_checked(ctrl, bank, word);
	if (ret)
		return ret;
	*cols = selected;
	return 0;
}

static int qcom_swrm_port_params(struct sdw_bus *bus,
				 struct sdw_port_params *p_params,
				 unsigned int bank)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	u32 offset = ctrl->reg_layout[SWRM_OFFSET_DP_BLOCK_CTRL_1];

	return ctrl->reg_write(ctrl, SWRM_DPn_BLOCK_CTRL_1(offset, p_params->num),
				p_params->bps - 1);
}


static int a14_wsa_vi_base_word(struct qcom_swrm_ctrl *ctrl,
				 unsigned int port, unsigned int bank, u32 *word)
{
	struct qcom_swrm_port_config *pcfg;
	unsigned int off1;
	u32 frame_word = 0;
	int ret;

	if (!a14_wsa_manager(ctrl) || (port != 10 && port != 11))
		return 0;
	ret = a14_wsa_frame_word(ctrl, &frame_word);
	if (ret != 1 || bank > 1 || !ctrl->pconfig)
		return -EUCLEAN;
	pcfg = &ctrl->pconfig[port];
	off1 = port == 10 ? 6 : 13;
	if (pcfg->si != 15 || pcfg->off1 != off1 ||
	    pcfg->off2 != 0xff || pcfg->bp_mode != 1 ||
	    pcfg->word_length != SWR_INVALID_PARAM)
		return -EUCLEAN;
	*word = (off1 << SWRM_DP_PORT_CTRL_OFFSET1_SHFT) | pcfg->si;
	return 1;
}

static int a14_vi_bank_phase(struct qcom_swrm_ctrl *ctrl,
			     const struct sdw_enable_ch *ch,
			     unsigned int bank, int reg)
{
	struct sdw_master_runtime *m_rt;
	struct sdw_port_runtime *p_rt;
	enum sdw_stream_state state = SDW_STREAM_RELEASED;
	unsigned int found = 0, n = 0;
	u32 word = 0, val = 0;
	int ret;

	ret = a14_wsa_vi_base_word(ctrl, ch->port_num, bank, &word);
	if (ret <= 0)
		return ret;
	if (ch->ch_mask != 3)
		return -EUCLEAN;
	list_for_each_entry(m_rt, &ctrl->bus.m_rt_list, bus_node) {
		unsigned int ports = 0;

		if (++n > 64 || m_rt->bus != &ctrl->bus || !m_rt->stream)
			return -EUCLEAN;
		list_for_each_entry(p_rt, &m_rt->port_list, port_node) {
			if (++ports > 32)
				return -EUCLEAN;
			if (p_rt->num != ch->port_num)
				continue;
			if (++found != 1 || p_rt->ch_mask != 3)
				return -EUCLEAN;
			state = m_rt->stream->state;
		}
	}
	if (found != 1)
		return -EUCLEAN;
	if (ch->enable) {
		if (state != SDW_STREAM_PREPARED && state != SDW_STREAM_ENABLED &&
		    state != SDW_STREAM_DISABLED)
			return -EUCLEAN;
		word |= 0x03000000u;
	} else if (state == SDW_STREAM_DISABLED) {
		word |= 0x00ff0000u;
	} else if (state != SDW_STREAM_ENABLED) {
		return -EUCLEAN;
	}
	ret = a14_io_status(ctrl->reg_write(ctrl, reg, word));
	if (ret)
		return ret;
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;
	return val == word ? 1 : -EUCLEAN;
}

static int qcom_swrm_transport_params(struct sdw_bus *bus,
				      struct sdw_transport_params *params,
				      enum sdw_reg_bank bank)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	struct qcom_swrm_port_config *pcfg;
	u32 value, vi_word = 0, readback = 0;
	int reg, offset = ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_BANK];
	int ret, vi;

	if (!params->port_num || params->port_num > ctrl->nports || bank > 1)
		return -EINVAL;
	vi = a14_wsa_vi_base_word(ctrl, params->port_num, bank, &vi_word);
	if (vi < 0)
		return vi;
	reg = SWRM_DPn_PORT_CTRL_BANK(offset, params->port_num, bank);

	pcfg = &ctrl->pconfig[params->port_num];

	value = pcfg->off1 << SWRM_DP_PORT_CTRL_OFFSET1_SHFT;
	value |= pcfg->off2 << SWRM_DP_PORT_CTRL_OFFSET2_SHFT;
	value |= pcfg->si & 0xff;
	if (vi)
		value = vi_word;
	ret = a14_io_status(ctrl->reg_write(ctrl, reg, value));
	if (ret)
		goto err;
	if (vi) {
		ret = a14_io_status(ctrl->reg_read(ctrl, reg, &readback));
		if (ret)
			goto err;
		if ((readback & 0x00ffffffu) != value)
			return -EIO;
	}

	if (pcfg->si > 0xff) {
		offset = ctrl->reg_layout[SWRM_OFFSET_DP_SAMPLECTRL2_BANK];
		value = (pcfg->si >> 8) & 0xff;
		reg = SWRM_DPn_SAMPLECTRL2_BANK(offset, params->port_num, bank);

		ret = ctrl->reg_write(ctrl, reg, value);
		if (ret)
			goto err;
	}

	if (pcfg->lane_control != SWR_INVALID_PARAM) {
		offset = ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_2_BANK];
		reg = SWRM_DPn_PORT_CTRL_2_BANK(offset, params->port_num, bank);

		value = pcfg->lane_control;
		ret = ctrl->reg_write(ctrl, reg, value);
		if (ret)
			goto err;
	}

	if (pcfg->blk_group_count != SWR_INVALID_PARAM) {
		offset = ctrl->reg_layout[SWRM_OFFSET_DP_BLOCK_CTRL2_BANK];

		reg = SWRM_DPn_BLOCK_CTRL2_BANK(offset, params->port_num, bank);

		value = pcfg->blk_group_count;
		ret = ctrl->reg_write(ctrl, reg, value);
		if (ret)
			goto err;
	}

	offset = ctrl->reg_layout[SWRM_OFFSET_DP_PORT_HCTRL_BANK];
	reg = SWRM_DPn_PORT_HCTRL_BANK(offset, params->port_num, bank);

	if (pcfg->hstart != SWR_INVALID_PARAM && pcfg->hstop != SWR_INVALID_PARAM) {
		value = (pcfg->hstop << 4) | pcfg->hstart;
		ret = ctrl->reg_write(ctrl, reg, value);
	} else {
		value = (SWR_HSTOP_MAX_VAL << 4) | SWR_HSTART_MIN_VAL;
		ret = ctrl->reg_write(ctrl, reg, value);
	}

	if (ret)
		goto err;

	if (pcfg->bp_mode != SWR_INVALID_PARAM) {
		offset = ctrl->reg_layout[SWRM_OFFSET_DP_BLOCK_CTRL3_BANK];
		reg = SWRM_DPn_BLOCK_CTRL3_BANK(offset, params->port_num, bank);
		ret = ctrl->reg_write(ctrl, reg, pcfg->bp_mode);
	}

err:
	return ret;
}

static int qcom_swrm_port_enable(struct sdw_bus *bus,
				 struct sdw_enable_ch *enable_ch,
				 unsigned int bank)
{
	u32 reg;
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	u32 val;
	u32 offset = ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_BANK];
	int ret;

	if (!enable_ch->port_num || enable_ch->port_num > ctrl->nports || bank > 1)
		return -EINVAL;
	reg = SWRM_DPn_PORT_CTRL_BANK(offset, enable_ch->port_num, bank);
	ret = a14_vi_bank_phase(ctrl, enable_ch, bank, reg);
	if (ret)
		return ret < 0 ? ret : 0;
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;

	if (enable_ch->enable)
		val |= (enable_ch->ch_mask << SWRM_DP_PORT_CTRL_EN_CHAN_SHFT);
	else
		val &= ~(0xff << SWRM_DP_PORT_CTRL_EN_CHAN_SHFT);

	return ctrl->reg_write(ctrl, reg, val);
}

static const struct sdw_master_port_ops qcom_swrm_port_ops = {
	.dpn_set_port_params = qcom_swrm_port_params,
	.dpn_set_port_transport_params = qcom_swrm_transport_params,
	.dpn_port_enable_ch = qcom_swrm_port_enable,
};

static const struct sdw_master_ops qcom_swrm_ops = {
	.read_prop = qcom_swrm_read_prop,
	.xfer_msg = qcom_swrm_xfer_msg,
	.pre_bank_switch = qcom_swrm_pre_bank_switch,
	.pre_bank_switch_phase = a14_native_frame_phase,
};

static int qcom_swrm_compute_params(struct sdw_bus *bus, struct sdw_stream_runtime *stream)
{
	struct qcom_swrm_ctrl *ctrl = to_qcom_sdw(bus);
	struct sdw_master_runtime *m_rt;
	struct sdw_slave_runtime *s_rt;
	struct sdw_port_runtime *p_rt;
	struct qcom_swrm_port_config *pcfg;
	struct sdw_slave *slave;
	unsigned int m_port;
	int i = 1;

	list_for_each_entry(m_rt, &bus->m_rt_list, bus_node) {
		list_for_each_entry(p_rt, &m_rt->port_list, port_node) {
			pcfg = &ctrl->pconfig[p_rt->num];
			p_rt->transport_params.port_num = p_rt->num;
			if (pcfg->word_length != SWR_INVALID_PARAM) {
				sdw_fill_port_params(&p_rt->port_params,
					     p_rt->num,  pcfg->word_length + 1,
					     SDW_PORT_FLOW_MODE_ISOCH,
					     SDW_PORT_DATA_MODE_NORMAL);
			}

		}

		list_for_each_entry(s_rt, &m_rt->slave_rt_list, m_rt_node) {
			slave = s_rt->slave;
			list_for_each_entry(p_rt, &s_rt->port_list, port_node) {
				m_port = slave->m_port_map[p_rt->num];
				/* port config starts at offset 0 so -1 from actual port number */
				if (m_port)
					pcfg = &ctrl->pconfig[m_port];
				else
					pcfg = &ctrl->pconfig[i];
				p_rt->transport_params.port_num = p_rt->num;
				p_rt->transport_params.sample_interval =
					pcfg->si + 1;
				p_rt->transport_params.offset1 = pcfg->off1;
				p_rt->transport_params.offset2 = pcfg->off2;
				p_rt->transport_params.blk_pkg_mode = pcfg->bp_mode;
				p_rt->transport_params.blk_grp_ctrl = pcfg->blk_group_count;

				p_rt->transport_params.hstart = pcfg->hstart;
				p_rt->transport_params.hstop = pcfg->hstop;
				p_rt->transport_params.lane_ctrl = pcfg->lane_control;
				if (a14_wsa_manager(ctrl) && s_rt->direction == SDW_DATA_DIR_TX &&
				    p_rt->num == 6 && m_port == 13) {
					if (slave->id.mfg_id != 0x217 ||
					    slave->id.part_id != 0x204 || slave->id.unique_id > 1)
						return -EUCLEAN;
					p_rt->transport_params.offset1 = 25 * slave->id.unique_id;
					p_rt->transport_params.lane_ctrl = 0;
				}
				if (pcfg->word_length != SWR_INVALID_PARAM) {
					sdw_fill_port_params(&p_rt->port_params,
						     p_rt->num,
						     pcfg->word_length + 1,
						     SDW_PORT_FLOW_MODE_ISOCH,
						     SDW_PORT_DATA_MODE_NORMAL);
				}
				i++;
			}
		}
	}

	return 0;
}

static u32 qcom_swrm_freq_tbl[MAX_FREQ_NUM] = {
	DEFAULT_CLK_FREQ,
};

static int qcom_swrm_stream_remove(struct qcom_swrm_ctrl *ctrl,
				  struct sdw_stream_runtime *stream)
{
	struct sdw_master_runtime *m_rt;
	struct sdw_port_runtime *p_rt;
	guard(mutex)(&ctrl->port_lock);

	list_for_each_entry(m_rt, &stream->master_list, stream_node) {
		if (m_rt->bus != &ctrl->bus)
			continue;
		list_for_each_entry(p_rt, &m_rt->port_list, port_node)
			clear_bit(p_rt->num, &ctrl->port_mask);
	}

	return sdw_stream_remove_master(&ctrl->bus, stream);
}

static int qcom_swrm_stream_alloc_ports(struct qcom_swrm_ctrl *ctrl,
					struct sdw_stream_runtime *stream,
				       struct snd_pcm_hw_params *params,
				       int direction)
{
	struct sdw_stream_config sconfig;
	struct sdw_master_runtime *m_rt;
	struct sdw_slave_runtime *s_rt;
	struct sdw_port_runtime *p_rt;
	struct sdw_slave *slave;
	unsigned long port_mask, owned = 0;
	unsigned int maxport = ctrl->nports;
	unsigned int pn, i, nports = 0;
	int ret;
	struct sdw_port_config *pconfig __free(kfree) = kzalloc_objs(*pconfig,
								     ctrl->nports);
	if (!pconfig)
		return -ENOMEM;

	if (direction == SNDRV_PCM_STREAM_CAPTURE)
		sconfig.direction = SDW_DATA_DIR_TX;
	else
		sconfig.direction = SDW_DATA_DIR_RX;

	/* hw parameters will be ignored as we only support PDM */
	sconfig.ch_count = 1;
	sconfig.frame_rate = params_rate(params);
	sconfig.type = stream->type;
	sconfig.bps = 1;

	guard(mutex)(&ctrl->port_lock);
	list_for_each_entry(m_rt, &stream->master_list, stream_node) {
		if (m_rt->bus != &ctrl->bus)
			continue;
		list_for_each_entry(p_rt, &m_rt->port_list, port_node) {
			if (!p_rt->num || p_rt->num > maxport)
				return -EUCLEAN;
			set_bit(p_rt->num, &owned);
		}
	}
	port_mask = ctrl->port_mask & ~owned;

	list_for_each_entry(m_rt, &stream->master_list, stream_node) {
		/*
		 * For streams with multiple masters:
		 * Allocate ports only for devices connected to this master.
		 * Such devices will have ports allocated by their own master
		 * and its qcom_swrm_stream_alloc_ports() call.
		 */
		if (m_rt->bus != &ctrl->bus)
			continue;

		list_for_each_entry(s_rt, &m_rt->slave_rt_list, m_rt_node) {
			slave = s_rt->slave;
			list_for_each_entry(p_rt, &s_rt->port_list, port_node) {
				pn = slave->m_port_map[p_rt->num];
				if (pn > maxport)
					return -EINVAL;
				if (!pn)
					pn = find_first_zero_bit(&port_mask, maxport + 1);
				if (!pn || pn > maxport ||
				    (test_bit(pn, &ctrl->port_mask) && !test_bit(pn, &owned))) {
					dev_err(ctrl->dev, "SoundWire port unavailable: %u\n", pn);
					return -EBUSY;
				}
				set_bit(pn, &port_mask);
				/* Slaves can share one master port at distinct offsets. */
				pconfig[pn - 1].num = pn;
				pconfig[pn - 1].ch_mask |= p_rt->ch_mask;
			}
		}
	}

	for (i = 0; i < maxport; i++) {
		if (pconfig[i].num)
			pconfig[nports++] = pconfig[i];
	}

	ret = sdw_stream_add_master(&ctrl->bus, &sconfig, pconfig, nports, stream);
	if (!ret)
		ctrl->port_mask = port_mask;
	else
		dev_err_ratelimited(ctrl->dev, "SoundWire master parameters failed: %d\n", ret);

	return ret;
}

static int qcom_swrm_hw_params(struct snd_pcm_substream *substream,
			       struct snd_pcm_hw_params *params,
			      struct snd_soc_dai *dai)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);
	struct sdw_stream_runtime *sruntime = ctrl->sruntime[dai->id];
	if (!sruntime)
		return -EINVAL;

	return qcom_swrm_stream_alloc_ports(ctrl, sruntime, params, substream->stream);
}

static int qcom_swrm_hw_free(struct snd_pcm_substream *substream,
			     struct snd_soc_dai *dai)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);
	struct sdw_stream_runtime *sruntime = ctrl->sruntime[dai->id];

	if (!sruntime)
		return 0;

	return qcom_swrm_stream_remove(ctrl, sruntime);
}

static int qcom_swrm_set_sdw_stream(struct snd_soc_dai *dai,
				    void *stream, int direction)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);

	ctrl->sruntime[dai->id] = stream;

	return 0;
}

static void *qcom_swrm_get_sdw_stream(struct snd_soc_dai *dai, int direction)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);

	return ctrl->sruntime[dai->id];
}

static int qcom_swrm_startup(struct snd_pcm_substream *substream,
			     struct snd_soc_dai *dai)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);
	int ret;

	ret = pm_runtime_get_sync(ctrl->dev);
	if (ret < 0 && ret != -EACCES) {
		dev_err_ratelimited(ctrl->dev,
				    "pm_runtime_get_sync failed in %s, ret %d\n",
				    __func__, ret);
		pm_runtime_put_noidle(ctrl->dev);
		return ret;
	}

	return 0;
}

static void qcom_swrm_shutdown(struct snd_pcm_substream *substream,
			       struct snd_soc_dai *dai)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dai->dev);

	swrm_wait_for_wr_fifo_done(ctrl);
	pm_runtime_mark_last_busy(ctrl->dev);
	pm_runtime_put_autosuspend(ctrl->dev);

}

static const struct snd_soc_dai_ops qcom_swrm_pdm_dai_ops = {
	.hw_params = qcom_swrm_hw_params,
	.hw_free = qcom_swrm_hw_free,
	.startup = qcom_swrm_startup,
	.shutdown = qcom_swrm_shutdown,
	.set_stream = qcom_swrm_set_sdw_stream,
	.get_stream = qcom_swrm_get_sdw_stream,
};

static const struct snd_soc_component_driver qcom_swrm_dai_component = {
	.name = "a14-soundwire",
};

/* Speaker feedback shares the playback link's WSA controller and clock. */
#define A14_WSA_VI_PORT		5
#define A14_WSA_VI_RATE		8000

static struct sdw_slave *a14_wsa_swr_amp(struct snd_soc_pcm_runtime *rtd, int index)
{
	return dev_to_sdw_dev(snd_soc_rtd_to_codec(rtd, index)->dev);
}

static void a14_swr_vi_release(struct snd_soc_pcm_runtime *rtd,
				struct qcom_swrm_ctrl *ctrl,
				struct sdw_stream_runtime *stream, unsigned int added, bool owned)
{
	unsigned int i;

	for (i = 0; i < added; i++) {
		struct sdw_slave *amp = a14_wsa_swr_amp(rtd, i);

		sdw_stream_remove_slave(amp, stream);
		if (owned)
			clear_bit(amp->m_port_map[A14_WSA_VI_PORT], &ctrl->port_mask);
	}
	if (!list_empty(&stream->master_list))
		sdw_stream_remove_master(&ctrl->bus, stream);
	sdw_release_stream(stream);
}

int a14_swr_speaker_vi_start(struct snd_soc_pcm_runtime *rtd,
			     struct sdw_stream_runtime **vi)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(snd_soc_rtd_to_codec(rtd, 2)->dev);
	struct sdw_stream_config config = {
		.frame_rate = A14_WSA_VI_RATE,
		.ch_count = 2,
		.bps = 1,
		.direction = SDW_DATA_DIR_TX,
		.type = SDW_STREAM_PDM,
	};
	const struct sdw_port_config sense = { .num = A14_WSA_VI_PORT, .ch_mask = 0x3 };
	struct sdw_port_config master_ports[2];
	struct sdw_stream_runtime *stream;
	int i, ret;

	if (*vi)
		return 0;

	guard(mutex)(&ctrl->port_lock);
	for (i = 0; i < ARRAY_SIZE(master_ports); i++) {
		struct sdw_slave *amp = a14_wsa_swr_amp(rtd, i);
		unsigned int port = amp->m_port_map[A14_WSA_VI_PORT];

		if (amp->bus != &ctrl->bus || !amp->dev_num ||
		    amp->status == SDW_SLAVE_UNATTACHED)
			return -ENXIO;
		if (port <= ctrl->num_dout_ports || port > ctrl->nports ||
		    (i && port == master_ports[0].num))
			return -EINVAL;
		if (test_bit(port, &ctrl->port_mask))
			return -EBUSY;
		master_ports[i] = (struct sdw_port_config){ .num = port, .ch_mask = 0x3 };
	}

	stream = sdw_alloc_stream("A14 WSA VI", SDW_STREAM_PDM);
	if (!stream)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(master_ports); i++) {
		ret = sdw_stream_add_slave(a14_wsa_swr_amp(rtd, i), &config, &sense, 1, stream);
		if (ret)
			goto release;
	}
	config.ch_count = 4;
	ret = sdw_stream_add_master(&ctrl->bus, &config, master_ports, 2, stream);
	if (ret)
		goto release;
	ret = sdw_prepare_stream(stream);
	if (ret)
		goto release;
	ret = sdw_enable_stream(stream);
	if (ret) {
		sdw_deprepare_stream(stream);
		goto release;
	}
	for (i = 0; i < ARRAY_SIZE(master_ports); i++)
		set_bit(master_ports[i].num, &ctrl->port_mask);
	*vi = stream;
	return 0;

release:
	a14_swr_vi_release(rtd, ctrl, stream, i, false);
	return ret;
}

void a14_swr_speaker_vi_stop(struct snd_soc_pcm_runtime *rtd,
			      struct sdw_stream_runtime **vi)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(snd_soc_rtd_to_codec(rtd, 2)->dev);
	struct sdw_stream_runtime *stream = *vi;

	if (!stream)
		return;

	guard(mutex)(&ctrl->port_lock);
	sdw_disable_stream(stream);
	sdw_deprepare_stream(stream);
	a14_swr_vi_release(rtd, ctrl, stream, 2, true);
	*vi = NULL;
}


#define A14_WSA_CPS_PORT 6
#define A14_WSA_CPS_MASTER 13

static int a14_cps_geometry(struct qcom_swrm_ctrl *ctrl)
{
	struct qcom_swrm_port_config *p;
	u32 frame_word;

	if (!ctrl || a14_wsa_frame_word(ctrl, &frame_word) != 1 ||
	    !ctrl->pconfig)
		return -EUCLEAN;
	p = &ctrl->pconfig[A14_WSA_CPS_MASTER];
	if (p->si != 0x31f || p->word_length != 24 ||
	    p->off1 != 0 || p->off2 != 0xff || p->bp_mode != 0 ||
	    p->hstart != 15 || p->hstop != 15)
		return -EUCLEAN;
	return 0;
}

static int a14_cps_readback(struct qcom_swrm_ctrl *ctrl,
			    struct sdw_slave *amp, unsigned int index)
{
	struct qcom_swrm_port_config *p = &ctrl->pconfig[A14_WSA_CPS_MASTER];
	unsigned int base, bank = ctrl->bus.params.curr_bank;
	const unsigned int port = A14_WSA_CPS_PORT;
	int ret, i;
	unsigned int regs[4], values[4];

	if (bank > 1 || index > 1)
		return -EUCLEAN;
	base = bank ? SDW_DPN_SAMPLECTRL1_B1(port) : SDW_DPN_SAMPLECTRL1_B0(port);
	regs[0] = base;
	regs[1] = base + 1;
	regs[2] = base + 2;
	regs[3] = base + 4;
	values[0] = p->si & 0xff;
	values[1] = p->si >> 8;
	values[2] = 25 * index;
	values[3] = (p->hstart << 4) | p->hstop;
	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = sdw_read_no_pm(amp, regs[i]);
		if (ret < 0)
			return ret;
		if (ret != values[i]) {
			dev_err(&amp->dev, "CPS register %#x: got %#x expected %#x\n",
				regs[i], ret, values[i]);
			return -EIO;
		}
	}
	return 0;
}


static int a14_feedback_manager_check(struct qcom_swrm_ctrl *ctrl,
				      unsigned int port, unsigned int bank)
{
	struct qcom_swrm_port_config *p = &ctrl->pconfig[port];
	unsigned int reg, offset = ctrl->reg_layout[SWRM_OFFSET_DP_PORT_CTRL_BANK];
	u32 expected, val;
	int ret;

	if (port == A14_WSA_CPS_MASTER)
		expected = p->off1 << 8 | p->off2 << 16 | (p->si & 0xff);
	else {
		ret = a14_wsa_vi_base_word(ctrl, port, bank, &expected);
		if (ret != 1)
			return ret < 0 ? ret : -EUCLEAN;
	}
	expected |= 3u << 24;
	reg = SWRM_DPn_PORT_CTRL_BANK(offset, port, bank);
	ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
	if (ret)
		return ret;
	if (val != expected)
		return -EUCLEAN;
	if (p->si > 0xff) {
		offset = ctrl->reg_layout[SWRM_OFFSET_DP_SAMPLECTRL2_BANK];
		reg = SWRM_DPn_SAMPLECTRL2_BANK(offset, port, bank);
		ret = a14_io_status(ctrl->reg_read(ctrl, reg, &val));
		if (ret)
			return ret;
		if ((val & 0xff) != (p->si >> 8))
			return -EUCLEAN;
	}
	return 0;
}

static int a14_feedback_slave_check(struct sdw_slave *amp, unsigned int bank,
				    unsigned int port, unsigned int expected)
{
	unsigned int reg = bank ? SDW_DPN_CHANNELEN_B1(port) : SDW_DPN_CHANNELEN_B0(port);
	int ret = sdw_read_no_pm(amp, reg);

	return ret < 0 ? ret : ret == expected ? 0 : -EUCLEAN;
}

int a14_swr_speaker_feedback_validate(struct snd_soc_pcm_runtime *rtd,
				    struct sdw_stream_runtime *vi,
				    struct sdw_stream_runtime *cps)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(snd_soc_rtd_to_codec(rtd, 2)->dev);
	unsigned int bank, i, port;
	u32 hw_bank;
	int ret;

	if (!vi || !cps || vi == cps || !ctrl)
		return -EINVAL;
	guard(mutex)(&ctrl->bus.bus_lock);
	ret = a14_cps_geometry(ctrl);
	if (ret)
		return ret;
	if (vi->state != SDW_STREAM_ENABLED || vi->type != SDW_STREAM_PDM ||
	    vi->params.rate != 8000 || vi->params.ch_count != 4 || vi->params.bps != 1 ||
	    cps->state != SDW_STREAM_ENABLED || cps->type != SDW_STREAM_PCM ||
	    cps->params.rate != 24000 || cps->params.ch_count != 2 || cps->params.bps != 25)
		return -EUCLEAN;
	bank = ctrl->bus.params.curr_bank;
	if (bank > 1)
		return -EUCLEAN;
	ret = a14_io_status(ctrl->reg_read(ctrl, SWRM_MCP_STATUS, &hw_bank));
	if (ret)
		return ret;
	if ((hw_bank & SWRM_MCP_STATUS_BANK_NUM_MASK) != bank)
		return -EUCLEAN;
	for (i = 0; i < 2; i++) {
		struct sdw_slave *amp = a14_wsa_swr_amp(rtd, i);
		unsigned int base;

		if (amp->bus != &ctrl->bus || !amp->dev_num ||
		    (amp->status != SDW_SLAVE_ATTACHED && amp->status != SDW_SLAVE_ALERT))
			return -ENXIO;
		port = 10 + i;
		if (amp->id.unique_id != i || amp->m_port_map[A14_WSA_VI_PORT] != port ||
		    amp->m_port_map[A14_WSA_CPS_PORT] != A14_WSA_CPS_MASTER)
			return -EUCLEAN;
		ret = a14_feedback_manager_check(ctrl, port, bank);
		if (ret)
			return ret;
		ret = a14_feedback_slave_check(amp, bank, A14_WSA_VI_PORT, 3);
		if (ret)
			return ret;
		base = bank ? SDW_DPN_SAMPLECTRL1_B1(A14_WSA_VI_PORT) :
			      SDW_DPN_SAMPLECTRL1_B0(A14_WSA_VI_PORT);
		ret = sdw_read_no_pm(amp, base);
		if (ret < 0 || ret != 15)
			return ret < 0 ? ret : -EUCLEAN;
		ret = sdw_read_no_pm(amp, base + 2);
		if (ret < 0 || ret != (i ? 13 : 6))
			return ret < 0 ? ret : -EUCLEAN;
		ret = a14_feedback_slave_check(amp, bank, A14_WSA_CPS_PORT, 1);
		if (ret)
			return ret;
	}
	return a14_feedback_manager_check(ctrl, A14_WSA_CPS_MASTER, bank);
}

static void a14_swr_cps_release(struct snd_soc_pcm_runtime *rtd,
				struct qcom_swrm_ctrl *ctrl,
				struct sdw_stream_runtime *stream, unsigned int added)
{
	unsigned int i;

	for (i = 0; i < added; i++)
		sdw_stream_remove_slave(a14_wsa_swr_amp(rtd, i), stream);
	if (!list_empty(&stream->master_list))
		sdw_stream_remove_master(&ctrl->bus, stream);
	sdw_release_stream(stream);
}

int a14_swr_speaker_cps_start(struct snd_soc_pcm_runtime *rtd,
			     struct sdw_stream_runtime **cps)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(snd_soc_rtd_to_codec(rtd, 2)->dev);
	struct sdw_stream_config config = {
		.frame_rate = 24000,
		.ch_count = 1,
		.bps = 25,
		.direction = SDW_DATA_DIR_TX,
		.type = SDW_STREAM_PCM,
	};
	const struct sdw_port_config sense = { .num = A14_WSA_CPS_PORT, .ch_mask = 1 };
	const struct sdw_port_config master = { .num = A14_WSA_CPS_MASTER, .ch_mask = 3 };
	struct sdw_stream_runtime *stream;
	unsigned int i;
	int ret;

	if (!ctrl || !cps)
		return -EINVAL;
	guard(mutex)(&ctrl->port_lock);
	if (*cps)
		return 0;
	ret = a14_cps_geometry(ctrl);
	if (ret)
		return ret;
	if (test_bit(A14_WSA_CPS_MASTER, &ctrl->port_mask))
		return -EBUSY;
	for (i = 0; i < 2; i++) {
		struct sdw_slave *amp = a14_wsa_swr_amp(rtd, i);

		if (amp->bus != &ctrl->bus || !amp->dev_num ||
		    amp->status == SDW_SLAVE_UNATTACHED)
			return -ENXIO;
		if (amp->id.mfg_id != 0x217 || amp->id.part_id != 0x204 ||
		    amp->id.unique_id != i ||
		    amp->m_port_map[A14_WSA_CPS_PORT] != A14_WSA_CPS_MASTER)
			return -EINVAL;
	}
	stream = sdw_alloc_stream("A14 WSA CPS", SDW_STREAM_PCM);
	if (!stream)
		return -ENOMEM;
	for (i = 0; i < 2; i++) {
		ret = sdw_stream_add_slave(a14_wsa_swr_amp(rtd, i), &config, &sense, 1, stream);
		if (ret)
			goto release;
	}
	config.ch_count = 2;
	ret = sdw_stream_add_master(&ctrl->bus, &config, &master, 1, stream);
	if (ret)
		goto release;
	ret = sdw_prepare_stream(stream);
	if (ret)
		goto release;
	scoped_guard(mutex, &ctrl->bus.bus_lock) {
		for (i = 0; i < 2; i++) {
			ret = a14_cps_readback(ctrl, a14_wsa_swr_amp(rtd, i), i);
			if (ret)
				break;
		}
	}
	if (ret)
		goto deprepare;
	ret = sdw_enable_stream(stream);
	if (ret)
		goto deprepare;
	set_bit(A14_WSA_CPS_MASTER, &ctrl->port_mask);
	*cps = stream;
	return 0;

deprepare:
	sdw_deprepare_stream(stream);
	i = 2;
release:
	a14_swr_cps_release(rtd, ctrl, stream, i);
	return ret;
}

void a14_swr_speaker_cps_stop(struct snd_soc_pcm_runtime *rtd,
			      struct sdw_stream_runtime **cps)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(snd_soc_rtd_to_codec(rtd, 2)->dev);

	if (!ctrl || !cps)
		return;
	guard(mutex)(&ctrl->port_lock);
	if (!*cps)
		return;
	sdw_disable_stream(*cps);
	sdw_deprepare_stream(*cps);
	a14_swr_cps_release(rtd, ctrl, *cps, 2);
	clear_bit(A14_WSA_CPS_MASTER, &ctrl->port_mask);
	*cps = NULL;
}

static int qcom_swrm_register_dais(struct qcom_swrm_ctrl *ctrl)
{
	int num_dais = ctrl->num_dout_ports + ctrl->num_din_ports;
	struct snd_soc_dai_driver *dais;
	struct snd_soc_pcm_stream *stream;
	struct device *dev = ctrl->dev;
	int i;

	ctrl->sruntime = devm_kcalloc(dev, num_dais, sizeof(*ctrl->sruntime), GFP_KERNEL);
	if (!ctrl->sruntime)
		return -ENOMEM;

	/* PDM dais are only tested for now */
	dais = devm_kcalloc(dev, num_dais, sizeof(*dais), GFP_KERNEL);
	if (!dais)
		return -ENOMEM;

	for (i = 0; i < num_dais; i++) {
		dais[i].name = devm_kasprintf(dev, GFP_KERNEL, "SDW Pin%d", i);
		if (!dais[i].name)
			return -ENOMEM;

		if (i < ctrl->num_dout_ports)
			stream = &dais[i].playback;
		else
			stream = &dais[i].capture;

		stream->channels_min = 1;
		stream->channels_max = 1;
		stream->rates = SNDRV_PCM_RATE_48000;
		stream->formats = SNDRV_PCM_FMTBIT_S16_LE;

		dais[i].ops = &qcom_swrm_pdm_dai_ops;
		dais[i].id = i;
	}

	return devm_snd_soc_register_component(ctrl->dev,
						&qcom_swrm_dai_component,
						dais, num_dais);
}

/* The hardware reports two five-bit port counts; indices are at most 61. */
#define SWRM_MAX_PORTS 62

static int qcom_swrm_read_u8_index(struct device *dev, const char *name,
				   unsigned int index, u8 *value)
{
	u8 values[SWRM_MAX_PORTS];
	int ret;

	if (index >= ARRAY_SIZE(values))
		return -ERANGE;
	ret = device_property_read_u8_array(dev, name, values, index + 1);
	if (!ret)
		*value = values[index];
	return ret;
}

static int qcom_swrm_read_u16_index(struct device *dev, const char *name,
				    unsigned int index, u16 *value)
{
	u16 values[SWRM_MAX_PORTS];
	int ret;

	if (index >= ARRAY_SIZE(values))
		return -ERANGE;
	ret = device_property_read_u16_array(dev, name, values, index + 1);
	if (!ret)
		*value = values[index];
	return ret;
}

static int qcom_swrm_get_port_config(struct qcom_swrm_ctrl *ctrl)
{
	struct qcom_swrm_port_config *pcfg;
	int i, ret, val;

	ctrl->reg_read(ctrl, SWRM_COMP_PARAMS, &val);

	ctrl->num_dout_ports = FIELD_GET(SWRM_COMP_PARAMS_DOUT_PORTS_MASK, val);
	ctrl->num_din_ports = FIELD_GET(SWRM_COMP_PARAMS_DIN_PORTS_MASK, val);

	ret = device_property_read_u32(ctrl->dev, "qcom,din-ports", &val);
	if (!ret) { /* only if present */
		if (val != ctrl->num_din_ports) {
			dev_err(ctrl->dev, "din-ports (%d) mismatch with controller (%d)",
				val, ctrl->num_din_ports);
		}

		ctrl->num_din_ports = val;
	}

	ret = device_property_read_u32(ctrl->dev, "qcom,dout-ports", &val);
	if (!ret) { /* only if present */
		if (val != ctrl->num_dout_ports) {
			dev_err(ctrl->dev, "dout-ports (%d) mismatch with controller (%d)",
				val, ctrl->num_dout_ports);
		}

		ctrl->num_dout_ports = val;
	}

	ctrl->nports = ctrl->num_dout_ports + ctrl->num_din_ports;
	if (ctrl->nports > SWRM_MAX_PORTS)
		return dev_err_probe(ctrl->dev, -EINVAL, "too many SoundWire ports\n");

	ctrl->pconfig = devm_kcalloc(ctrl->dev, ctrl->nports + 1,
					sizeof(*ctrl->pconfig), GFP_KERNEL);
	if (!ctrl->pconfig)
		return -ENOMEM;

	set_bit(0, &ctrl->port_mask);
	/* Valid port numbers are from 1, so mask out port 0 explicitly */
	for (i = 0; i < ctrl->nports; i++) {
		pcfg = &ctrl->pconfig[i + 1];

		ret = qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-offset1", i, &pcfg->off1);
		if (ret)
			return ret;

		ret = qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-offset2", i, &pcfg->off2);
		if (ret)
			return ret;

		ret = qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-sinterval-low", i, (u8 *)&pcfg->si);
		if (ret) {
			ret = qcom_swrm_read_u16_index(ctrl->dev, "qcom,ports-sinterval", i, &pcfg->si);
			if (ret)
				return ret;
		}

		ret = qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-block-pack-mode",
						i, &pcfg->bp_mode);
		if (ret) {
			if (ctrl->version <= SWRM_VERSION_1_3_0)
				pcfg->bp_mode = SWR_INVALID_PARAM;
			else
				return ret;
		}

		/* Optional properties */
		pcfg->hstart = SWR_INVALID_PARAM;
		pcfg->hstop = SWR_INVALID_PARAM;
		pcfg->word_length = SWR_INVALID_PARAM;
		pcfg->blk_group_count = SWR_INVALID_PARAM;
		pcfg->lane_control = SWR_INVALID_PARAM;

		qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-hstart", i, &pcfg->hstart);

		qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-hstop", i, &pcfg->hstop);

		qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-word-length", i, &pcfg->word_length);

		qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-block-group-count",
					i, &pcfg->blk_group_count);

		qcom_swrm_read_u8_index(ctrl->dev, "qcom,ports-lane-control", i, &pcfg->lane_control);
	}

	return 0;
}

#ifdef CONFIG_DEBUG_FS
static int swrm_reg_show(struct seq_file *s_file, void *data)
{
	struct qcom_swrm_ctrl *ctrl = s_file->private;
	int reg, reg_val, ret;

	ret = pm_runtime_get_sync(ctrl->dev);
	if (ret < 0 && ret != -EACCES) {
		dev_err_ratelimited(ctrl->dev,
				    "pm_runtime_get_sync failed in %s, ret %d\n",
				    __func__, ret);
		pm_runtime_put_noidle(ctrl->dev);
		return ret;
	}

	for (reg = 0; reg <= ctrl->max_reg; reg += 4) {
		ctrl->reg_read(ctrl, reg, &reg_val);
		seq_printf(s_file, "0x%.3x: 0x%.2x\n", reg, reg_val);
	}
	pm_runtime_mark_last_busy(ctrl->dev);
	pm_runtime_put_autosuspend(ctrl->dev);


	return 0;
}
DEFINE_SHOW_ATTRIBUTE(swrm_reg);
#endif

static int qcom_swrm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sdw_master_prop *prop;
	struct sdw_bus_params *params;
	struct qcom_swrm_ctrl *ctrl;
	const struct qcom_swrm_data *data;
	int ret;
	u32 val;

	ctrl = devm_kzalloc(dev, sizeof(*ctrl), GFP_KERNEL);
	if (!ctrl)
		return -ENOMEM;

	memset(ctrl->page1_cache, 0xff, sizeof(ctrl->page1_cache));
	memset(ctrl->page2_cache, 0xff, sizeof(ctrl->page2_cache));

	data = &swrm_v2_0_data;
	if (!data)
		return dev_err_probe(dev, -ENODEV, "missing SoundWire controller match data\n");
	ctrl->ee = data->ee;
	ctrl->max_reg = data->max_reg;
	ctrl->reg_layout = data->reg_layout;
	ctrl->rows_index = sdw_find_row_index(data->default_rows);
	ctrl->cols_index = sdw_find_col_index(data->default_cols);
#if IS_REACHABLE(CONFIG_SLIMBUS)
	if (dev->parent->bus == &slimbus_bus) {
#else
	if (false) {
#endif
		ctrl->reg_read = qcom_swrm_ahb_reg_read;
		ctrl->reg_write = qcom_swrm_ahb_reg_write;
		ctrl->regmap = dev_get_regmap(dev->parent, NULL);
		if (!ctrl->regmap)
			return -EINVAL;
	} else {
		ctrl->reg_read = qcom_swrm_cpu_reg_read;
		ctrl->reg_write = qcom_swrm_cpu_reg_write;
		ctrl->mmio = devm_platform_ioremap_resource(pdev, 0);
		if (IS_ERR(ctrl->mmio))
			return PTR_ERR(ctrl->mmio);
	}

	if (data->sw_clk_gate_required) {
		ctrl->audio_cgcr = devm_reset_control_get_optional_exclusive(dev, "swr_audio_cgcr");
		if (IS_ERR(ctrl->audio_cgcr)) {
			dev_err(dev, "Failed to get cgcr reset ctrl required for SW gating\n");
			ret = PTR_ERR(ctrl->audio_cgcr);
			goto err_init;
		}
	}

	ctrl->irq = platform_get_irq(pdev, 0);
	if (ctrl->irq < 0) {
		ret = ctrl->irq;
		goto err_init;
	}

	ctrl->hclk = devm_clk_get(dev, "iface");
	if (IS_ERR(ctrl->hclk)) {
		ret = dev_err_probe(dev, PTR_ERR(ctrl->hclk), "unable to get iface clock\n");
		goto err_init;
	}

	ret = clk_prepare_enable(ctrl->hclk);
	if (ret)
		return ret;

	ctrl->dev = dev;
	dev_set_drvdata(&pdev->dev, ctrl);
	mutex_init(&ctrl->port_lock);
	init_completion(&ctrl->broadcast);
	init_completion(&ctrl->enumeration);

	ctrl->bus.ops = &qcom_swrm_ops;
	ctrl->bus.port_ops = &qcom_swrm_port_ops;
	ctrl->bus.compute_params = &qcom_swrm_compute_params;
	ctrl->bus.clk_stop_timeout = 300;

	ret = qcom_swrm_get_port_config(ctrl);
	if (ret)
		goto err_clk;

	params = &ctrl->bus.params;
	params->max_dr_freq = DEFAULT_CLK_FREQ;
	params->curr_dr_freq = DEFAULT_CLK_FREQ;
	params->col = data->default_cols;
	params->row = data->default_rows;
	ctrl->reg_read(ctrl, SWRM_MCP_STATUS, &val);
	params->curr_bank = val & SWRM_MCP_STATUS_BANK_NUM_MASK;
	params->next_bank = !params->curr_bank;

	prop = &ctrl->bus.prop;
	prop->max_clk_freq = DEFAULT_CLK_FREQ;
	prop->mclk_freq = DEFAULT_CLK_FREQ;
	prop->num_clk_gears = 0;
	prop->num_clk_freq = MAX_FREQ_NUM;
	prop->clk_freq = &qcom_swrm_freq_tbl[0];
	prop->default_col = data->default_cols;
	prop->default_row = data->default_rows;

	ctrl->reg_read(ctrl, SWRM_COMP_HW_VERSION, &ctrl->version);
	qcom_swrm_set_ee_register_layout(ctrl, data);

	ret = devm_request_threaded_irq(dev, ctrl->irq, NULL,
					qcom_swrm_irq_handler,
					IRQF_ONESHOT,
					"soundwire", ctrl);
	if (ret) {
		dev_err(dev, "Failed to request soundwire irq\n");
		goto err_clk;
	}

	ctrl->wake_irq = platform_get_irq_optional(pdev, 1);
	if (ctrl->wake_irq == -EPROBE_DEFER) {
		ret = ctrl->wake_irq;
		goto err_clk;
	}
	if (ctrl->wake_irq > 0) {
		ret = devm_request_threaded_irq(dev, ctrl->wake_irq, NULL,
						qcom_swrm_wake_irq_handler,
						IRQF_ONESHOT,
						"swr_wake_irq", ctrl);
		if (ret) {
			dev_err(dev, "Failed to request soundwire wake irq\n");
			goto err_init;
		}
	}

	ctrl->bus.controller_id = -1;

	if (ctrl->version > SWRM_VERSION_1_3_0) {
		ctrl->reg_read(ctrl, SWRM_COMP_MASTER_ID, &val);
		ctrl->bus.controller_id = val;
	}

	ret = sdw_bus_master_add_with_slaves(&ctrl->bus, dev,
					    a14_sdw_add_slaves);
	if (ret) {
		dev_err(dev, "Failed to register Soundwire controller (%d)\n",
			ret);
		goto err_clk;
	}


	ret = qcom_swrm_init(ctrl);
	if (ret)
		goto err_master_add;
	if (!wait_for_completion_timeout(&ctrl->enumeration,
					 msecs_to_jiffies(TIMEOUT_MS)) && pdev->id == 0) {
		/* The manager may have enumerated devices before its IRQ was enabled. */
		disable_irq(ctrl->irq);
		qcom_swrm_get_device_status(ctrl);
		if (ctrl->slave_status) {
			qcom_swrm_enumerate(&ctrl->bus);
			ret = sdw_handle_slave_status(&ctrl->bus, ctrl->status);
			if (ret < 0)
				dev_warn(dev, "WSA initial attachment failed: %d\n", ret);
		}
		enable_irq(ctrl->irq);
	}
	ret = a14_frame_sync(ctrl, true);
	if (ret)
		goto err_master_add;
	ret = qcom_swrm_register_dais(ctrl);
	if (ret)
		goto err_master_add;

	dev_dbg(dev, "Qualcomm Soundwire controller v%x.%x.%x registered\n",
		(ctrl->version >> 24) & 0xff, (ctrl->version >> 16) & 0xff,
		ctrl->version & 0xffff);

	pm_runtime_set_autosuspend_delay(dev, a14_wsa_manager(ctrl) ? -1 : 3000);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_mark_last_busy(dev);
	pm_runtime_set_active(dev);
	if (pdev->id == 0) {
		/* Keep the shared speaker link out of runtime clock-stop. */
		pm_runtime_get_noresume(dev);
		dev_info(dev, "WSA controller held active for speaker playback\n");
	}
	pm_runtime_enable(dev);

#ifdef CONFIG_DEBUG_FS
	ctrl->debugfs = debugfs_create_dir("qualcomm-sdw", ctrl->bus.debugfs);
	debugfs_create_file("qualcomm-registers", 0400, ctrl->debugfs, ctrl,
			    &swrm_reg_fops);
#endif

	return 0;

err_master_add:
	sdw_bus_master_delete(&ctrl->bus);
err_clk:
	clk_disable_unprepare(ctrl->hclk);
err_init:
	return ret;
}

static void qcom_swrm_remove(struct platform_device *pdev)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(&pdev->dev);

	sdw_bus_master_delete(&ctrl->bus);
	if (pdev->id == 0) {
		pm_runtime_disable(&pdev->dev);
		pm_runtime_put_noidle(&pdev->dev);
	}
	clk_disable_unprepare(ctrl->hclk);
}

static int __maybe_unused swrm_runtime_resume(struct device *dev)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dev);
	int ret;

	if (ctrl->wake_irq > 0) {
		if (!irqd_irq_disabled(irq_get_irq_data(ctrl->wake_irq)))
			disable_irq_nosync(ctrl->wake_irq);
	}

	ret = clk_prepare_enable(ctrl->hclk);
	if (ret)
		goto restore_wake;

	if (ctrl->clock_stop_not_supported) {
		reinit_completion(&ctrl->enumeration);
		ret = a14_io_status(ctrl->reg_write(ctrl, SWRM_COMP_SW_RESET, 0x01));
		if (ret)
			goto disable_clock;
		usleep_range(100, 105);

		ret = qcom_swrm_init(ctrl);
		if (ret)
			goto disable_clock;

		usleep_range(100, 105);
		if (!swrm_wait_for_frame_gen_enabled(ctrl)) {
			ret = -ETIMEDOUT;
			goto disable_clock;
		}

		/* wait for hw enumeration to complete */
		wait_for_completion_timeout(&ctrl->enumeration,
					    msecs_to_jiffies(TIMEOUT_MS));
		qcom_swrm_get_device_status(ctrl);
		ret = sdw_handle_slave_status(&ctrl->bus, ctrl->status);
		if (ret < 0)
			goto disable_clock;
		ret = a14_frame_sync(ctrl, true);
		if (ret)
			goto disable_clock;
	} else {
		reset_control_reset(ctrl->audio_cgcr);

		if (ctrl->version == SWRM_VERSION_1_7_0) {
			ctrl->reg_write(ctrl, SWRM_LINK_MANAGER_EE, ctrl->ee);
			ctrl->reg_write(ctrl, SWRM_MCP_BUS_CTRL,
					SWRM_MCP_BUS_CLK_START << ctrl->ee);
		} else if (ctrl->version >= SWRM_VERSION_2_0_0) {
			ctrl->reg_write(ctrl, SWRM_LINK_MANAGER_EE, ctrl->ee);
			ctrl->reg_write(ctrl, SWRM_V2_0_CLK_CTRL +
					((int)ctrl->ee - SWRM_EE_CPU) *
					SWRM_V2_REG_EE_STRIDE,
					SWRM_V2_0_CLK_CTRL_CLK_START);
		} else {
			ctrl->reg_write(ctrl, SWRM_MCP_BUS_CTRL, SWRM_MCP_BUS_CLK_START);
		}

		ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CLEAR],
			SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET);

		ctrl->intr_mask |= SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET;
		if (ctrl->version < SWRM_VERSION_2_0_0)
			ctrl->reg_write(ctrl,
					ctrl->reg_layout[SWRM_REG_INTERRUPT_MASK_ADDR],
					ctrl->intr_mask);
		ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
				ctrl->intr_mask);

		usleep_range(100, 105);
		if (!swrm_wait_for_frame_gen_enabled(ctrl)) {
			ret = -ETIMEDOUT;
			goto disable_clock;
		}

		ret = a14_frame_sync(ctrl, false);
		if (ret)
			goto disable_clock;
		ret = sdw_bus_exit_clk_stop(&ctrl->bus);
		if (ret < 0)
			goto disable_clock;
	}

	return 0;

disable_clock:
	clk_disable_unprepare(ctrl->hclk);
restore_wake:
	if (ctrl->wake_irq > 0 &&
	    irqd_irq_disabled(irq_get_irq_data(ctrl->wake_irq)))
		enable_irq(ctrl->wake_irq);
	return ret;
}

static int __maybe_unused swrm_runtime_suspend(struct device *dev)
{
	struct qcom_swrm_ctrl *ctrl = dev_get_drvdata(dev);
	int ret;

	swrm_wait_for_wr_fifo_done(ctrl);
	if (!ctrl->clock_stop_not_supported) {
		/* Mask bus clash interrupt */
		ctrl->intr_mask &= ~SWRM_INTERRUPT_STATUS_MASTER_CLASH_DET;
		if (ctrl->version < SWRM_VERSION_2_0_0)
			ctrl->reg_write(ctrl,
					ctrl->reg_layout[SWRM_REG_INTERRUPT_MASK_ADDR],
					ctrl->intr_mask);
		ctrl->reg_write(ctrl, ctrl->reg_layout[SWRM_REG_INTERRUPT_CPU_EN],
				ctrl->intr_mask);
		/* Prepare slaves for clock stop */
		ret = sdw_bus_prep_clk_stop(&ctrl->bus);
		if (ret < 0 && ret != -ENODATA) {
			dev_err(dev, "prepare clock stop failed %d", ret);
			return ret;
		}

		ret = sdw_bus_clk_stop(&ctrl->bus);
		if (ret < 0 && ret != -ENODATA) {
			dev_err(dev, "bus clock stop failed %d", ret);
			return ret;
		}
	}

	clk_disable_unprepare(ctrl->hclk);

	usleep_range(300, 305);

	if (ctrl->wake_irq > 0) {
		if (irqd_irq_disabled(irq_get_irq_data(ctrl->wake_irq)))
			enable_irq(ctrl->wake_irq);
	}

	return 0;
}

static const struct dev_pm_ops swrm_dev_pm_ops = {
	SET_RUNTIME_PM_OPS(swrm_runtime_suspend, swrm_runtime_resume, NULL)
};

static const struct of_device_id qcom_swrm_of_match[] = {
	{ .compatible = "qcom,soundwire-v1.3.0", .data = &swrm_v1_3_data },
	{ .compatible = "qcom,soundwire-v1.5.1", .data = &swrm_v1_5_data },
	{ .compatible = "qcom,soundwire-v1.6.0", .data = &swrm_v1_6_data },
	{ .compatible = "qcom,soundwire-v1.7.0", .data = &swrm_v1_5_data },
	{ .compatible = "qcom,soundwire-v2.0.0", .data = &swrm_v2_0_data },
	{ .compatible = "qcom,soundwire-v3.1.0", .data = &swrm_v3_0_data },
	{ .compatible = "qcom,shikra-soundwire", .data = &swrm_shikra_data },
	{/* sentinel */},
};


static struct platform_driver qcom_swrm_driver = {
	.probe	= &qcom_swrm_probe,
	.remove = qcom_swrm_remove,
	.driver = {
		.name	= "a14-qcom-soundwire",

		.pm = &swrm_dev_pm_ops,
	}
};
int a14_register_swr(void) { return platform_driver_register(&qcom_swrm_driver); }
void a14_unregister_swr(void) { platform_driver_unregister(&qcom_swrm_driver); }

MODULE_DESCRIPTION("Qualcomm soundwire driver");
MODULE_LICENSE("GPL v2");
