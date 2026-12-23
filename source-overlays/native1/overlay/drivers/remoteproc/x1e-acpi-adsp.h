/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef QCOM_X1E_ACPI_ADSP_H
#define QCOM_X1E_ACPI_ADSP_H

#include <linux/types.h>

struct x1e_adsp_board_data {
	const char *main_fw;
	const char *dtb_fw;
	const char *main_hash;
	const char *dtb_hash;
	phys_addr_t main_phys;
	phys_addr_t dtb_phys;
	size_t main_size;
	size_t dtb_size;
	unsigned long xo_rate;
	const char *icc_master;
	const char *icc_ebi;
	const char *icc_clk;
};

const struct x1e_adsp_board_data *x1e_adsp_get_board_data(void);

#endif
