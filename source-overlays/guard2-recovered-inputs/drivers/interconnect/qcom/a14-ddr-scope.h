/* SPDX-License-Identifier: GPL-2.0 */
#ifndef A14_DDR_SCOPE_H
#define A14_DDR_SCOPE_H
struct device;
void qcom_icc_a14_acv_invalidate(void);
void qcom_icc_a14_mc0_ack(void);
struct icc_path;
bool qcom_icc_a14_ddr_scope_available(void);
#if IS_ENABLED(CONFIG_QCOM_WOA_PEP_DDR)
int qcom_icc_a14_ddr_set_bw(struct device *dev, struct icc_path *path,
			    bool active);
#endif
#endif
