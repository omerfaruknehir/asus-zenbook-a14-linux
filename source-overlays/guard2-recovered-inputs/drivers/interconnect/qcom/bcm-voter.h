/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2020, The Linux Foundation. All rights reserved.
 */

#ifndef __DRIVERS_INTERCONNECT_QCOM_BCM_VOTER_H__
#define __DRIVERS_INTERCONNECT_QCOM_BCM_VOTER_H__

#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

#include "icc-rpmh.h"

bool qcom_icc_native_lpass_scoped(void);
bool qcom_icc_native_camss_vote_active(void);
enum a14_usb4_vote_scope {
	A14_USB4_VOTE_NONE,
	A14_USB4_VOTE_MEMORY,
	A14_USB4_VOTE_CONFIG,
	A14_USB4_VOTE_DWC3_MEMORY,
	A14_USB4_VOTE_DDR_PERF,
	A14_USB4_VOTE_DPU_MEMORY,
	A14_USB4_VOTE_PCIE_MEMORY,
};
enum a14_usb4_vote_scope qcom_icc_native_usb4_vote_scope(void);
bool qcom_icc_native_rpmh_writes_enabled(void);
bool qcom_icc_a14_usb_handoff_board(void);
bool qcom_icc_a14_usb_owners_complete(void);
void qcom_icc_a14_sn4_ack(void);
void qcom_icc_a14_acv_ack(void);
void qcom_icc_a14_acv_reuse(void);
void qcom_icc_a14_dpu_fabric_ack(u32 addr);
#if IS_BUILTIN(CONFIG_INTERCONNECT) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
bool icc_a14_mm0_sleep_owned(struct icc_node *node);
bool icc_a14_pc0_sleep_owned(struct icc_node *node);
bool icc_a14_shared_sleep_owned(struct icc_node *ebi, struct icc_node *llcc,
			       struct icc_node *perf, struct icc_node *pcie);
bool qcom_icc_a14_camss_hf_available(struct device *dev);
#else
static inline bool icc_a14_mm0_sleep_owned(struct icc_node *node) { return false; }
static inline bool icc_a14_pc0_sleep_owned(struct icc_node *node) { return false; }
static inline bool icc_a14_shared_sleep_owned(struct icc_node *ebi, struct icc_node *llcc,
					     struct icc_node *perf, struct icc_node *pcie)
{ return false; }
#endif
void qcom_icc_bcm_voter_discard(struct bcm_voter *voter);

struct bcm_voter *of_bcm_voter_get(struct device *dev, const char *name);
void qcom_icc_bcm_get_bw(struct bcm_voter *voter, struct qcom_icc_bcm *bcm);
int qcom_icc_bcm_read_bw(struct bcm_voter *voter, struct qcom_icc_bcm *bcm);
void qcom_icc_bcm_voter_add(struct bcm_voter *voter, struct qcom_icc_bcm *bcm);
int qcom_icc_bcm_voter_commit(struct bcm_voter *voter);

#endif
