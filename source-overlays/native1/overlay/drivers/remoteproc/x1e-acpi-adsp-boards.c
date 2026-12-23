// SPDX-License-Identifier: GPL-2.0-only
#include <linux/dmi.h>
#include <linux/string.h>

#include "x1e-acpi-adsp.h"

static const struct x1e_adsp_board_data ux3407ra_adsp = {
	.main_fw = "a14-checkpoint-v37/qcadsp8380.mbn",
	.dtb_fw = "a14-checkpoint-v37/adsp_dtbs.elf",
	.main_hash = "537f48ff493a779163cdff068eea4a4d3c93f9b4585a146bbebb91b57ee4d9fa",
	.dtb_hash = "120cb824c03bf3b531a1efc6ef8fed2c9edfb7c5d7178ee76f5754efca2a87da",
	.main_phys = 0x87e00000ULL,
	.dtb_phys = 0x8b800000ULL,
	.main_size = 0x03a00000UL,
	.dtb_size = 0x00080000UL,
	.xo_rate = 38400000,
	.icc_master = "qxm_lpinoc_dsp_axim@x1e-lpass-lpicx-noc.3407",
	.icc_ebi = "ebi@x1e-mc-virt.3407",
	.icc_clk = "qhs_clk_ctl@x1e-cnoc-cfg.3407",
};

const struct x1e_adsp_board_data *x1e_adsp_get_board_data(void)
{
	const char *product = dmi_get_system_info(DMI_PRODUCT_NAME);

	if (dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") &&
	    product && strstr(product, "UX3407RA"))
		return &ux3407ra_adsp;
	return NULL;
}
