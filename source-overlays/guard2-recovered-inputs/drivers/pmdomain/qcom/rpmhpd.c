// SPDX-License-Identifier: GPL-2.0
/* Copyright (c) 2018, The Linux Foundation. All rights reserved.*/

#include <linux/a14-acpi-ipc.h>
#include <linux/clk.h>
#include <linux/dmi.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/regmap.h>
#include <linux/soc/qcom/a14-camcc.h>
#include <linux/pm_runtime.h>
#include "qcom-a14-rpmhpd.h"
#include <linux/cleanup.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm_domain.h>
#include <linux/slab.h>
#include <linux/soc/qcom/x1e-usb.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/pm_opp.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <dt-bindings/power/qcom-rpmpd.h>
#include <dt-bindings/power/qcom,rpmhpd.h>

#define domain_to_rpmhpd(domain) container_of(domain, struct rpmhpd, pd)

#define RPMH_ARC_MAX_LEVELS	32

/**
 * struct rpmhpd - top level RPMh power domain resource data structure
 * @dev:		rpmh power domain controller device
 * @pd:			generic_pm_domain corresponding to the power domain
 * @parent:		generic_pm_domain corresponding to the parent's power domain
 * @peer:		A peer power domain in case Active only Voting is
 *			supported
 * @active_only:	True if it represents an Active only peer
 * @corner:		current corner
 * @active_corner:	current active corner
 * @enable_corner:	lowest non-zero corner
 * @level:		An array of level (vlvl) to corner (hlvl) mappings
 *			derived from cmd-db
 * @level_count:	Number of levels supported by the power domain. max
 *			being 16 (0 - 15)
 * @enabled:		true if the power domain is enabled
 * @res_name:		Resource name used for cmd-db lookup
 * @addr:		Resource address as looped up using resource name from
 *			cmd-db
 * @native_boot_corner: Observed active ARC floor for unowned firmware clients
 * @native_sleep_corner: Independently inherited sleep ARC vote
 * @native_wake_corner: Independently inherited wake ARC vote
 * @state_synced:	Indicator that sync_state has been invoked for the rpmhpd resource
 * @vote_requests:	Number of requests submitted through rpmhpd_send_corner
 * @vote_errors:	Number of those requests returning an error
 * @skip_retention_level: Indicate that retention level should not be used for the power domain
 */
struct rpmhpd {
	struct device	*dev;
	struct generic_pm_domain pd;
	struct generic_pm_domain *parent;
	struct rpmhpd	*peer;
	const bool	active_only;
	unsigned int	corner;
	unsigned int	active_corner;
	unsigned int	enable_corner;
	u32		level[RPMH_ARC_MAX_LEVELS];
	size_t		level_count;
	bool		enabled;
	const char *res_name;
	u32 addr;
	bool state_synced;
	unsigned int native_boot_corner;
	unsigned int native_sleep_corner;
	unsigned int native_wake_corner;
	int native_floor_error;
	bool native_floor_sampled;
	bool native_sleep_suppressed;
	unsigned int vote_requests;
	unsigned int vote_errors;
	bool skip_retention_level;
};

struct rpmhpd_desc {
	struct rpmhpd **rpmhpds;
	size_t num_pds;
};

static DEFINE_MUTEX(rpmhpd_lock);

/* RPMH powerdomains */

static struct rpmhpd cx_ao;
static struct rpmhpd mx;
static struct rpmhpd mx_ao;
static struct rpmhpd cx = {
	.pd = { .name = "cx", },
	.peer = &cx_ao,
	.res_name = "cx.lvl",
};

static struct rpmhpd cx_ao = {
	.pd = { .name = "cx_ao", },
	.active_only = true,
	.peer = &cx,
	.res_name = "cx.lvl",
};

static struct rpmhpd cx_ao_w_mx_parent;
static struct rpmhpd cx_w_mx_parent = {
	.pd = { .name = "cx", },
	.peer = &cx_ao_w_mx_parent,
	.parent = &mx.pd,
	.res_name = "cx.lvl",
};

static struct rpmhpd cx_ao_w_mx_parent = {
	.pd = { .name = "cx_ao", },
	.active_only = true,
	.peer = &cx_w_mx_parent,
	.parent = &mx_ao.pd,
	.res_name = "cx.lvl",
};

static struct rpmhpd dcx = {
	.pd = { .name = "dcx", },
	.res_name = "dcx.lvl",
};

static struct rpmhpd ebi = {
	.pd = { .name = "ebi", },
	.res_name = "ebi.lvl",
};

static struct rpmhpd gbx = {
	.pd = { .name = "gbx", },
	.res_name = "gbx.lvl",
};

static struct rpmhpd gfx = {
	.pd = { .name = "gfx", },
	.res_name = "gfx.lvl",
};

static struct rpmhpd gfx1 = {
	.pd = { .name = "gfx1", },
	.res_name = "gfx1.lvl",
};

static struct rpmhpd lcx = {
	.pd = { .name = "lcx", },
	.res_name = "lcx.lvl",
};

static struct rpmhpd lmx = {
	.pd = { .name = "lmx", },
	.res_name = "lmx.lvl",
};

static struct rpmhpd mmcx_ao;
static struct rpmhpd mmcx = {
	.pd = { .name = "mmcx", },
	.peer = &mmcx_ao,
	.res_name = "mmcx.lvl",
};

static struct rpmhpd mmcx_ao = {
	.pd = { .name = "mmcx_ao", },
	.active_only = true,
	.peer = &mmcx,
	.res_name = "mmcx.lvl",
};

static struct rpmhpd mmcx_ao_w_cx_parent;
static struct rpmhpd mmcx_w_cx_parent = {
	.pd = { .name = "mmcx", },
	.peer = &mmcx_ao_w_cx_parent,
	.parent = &cx.pd,
	.res_name = "mmcx.lvl",
};

static struct rpmhpd mmcx_ao_w_cx_parent = {
	.pd = { .name = "mmcx_ao", },
	.active_only = true,
	.peer = &mmcx_w_cx_parent,
	.parent = &cx_ao.pd,
	.res_name = "mmcx.lvl",
};

static struct rpmhpd mss = {
	.pd = { .name = "mss", },
	.res_name = "mss.lvl",
};

static struct rpmhpd mx_ao;
static struct rpmhpd mx = {
	.pd = { .name = "mx", },
	.peer = &mx_ao,
	.res_name = "mx.lvl",
};

static struct rpmhpd mx_ao = {
	.pd = { .name = "mx_ao", },
	.active_only = true,
	.peer = &mx,
	.res_name = "mx.lvl",
};

static struct rpmhpd mxc_ao;
static struct rpmhpd mxc = {
	.pd = { .name = "mxc", },
	.peer = &mxc_ao,
	.res_name = "mxc.lvl",
};

static struct rpmhpd mxc_ao = {
	.pd = { .name = "mxc_ao", },
	.active_only = true,
	.peer = &mxc,
	.res_name = "mxc.lvl",
};

static struct rpmhpd nmxc = {
	.pd = { .name = "nmxc", },
	.res_name = "nmxc.lvl",
};

static struct rpmhpd nsp = {
	.pd = { .name = "nsp", },
	.res_name = "nsp.lvl",
};

static struct rpmhpd nsp0 = {
	.pd = { .name = "nsp0", },
	.res_name = "nsp0.lvl",
};

static struct rpmhpd nsp1 = {
	.pd = { .name = "nsp1", },
	.res_name = "nsp1.lvl",
};

static struct rpmhpd nsp2 = {
	.pd = { .name = "nsp2", },
	.res_name = "nsp2.lvl",
};

static struct rpmhpd nsp3 = {
	.pd = { .name = "nsp3", },
	.res_name = "nsp3.lvl",
};

static struct rpmhpd qphy = {
	.pd = { .name = "qphy", },
	.res_name = "qphy.lvl",
};

static struct rpmhpd gmxc = {
	.pd = { .name = "gmxc", },
	.res_name = "gmxc.lvl",
};

/* Eliza RPMH powerdomains */
static struct rpmhpd *eliza_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_NSP] = &nsp,
};

static const struct rpmhpd_desc eliza_desc = {
	.rpmhpds = eliza_rpmhpds,
	.num_pds = ARRAY_SIZE(eliza_rpmhpds),
};

/* Milos RPMH powerdomains */
static struct rpmhpd *milos_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc milos_desc = {
	.rpmhpds = milos_rpmhpds,
	.num_pds = ARRAY_SIZE(milos_rpmhpds),
};

/* SA8540P RPMH powerdomains */
static struct rpmhpd *sa8540p_rpmhpds[] = {
	[SC8280XP_CX] = &cx,
	[SC8280XP_CX_AO] = &cx_ao,
	[SC8280XP_EBI] = &ebi,
	[SC8280XP_LCX] = &lcx,
	[SC8280XP_LMX] = &lmx,
	[SC8280XP_MMCX] = &mmcx,
	[SC8280XP_MMCX_AO] = &mmcx_ao,
	[SC8280XP_MX] = &mx,
	[SC8280XP_MX_AO] = &mx_ao,
	[SC8280XP_MXC] = &mxc,
	[SC8280XP_MXC_AO] = &mxc_ao,
	[SC8280XP_NSP] = &nsp,
};

static const struct rpmhpd_desc sa8540p_desc = {
	.rpmhpds = sa8540p_rpmhpds,
	.num_pds = ARRAY_SIZE(sa8540p_rpmhpds),
};

/* SA8775P RPMH power domains */
static struct rpmhpd *sa8775p_rpmhpds[] = {
	[SA8775P_CX] = &cx,
	[SA8775P_CX_AO] = &cx_ao,
	[SA8775P_EBI] = &ebi,
	[SA8775P_GFX] = &gfx,
	[SA8775P_LCX] = &lcx,
	[SA8775P_LMX] = &lmx,
	[SA8775P_MMCX] = &mmcx,
	[SA8775P_MMCX_AO] = &mmcx_ao,
	[SA8775P_MX] = &mx,
	[SA8775P_MX_AO] = &mx_ao,
	[SA8775P_MXC] = &mxc,
	[SA8775P_MXC_AO] = &mxc_ao,
	[SA8775P_NSP0] = &nsp0,
	[SA8775P_NSP1] = &nsp1,
};

static const struct rpmhpd_desc sa8775p_desc = {
	.rpmhpds = sa8775p_rpmhpds,
	.num_pds = ARRAY_SIZE(sa8775p_rpmhpds),
};

/* Nord RPMH powerdomains */
static struct rpmhpd *nord_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GFX1] = &gfx1,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NMXC] = &nmxc,
	[RPMHPD_NSP0] = &nsp0,
	[RPMHPD_NSP1] = &nsp1,
	[RPMHPD_NSP2] = &nsp2,
	[RPMHPD_NSP3] = &nsp3,
};

static const struct rpmhpd_desc nord_desc = {
	.rpmhpds = nord_rpmhpds,
	.num_pds = ARRAY_SIZE(nord_rpmhpds),
};

/* SAR2130P RPMH powerdomains */
static struct rpmhpd *sar2130p_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_QPHY] = &qphy,
};

static const struct rpmhpd_desc sar2130p_desc = {
	.rpmhpds = sar2130p_rpmhpds,
	.num_pds = ARRAY_SIZE(sar2130p_rpmhpds),
};

/* SDM670 RPMH powerdomains */
static struct rpmhpd *sdm670_rpmhpds[] = {
	[SDM670_CX] = &cx_w_mx_parent,
	[SDM670_CX_AO] = &cx_ao_w_mx_parent,
	[SDM670_GFX] = &gfx,
	[SDM670_LCX] = &lcx,
	[SDM670_LMX] = &lmx,
	[SDM670_MSS] = &mss,
	[SDM670_MX] = &mx,
	[SDM670_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sdm670_desc = {
	.rpmhpds = sdm670_rpmhpds,
	.num_pds = ARRAY_SIZE(sdm670_rpmhpds),
};

/* SDM845 RPMH powerdomains */
static struct rpmhpd *sdm845_rpmhpds[] = {
	[SDM845_CX] = &cx_w_mx_parent,
	[SDM845_CX_AO] = &cx_ao_w_mx_parent,
	[SDM845_EBI] = &ebi,
	[SDM845_GFX] = &gfx,
	[SDM845_LCX] = &lcx,
	[SDM845_LMX] = &lmx,
	[SDM845_MSS] = &mss,
	[SDM845_MX] = &mx,
	[SDM845_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sdm845_desc = {
	.rpmhpds = sdm845_rpmhpds,
	.num_pds = ARRAY_SIZE(sdm845_rpmhpds),
};

/* SDX55 RPMH powerdomains */
static struct rpmhpd *sdx55_rpmhpds[] = {
	[SDX55_CX] = &cx_w_mx_parent,
	[SDX55_MSS] = &mss,
	[SDX55_MX] = &mx,
};

static const struct rpmhpd_desc sdx55_desc = {
	.rpmhpds = sdx55_rpmhpds,
	.num_pds = ARRAY_SIZE(sdx55_rpmhpds),
};

/* SDX65 RPMH powerdomains */
static struct rpmhpd *sdx65_rpmhpds[] = {
	[SDX65_CX] = &cx_w_mx_parent,
	[SDX65_CX_AO] = &cx_ao_w_mx_parent,
	[SDX65_MSS] = &mss,
	[SDX65_MX] = &mx,
	[SDX65_MX_AO] = &mx_ao,
	[SDX65_MXC] = &mxc,
};

static const struct rpmhpd_desc sdx65_desc = {
	.rpmhpds = sdx65_rpmhpds,
	.num_pds = ARRAY_SIZE(sdx65_rpmhpds),
};

/* SDX75 RPMH powerdomains */
static struct rpmhpd *sdx75_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
};

static const struct rpmhpd_desc sdx75_desc = {
	.rpmhpds = sdx75_rpmhpds,
	.num_pds = ARRAY_SIZE(sdx75_rpmhpds),
};

/* SM4450 RPMH powerdomains */
static struct rpmhpd *sm4450_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
};

static const struct rpmhpd_desc sm4450_desc = {
	.rpmhpds = sm4450_rpmhpds,
	.num_pds = ARRAY_SIZE(sm4450_rpmhpds),
};

/* SM6350 RPMH powerdomains */
static struct rpmhpd *sm6350_rpmhpds[] = {
	[SM6350_CX] = &cx_w_mx_parent,
	[SM6350_GFX] = &gfx,
	[SM6350_LCX] = &lcx,
	[SM6350_LMX] = &lmx,
	[SM6350_MSS] = &mss,
	[SM6350_MX] = &mx,
};

static const struct rpmhpd_desc sm6350_desc = {
	.rpmhpds = sm6350_rpmhpds,
	.num_pds = ARRAY_SIZE(sm6350_rpmhpds),
};

/* SM7150 RPMH powerdomains */
static struct rpmhpd *sm7150_rpmhpds[] = {
	[RPMHPD_CX] = &cx_w_mx_parent,
	[RPMHPD_CX_AO] = &cx_ao_w_mx_parent,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sm7150_desc = {
	.rpmhpds = sm7150_rpmhpds,
	.num_pds = ARRAY_SIZE(sm7150_rpmhpds),
};

/* SM7250 RPMH powerdomains */
static struct rpmhpd *sm7250_rpmhpds[] = {
	[RPMHPD_CX] = &cx_w_mx_parent,
	[RPMHPD_CX_AO] = &cx_ao_w_mx_parent,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sm7250_desc = {
	.rpmhpds = sm7250_rpmhpds,
	.num_pds = ARRAY_SIZE(sm7250_rpmhpds),
};

/* SM8150 RPMH powerdomains */
static struct rpmhpd *sm8150_rpmhpds[] = {
	[SM8150_CX] = &cx_w_mx_parent,
	[SM8150_CX_AO] = &cx_ao_w_mx_parent,
	[SM8150_EBI] = &ebi,
	[SM8150_GFX] = &gfx,
	[SM8150_LCX] = &lcx,
	[SM8150_LMX] = &lmx,
	[SM8150_MMCX] = &mmcx,
	[SM8150_MMCX_AO] = &mmcx_ao,
	[SM8150_MSS] = &mss,
	[SM8150_MX] = &mx,
	[SM8150_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sm8150_desc = {
	.rpmhpds = sm8150_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8150_rpmhpds),
};

static struct rpmhpd *sa8155p_rpmhpds[] = {
	[SA8155P_CX] = &cx_w_mx_parent,
	[SA8155P_CX_AO] = &cx_ao_w_mx_parent,
	[SA8155P_EBI] = &ebi,
	[SA8155P_GFX] = &gfx,
	[SA8155P_MSS] = &mss,
	[SA8155P_MX] = &mx,
	[SA8155P_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sa8155p_desc = {
	.rpmhpds = sa8155p_rpmhpds,
	.num_pds = ARRAY_SIZE(sa8155p_rpmhpds),
};

/* SM8250 RPMH powerdomains */
static struct rpmhpd *sm8250_rpmhpds[] = {
	[RPMHPD_CX] = &cx_w_mx_parent,
	[RPMHPD_CX_AO] = &cx_ao_w_mx_parent,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sm8250_desc = {
	.rpmhpds = sm8250_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8250_rpmhpds),
};

/* SM8350 Power domains */
static struct rpmhpd *sm8350_rpmhpds[] = {
	[RPMHPD_CX] = &cx_w_mx_parent,
	[RPMHPD_CX_AO] = &cx_ao_w_mx_parent,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
};

static const struct rpmhpd_desc sm8350_desc = {
	.rpmhpds = sm8350_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8350_rpmhpds),
};

/* SM8450 RPMH powerdomains */
static struct rpmhpd *sm8450_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
};

static const struct rpmhpd_desc sm8450_desc = {
	.rpmhpds = sm8450_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8450_rpmhpds),
};

/* SM8550 RPMH powerdomains */
static struct rpmhpd *sm8550_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
};

static const struct rpmhpd_desc sm8550_desc = {
	.rpmhpds = sm8550_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8550_rpmhpds),
};

/* SM8650 RPMH powerdomains */
static struct rpmhpd *sm8650_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_NSP2] = &nsp2,
};

static const struct rpmhpd_desc sm8650_desc = {
	.rpmhpds = sm8650_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8650_rpmhpds),
};

/* SM8750 RPMH powerdomains */
static struct rpmhpd *sm8750_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GMXC] = &gmxc,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_NSP2] = &nsp2,
};

static const struct rpmhpd_desc sm8750_desc = {
	.rpmhpds = sm8750_rpmhpds,
	.num_pds = ARRAY_SIZE(sm8750_rpmhpds),
};

/* KAANAPALI RPMH powerdomains */
static struct rpmhpd *kaanapali_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GMXC] = &gmxc,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_NSP2] = &nsp2,
};

static const struct rpmhpd_desc kaanapali_desc = {
	.rpmhpds = kaanapali_rpmhpds,
	.num_pds = ARRAY_SIZE(kaanapali_rpmhpds),
};

/* Kuno RPMH power domains */
static struct rpmhpd *kuno_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
};

static const struct rpmhpd_desc kuno_desc = {
	.rpmhpds = kuno_rpmhpds,
	.num_pds = ARRAY_SIZE(kuno_rpmhpds),
};

/* Hawi RPMH powerdomains */
static struct rpmhpd *hawi_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_DCX] = &dcx,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GBX] = &gbx,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GMXC] = &gmxc,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_NSP2] = &nsp2,
};

static const struct rpmhpd_desc hawi_desc = {
	.rpmhpds = hawi_rpmhpds,
	.num_pds = ARRAY_SIZE(hawi_rpmhpds),
};

/* QDU1000/QRU1000 RPMH powerdomains */
static struct rpmhpd *qdu1000_rpmhpds[] = {
	[QDU1000_CX] = &cx,
	[QDU1000_EBI] = &ebi,
	[QDU1000_MSS] = &mss,
	[QDU1000_MX] = &mx,
};

static const struct rpmhpd_desc qdu1000_desc = {
	.rpmhpds = qdu1000_rpmhpds,
	.num_pds = ARRAY_SIZE(qdu1000_rpmhpds),
};

/* SC7180 RPMH powerdomains */
static struct rpmhpd *sc7180_rpmhpds[] = {
	[SC7180_CX] = &cx_w_mx_parent,
	[SC7180_CX_AO] = &cx_ao_w_mx_parent,
	[SC7180_GFX] = &gfx,
	[SC7180_LCX] = &lcx,
	[SC7180_LMX] = &lmx,
	[SC7180_MSS] = &mss,
	[SC7180_MX] = &mx,
	[SC7180_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sc7180_desc = {
	.rpmhpds = sc7180_rpmhpds,
	.num_pds = ARRAY_SIZE(sc7180_rpmhpds),
};

/* SC7280 RPMH powerdomains */
static struct rpmhpd *sc7280_rpmhpds[] = {
	[SC7280_CX] = &cx,
	[SC7280_CX_AO] = &cx_ao,
	[SC7280_EBI] = &ebi,
	[SC7280_GFX] = &gfx,
	[SC7280_LCX] = &lcx,
	[SC7280_LMX] = &lmx,
	[SC7280_MSS] = &mss,
	[SC7280_MX] = &mx,
	[SC7280_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sc7280_desc = {
	.rpmhpds = sc7280_rpmhpds,
	.num_pds = ARRAY_SIZE(sc7280_rpmhpds),
};

/* SC8180x RPMH powerdomains */
static struct rpmhpd *sc8180x_rpmhpds[] = {
	[SC8180X_CX] = &cx_w_mx_parent,
	[SC8180X_CX_AO] = &cx_ao_w_mx_parent,
	[SC8180X_EBI] = &ebi,
	[SC8180X_GFX] = &gfx,
	[SC8180X_LCX] = &lcx,
	[SC8180X_LMX] = &lmx,
	[SC8180X_MMCX] = &mmcx,
	[SC8180X_MMCX_AO] = &mmcx_ao,
	[SC8180X_MSS] = &mss,
	[SC8180X_MX] = &mx,
	[SC8180X_MX_AO] = &mx_ao,
};

static const struct rpmhpd_desc sc8180x_desc = {
	.rpmhpds = sc8180x_rpmhpds,
	.num_pds = ARRAY_SIZE(sc8180x_rpmhpds),
};

/* SC8280xp RPMH powerdomains */
static struct rpmhpd *sc8280xp_rpmhpds[] = {
	[SC8280XP_CX] = &cx,
	[SC8280XP_CX_AO] = &cx_ao,
	[SC8280XP_EBI] = &ebi,
	[SC8280XP_GFX] = &gfx,
	[SC8280XP_LCX] = &lcx,
	[SC8280XP_LMX] = &lmx,
	[SC8280XP_MMCX] = &mmcx,
	[SC8280XP_MMCX_AO] = &mmcx_ao,
	[SC8280XP_MX] = &mx,
	[SC8280XP_MX_AO] = &mx_ao,
	[SC8280XP_MXC] = &mxc,
	[SC8280XP_MXC_AO] = &mxc_ao,
	[SC8280XP_NSP] = &nsp,
	[SC8280XP_QPHY] = &qphy,
};

static const struct rpmhpd_desc sc8280xp_desc = {
	.rpmhpds = sc8280xp_rpmhpds,
	.num_pds = ARRAY_SIZE(sc8280xp_rpmhpds),
};

/* Glymur RPMH powerdomains */
static struct rpmhpd *glymur_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GMXC] = &gmxc,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MSS] = &mss,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP] = &nsp,
	[RPMHPD_NSP2] = &nsp2,
};

static const struct rpmhpd_desc glymur_desc = {
	.rpmhpds = glymur_rpmhpds,
	.num_pds = ARRAY_SIZE(glymur_rpmhpds),
};

/* X1E80100 RPMH powerdomains */
static struct rpmhpd *x1e80100_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_GMXC] = &gmxc,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx,
	[RPMHPD_MMCX_AO] = &mmcx_ao,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_NSP] = &nsp,
};

static const struct rpmhpd_desc x1e80100_desc = {
	.rpmhpds = x1e80100_rpmhpds,
	.num_pds = ARRAY_SIZE(x1e80100_rpmhpds),
};

/* QCS8300 RPMH power domains */
static struct rpmhpd *qcs8300_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
	[RPMHPD_EBI] = &ebi,
	[RPMHPD_GFX] = &gfx,
	[RPMHPD_LCX] = &lcx,
	[RPMHPD_LMX] = &lmx,
	[RPMHPD_MMCX] = &mmcx_w_cx_parent,
	[RPMHPD_MMCX_AO] = &mmcx_ao_w_cx_parent,
	[RPMHPD_MX] = &mx,
	[RPMHPD_MX_AO] = &mx_ao,
	[RPMHPD_MXC] = &mxc,
	[RPMHPD_MXC_AO] = &mxc_ao,
	[RPMHPD_NSP0] = &nsp0,
	[RPMHPD_NSP1] = &nsp1,
};

static const struct rpmhpd_desc qcs8300_desc = {
	.rpmhpds = qcs8300_rpmhpds,
	.num_pds = ARRAY_SIZE(qcs8300_rpmhpds),
};

/* QCS615 RPMH powerdomains */
static struct rpmhpd *qcs615_rpmhpds[] = {
	[RPMHPD_CX] = &cx,
	[RPMHPD_CX_AO] = &cx_ao,
};

static const struct rpmhpd_desc qcs615_desc = {
	.rpmhpds = qcs615_rpmhpds,
	.num_pds = ARRAY_SIZE(qcs615_rpmhpds),
};

static const struct of_device_id rpmhpd_match_table[] = {
	{ .compatible = "qcom,eliza-rpmhpd", .data = &eliza_desc },
	{ .compatible = "qcom,glymur-rpmhpd", .data = &glymur_desc },
	{ .compatible = "qcom,hawi-rpmhpd", .data = &hawi_desc },
	{ .compatible = "qcom,kaanapali-rpmhpd", .data = &kaanapali_desc },
	{ .compatible = "qcom,kuno-rpmhpd", .data = &kuno_desc },
	{ .compatible = "qcom,milos-rpmhpd", .data = &milos_desc },
	{ .compatible = "qcom,nord-rpmhpd", .data = &nord_desc },
	{ .compatible = "qcom,qcs615-rpmhpd", .data = &qcs615_desc },
	{ .compatible = "qcom,qcs8300-rpmhpd", .data = &qcs8300_desc },
	{ .compatible = "qcom,qdu1000-rpmhpd", .data = &qdu1000_desc },
	{ .compatible = "qcom,sa8155p-rpmhpd", .data = &sa8155p_desc },
	{ .compatible = "qcom,sa8540p-rpmhpd", .data = &sa8540p_desc },
	{ .compatible = "qcom,sa8775p-rpmhpd", .data = &sa8775p_desc },
	{ .compatible = "qcom,sar2130p-rpmhpd", .data = &sar2130p_desc},
	{ .compatible = "qcom,sc7180-rpmhpd", .data = &sc7180_desc },
	{ .compatible = "qcom,sc7280-rpmhpd", .data = &sc7280_desc },
	{ .compatible = "qcom,sc8180x-rpmhpd", .data = &sc8180x_desc },
	{ .compatible = "qcom,sc8280xp-rpmhpd", .data = &sc8280xp_desc },
	{ .compatible = "qcom,sdm670-rpmhpd", .data = &sdm670_desc },
	{ .compatible = "qcom,sdm845-rpmhpd", .data = &sdm845_desc },
	{ .compatible = "qcom,sdx55-rpmhpd", .data = &sdx55_desc},
	{ .compatible = "qcom,sdx65-rpmhpd", .data = &sdx65_desc},
	{ .compatible = "qcom,sdx75-rpmhpd", .data = &sdx75_desc},
	{ .compatible = "qcom,sm4450-rpmhpd", .data = &sm4450_desc },
	{ .compatible = "qcom,sm6350-rpmhpd", .data = &sm6350_desc },
	{ .compatible = "qcom,sm7150-rpmhpd", .data = &sm7150_desc },
	{ .compatible = "qcom,sm7250-rpmhpd", .data = &sm7250_desc },
	{ .compatible = "qcom,sm8150-rpmhpd", .data = &sm8150_desc },
	{ .compatible = "qcom,sm8250-rpmhpd", .data = &sm8250_desc },
	{ .compatible = "qcom,sm8350-rpmhpd", .data = &sm8350_desc },
	{ .compatible = "qcom,sm8450-rpmhpd", .data = &sm8450_desc },
	{ .compatible = "qcom,sm8550-rpmhpd", .data = &sm8550_desc },
	{ .compatible = "qcom,sm8650-rpmhpd", .data = &sm8650_desc },
	{ .compatible = "qcom,sm8750-rpmhpd", .data = &sm8750_desc },
	{ .compatible = "qcom,x1e80100-rpmhpd", .data = &x1e80100_desc },
	{ }
};
MODULE_DEVICE_TABLE(of, rpmhpd_match_table);

static int rpmhpd_send_corner(struct rpmhpd *pd, int state,
			      unsigned int corner, bool sync)
{
	int ret;
	struct tcs_cmd cmd = {
		.addr = pd->addr,
		.data = corner,
	};

	/*
	 * Wait for an ack only when we are increasing the
	 * perf state of the power domain
	 */
	if (sync)
		ret = rpmh_write(pd->dev, state, &cmd, 1);
	else
		ret = rpmh_write_async(pd->dev, state, &cmd, 1);
	pd->vote_requests++;
	if (ret)
		pd->vote_errors++;
	return ret;
}

static void to_active_sleep(struct rpmhpd *pd, unsigned int corner,
			    unsigned int *active, unsigned int *sleep)
{
	*active = corner;

	if (pd->active_only || (pd->native_sleep_suppressed && pd->pd.device_count == 1))
		*sleep = 0;
	else
		*sleep = *active;
}

/*
 * This function is used to aggregate the votes across the active only
 * resources and its peers. The aggregated votes are sent to RPMh as
 * ACTIVE_ONLY votes (which take effect immediately), as WAKE_ONLY votes
 * (applied by RPMh on system wakeup) and as SLEEP votes (applied by RPMh
 * on system sleep).
 * We send ACTIVE_ONLY votes for resources without any peers. For others,
 * which have an active only peer, all 3 votes are sent.
 */
static int rpmhpd_aggregate_corner(struct rpmhpd *pd, unsigned int corner)
{
	int ret;
	struct rpmhpd *peer = pd->peer;
	unsigned int active_corner, sleep_corner;
	unsigned int this_active_corner = 0, this_sleep_corner = 0;
	unsigned int peer_active_corner = 0, peer_sleep_corner = 0;
	unsigned int peer_enabled_corner;

	if (pd->state_synced) {
		to_active_sleep(pd, corner, &this_active_corner, &this_sleep_corner);
	} else {
		/* Clamp to highest corner if sync_state hasn't happened */
		this_active_corner = pd->level_count - 1;
		this_sleep_corner = pd->level_count - 1;
	}

	if (peer && peer->enabled) {
		peer_enabled_corner = max(peer->corner, peer->enable_corner);
		to_active_sleep(peer, peer_enabled_corner, &peer_active_corner,
				&peer_sleep_corner);
	}

	active_corner = max(this_active_corner, peer_active_corner);
	active_corner = max(active_corner, pd->native_boot_corner);

#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_QCOM_RPMHPD)
	if (peer && pd->native_floor_sampled) {
		unsigned int wake_corner = max(active_corner, pd->native_wake_corner);

		sleep_corner = max(this_sleep_corner, peer_sleep_corner);
		sleep_corner = max(sleep_corner, pd->native_sleep_corner);
		ret = rpmh_native_arc_commit_states(pd->dev, pd->addr,
				active_corner, sleep_corner, wake_corner);
		pd->vote_requests += 3;
		if (ret) {
			pd->vote_errors++;
			return ret;
		}
		pd->active_corner = peer->active_corner = active_corner;
		return 0;
	}
#endif

	ret = rpmhpd_send_corner(pd, RPMH_ACTIVE_ONLY_STATE, active_corner,
				 active_corner > pd->active_corner);
	if (ret)
		return ret;

	pd->active_corner = active_corner;

	if (peer) {
		unsigned int wake_corner = max(active_corner, pd->native_wake_corner);

		peer->active_corner = active_corner;
		sleep_corner = max(this_sleep_corner, peer_sleep_corner);
		sleep_corner = max(sleep_corner, pd->native_sleep_corner);


		ret = rpmhpd_send_corner(pd, RPMH_WAKE_ONLY_STATE,
					 wake_corner, false);
		if (ret)
			return ret;

		return rpmhpd_send_corner(pd, RPMH_SLEEP_STATE, sleep_corner,
					  false);
	}

	return ret;
}

static int rpmhpd_power_on(struct generic_pm_domain *domain)
{
	struct rpmhpd *pd = domain_to_rpmhpd(domain);
	unsigned int corner;
	int ret;

	mutex_lock(&rpmhpd_lock);

	corner = max(pd->corner, pd->enable_corner);
	ret = rpmhpd_aggregate_corner(pd, corner);
	if (!ret)
		pd->enabled = true;

	mutex_unlock(&rpmhpd_lock);

	return ret;
}

static int rpmhpd_power_off(struct generic_pm_domain *domain)
{
	struct rpmhpd *pd = domain_to_rpmhpd(domain);
	int ret;

	mutex_lock(&rpmhpd_lock);

	ret = rpmhpd_aggregate_corner(pd, 0);
	if (!ret)
		pd->enabled = false;

	mutex_unlock(&rpmhpd_lock);

	return ret;
}

static int rpmhpd_set_performance_state(struct generic_pm_domain *domain,
					unsigned int level)
{
	struct rpmhpd *pd = domain_to_rpmhpd(domain);
	int ret, i;

	guard(mutex)(&rpmhpd_lock);

	for (i = 0; i < pd->level_count; i++)
		if (level <= pd->level[i])
			break;

	/*
	 * If the level requested is more than that supported by the
	 * max corner, just set it to max anyway.
	 */
	if (i == pd->level_count)
		i--;

	if (pd->enabled) {
		/* Ensure that the domain isn't turn off */
		if (i < pd->enable_corner)
			i = pd->enable_corner;

		ret = rpmhpd_aggregate_corner(pd, i);
		if (ret)
			return ret;
	}

	pd->corner = i;

	return 0;
}

static int rpmhpd_update_level_mapping(struct rpmhpd *rpmhpd)
{
	int i;
	const u16 *buf;

	buf = cmd_db_read_aux_data(rpmhpd->res_name, &rpmhpd->level_count);
	if (IS_ERR(buf))
		return PTR_ERR(buf);

	/* 2 bytes used for each command DB aux data entry */
	rpmhpd->level_count >>= 1;

	if (rpmhpd->level_count > RPMH_ARC_MAX_LEVELS)
		return -EINVAL;

	for (i = 0; i < rpmhpd->level_count; i++) {
		/*
		 * Most HW won't function properly at Retention. The minimum
		 * operational level is the first level above Retention. The
		 * small subset of HW that can operate at Retention isn't
		 * controlled by HLOS. Skip the Retention level to avoid HW
		 * failures when the PD is enabled without first having an
		 * explicit OPP level set.
		 */
		if (buf[i] == RPMH_REGULATOR_LEVEL_RETENTION)
			continue;

		rpmhpd->level[i] = buf[i];

		/* Remember the first corner with non-zero level */
		if (!rpmhpd->level[rpmhpd->enable_corner] && rpmhpd->level[i])
			rpmhpd->enable_corner = i;

		/*
		 * The AUX data may be zero padded.  These 0 valued entries at
		 * the end of the map must be ignored.
		 */
		if (i > 0 && rpmhpd->level[i] == 0) {
			rpmhpd->level_count = i;
			break;
		}
		pr_debug("%s: ARC hlvl=%2d --> vlvl=%4u\n", rpmhpd->res_name, i,
			 rpmhpd->level[i]);
	}

	return 0;
}


/*
 * ACPI PEP does not expose an OF genpd provider.  The board bridge may
 * register X1E RPMh resource metadata without issuing any voltage vote.
 */
static bool a14_rpmhpd_passive(const struct device *dev)
{
	return !dev->of_node &&
		device_property_read_bool(dev, "qcom,a14-acpi-x1e80100-passive");
}

static int a14_rpmhpd_preflight(struct device *dev,
				const struct rpmhpd_desc *desc)
{
	size_t i;
	int ret;

	for (i = 0; i < desc->num_pds; i++) {
		struct rpmhpd *pd = desc->rpmhpds[i];

		if (!pd)
			continue;
		if (!cmd_db_read_addr(pd->res_name)) {
			dev_err(dev, "ACPI RPMh domain absent: %s\n", pd->res_name);
			return -ENODEV;
		}
		if (cmd_db_read_slave_id(pd->res_name) != CMD_DB_HW_ARC)
			return dev_err_probe(dev, -EINVAL,
					     "ACPI RPMh domain is not ARC: %s\n",
					     pd->res_name);
		ret = rpmhpd_update_level_mapping(pd);
		if (ret)
			return dev_err_probe(dev, ret,
					     "ACPI RPMh levels unavailable: %s\n",
					     pd->res_name);
	}
	return 0;
}

/* Native A14 ACPI consumers; the built-in supplier has machine lifetime. */
static struct device *a14_lpass_supplier;
static DEFINE_MUTEX(a14_lpass_lock);

/*
 * The passive ACPI supplier deliberately skips global sync_state: unrelated
 * resources still belong to firmware. Only a first native LCX/LMX consumer
 * may opt its idle domain into normal voting. This changes software metadata
 * only, and must not submit the zero vote used by the global sync callback.
 */
static int a14_lpass_pd_prepare(struct rpmhpd *pd)
{
	guard(mutex)(&rpmhpd_lock);

	if ((pd != &lcx && pd != &lmx) || pd->dev != a14_lpass_supplier ||
	    pd->peer || pd->parent)
		return -ENODEV;
	if (!pd->level_count || pd->level_count > RPMH_ARC_MAX_LEVELS ||
	    !pd->enable_corner || pd->enable_corner >= pd->level_count ||
	    pd->level[0] || !pd->level[pd->enable_corner])
		return -EINVAL;
	if (pd->state_synced)
		return 0;
	if (pd->enabled || pd->corner || pd->active_corner || pd->pd.device_count)
		return -EBUSY;

	pd->state_synced = true;
	return 0;
}

/* USB shares CX with firmware-owned clients. Preserve the observed ARC
 * floor until those clients hand over their contracts; USB owns only its
 * additional NOM request. No global sync_state or maximum-corner clamp.
 */
static int a14_rpmhpd_validate_floor_pair(u32 active, size_t levels,
					u32 *sleep, u32 *wake, int ret)
{
	if (!ret && (*sleep >= levels || *wake >= levels ||
		     *sleep > *wake || *sleep > active))
		ret = -ERANGE;
	if (ret) {
		*sleep = active;
		*wake = active;
	}
	return ret;
}

/* Resolve each inherited state independently; errors never authorize release. */
static int __maybe_unused a14_rpmhpd_resolve_floors(u32 active, size_t levels,
				     int sr, int wr, u32 *sleep, u32 *wake)
{
	if (!sr && (*sleep >= levels || *sleep > active))
		sr = -ERANGE;
	if (!wr && *wake >= levels)
		wr = -ERANGE;
	if (sr)
		*sleep = active;
	if (wr)
		*wake = active;
	*wake = max(*wake, active);
	if (sr && sr != -ENOENT)
		return sr;
	if (wr && wr != -ENOENT)
		return wr;
	return sr ? sr : wr;
}

static void a14_rpmhpd_set_inherited_floors(struct rpmhpd *pd, u32 active)
{
	u32 sleep = 0, wake = 0;
	int ret;

	/* If the firmware did not provide an explicit pair, keep the active floor. */
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_QCOM_RPMHPD)
	{
		int sr, wr;

		sr = rpmh_native_inherited_state(pd->dev, pd->addr, RPMH_SLEEP_STATE, &sleep);
		wr = rpmh_native_inherited_state(pd->dev, pd->addr, RPMH_WAKE_ONLY_STATE, &wake);
		ret = a14_rpmhpd_resolve_floors(active, pd->level_count, sr, wr, &sleep, &wake);
		if (!ret)
			ret = a14_rpmhpd_validate_floor_pair(active, pd->level_count, &sleep, &wake, 0);
	}
#else
	ret = rpmh_get_inherited_votes(pd->dev, pd->addr, &sleep, &wake);
	ret = a14_rpmhpd_validate_floor_pair(active, pd->level_count, &sleep, &wake, ret);
#endif
	pd->native_floor_error = pd->peer->native_floor_error = ret;
	pd->native_floor_sampled = pd->peer->native_floor_sampled = true;
	if (ret)
		dev_info(pd->dev, "A14 ARC %s: incomplete or invalid inherited pair (%d); active floor %u\n",
			 pd->res_name, ret, active);
	pd->native_boot_corner = pd->peer->native_boot_corner = active;
	pd->native_sleep_corner = pd->peer->native_sleep_corner = sleep;
	pd->native_wake_corner = pd->peer->native_wake_corner = wake;
	dev_info(pd->dev, "A14 ARC %s: active=%u sleep=%u wake=%u\n",
		 pd->res_name, active, sleep, wake);
}

struct generic_pm_domain *qcom_x1e_usb_cx_domain(void)
{
	struct tcs_cmd cmd;
	int ret;

	if (!qcom_x1e_acpi_usb_enabled())
		return ERR_PTR(-ENODEV);
	guard(mutex)
		(&a14_lpass_lock);
	if (!a14_lpass_supplier)
		return ERR_PTR(-EPROBE_DEFER);
	guard(mutex)
		(&rpmhpd_lock);
	if (cx.dev != a14_lpass_supplier || cx.parent || cx.peer != &cx_ao)
		return ERR_PTR(-ENODEV);
	if (!cx.state_synced) {
		cmd = (struct tcs_cmd){ .addr = cx.addr };
		ret = rpmh_read(cx.dev, &cmd);
		if (ret)
			return ERR_PTR(ret);
		if (cmd.data >= cx.level_count)
			return ERR_PTR(-ERANGE);
		a14_rpmhpd_set_inherited_floors(&cx, cmd.data);
		cx.state_synced = true;
		cx_ao.state_synced = true;
	}
	return &cx.pd;
}
EXPORT_SYMBOL_GPL(qcom_x1e_usb_cx_domain);

/*
 * A14 native ACPI display: a distinct MMCX performance vote, using the
 * same RPMh ARC provider and level mapping as the Hamoa DT OPP table.
 * Never globally sync or lower the firmware's observed boot floor.
 * This is only called for the explicitly opt-in DPU DVFS boot path.
 */
int qcom_a14_dpu_mmcx_vote_init(struct device *consumer);
int qcom_a14_dpu_mmcx_vote(unsigned int level);
int qcom_x1e_dpu_mmcx_retain(struct device *consumer);

static struct device *a14_dpu_mmcx_vote_dev;
static bool a14_dpu_mmcx_floor_valid;
static bool a14_dpu_mmcx_quarantined;

/* The native supplier owns these two domains for the machine lifetime. */
static bool a14_dpu_mmcx_quiescent(void)
{
	return !mmcx.enabled && !mmcx_ao.enabled && !mmcx.corner &&
	       !mmcx_ao.corner && mmcx.active_corner == mmcx_ao.active_corner &&
	       mmcx.active_corner <= mmcx.native_boot_corner;
}

static int a14_dpu_mmcx_prepare(struct device *consumer)
{
	struct tcs_cmd cmd;
	int ret;

	mutex_lock(&rpmhpd_lock);
	if (mmcx.dev != a14_lpass_supplier || mmcx_ao.dev != a14_lpass_supplier ||
	    mmcx.parent || mmcx_ao.parent || mmcx.peer != &mmcx_ao ||
	    mmcx_ao.peer != &mmcx || mmcx.addr != mmcx_ao.addr ||
	    !mmcx.level_count || mmcx.level_count > RPMH_ARC_MAX_LEVELS ||
	    mmcx_ao.level_count != mmcx.level_count ||
	    !mmcx.enable_corner || mmcx.enable_corner >= mmcx.level_count ||
	    mmcx_ao.enable_corner != mmcx.enable_corner ||
	    memcmp(mmcx.level, mmcx_ao.level, mmcx.level_count * sizeof(mmcx.level[0])) ||
	    mmcx.level[mmcx.level_count - 1] < RPMH_REGULATOR_LEVEL_NOM_L1 ||
	    mmcx.pd.device_count || mmcx_ao.pd.device_count ||
	    !a14_dpu_mmcx_quiescent()) {
		ret = -ENODEV;
		goto out;
	}
	if (a14_dpu_mmcx_floor_valid) {
		ret = mmcx.state_synced && mmcx_ao.state_synced &&
		      mmcx.native_boot_corner < mmcx.level_count &&
		      mmcx.native_boot_corner == mmcx_ao.native_boot_corner ? 0 : -EINVAL;
		goto out;
	}
	if (mmcx.state_synced || mmcx_ao.state_synced ||
	    mmcx.native_boot_corner || mmcx_ao.native_boot_corner ||
	    mmcx.active_corner || mmcx_ao.active_corner) {
		ret = -ENODEV;
		goto out;
	}
	cmd = (struct tcs_cmd){ .addr = mmcx.addr };
	ret = rpmh_read(mmcx.dev, &cmd);
	if (ret)
		goto out;
	if (cmd.data >= mmcx.level_count) {
		ret = -ERANGE;
		goto out;
	}
	a14_rpmhpd_set_inherited_floors(&mmcx, cmd.data);
	mmcx.state_synced = true;
	mmcx_ao.state_synced = true;
	a14_dpu_mmcx_floor_valid = true;
	dev_info(consumer, "A14 DPU MMCX: native ARC boot floor=%u level=%u\n",
		 cmd.data, mmcx.level[cmd.data]);
out:
	mutex_unlock(&rpmhpd_lock);
	return ret;
}

/* Called under a14_lpass_lock; retain an object still owned by genpd. */
static void a14_dpu_mmcx_quarantine(struct device *dev, int ret)
{
	a14_dpu_mmcx_vote_dev = dev;
	a14_dpu_mmcx_quarantined = true;
	dev_err(dev, "A14 DPU MMCX: uncertain vote or detach (%d); retaining device\n", ret);
}

static void a14_dpu_mmcx_detach(struct device *dev)
{
	int ret = pm_genpd_remove_device(dev);

	if (ret) {
		a14_dpu_mmcx_quarantine(dev, ret);
		return;
	}
	if (a14_dpu_mmcx_vote_dev == dev)
		a14_dpu_mmcx_vote_dev = NULL;
	platform_device_unregister(to_platform_device(dev));
}

static void a14_dpu_mmcx_release_locked(struct device *dev)
{
	bool quiescent;
	int ret;

	if (a14_dpu_mmcx_vote_dev != dev || a14_dpu_mmcx_quarantined)
		return;
	ret = pm_runtime_put_sync_suspend(dev);
	if (ret < 0) {
		pm_runtime_get_noresume(dev);
		a14_dpu_mmcx_quarantine(dev, ret);
		return;
	}
	mutex_lock(&rpmhpd_lock);
	quiescent = a14_dpu_mmcx_quiescent() &&
		    mmcx.active_corner == mmcx.native_boot_corner;
	mutex_unlock(&rpmhpd_lock);
	if (!quiescent) {
		a14_dpu_mmcx_quarantine(dev, -EIO);
		return;
	}
	mutex_lock(&rpmhpd_lock);
	mmcx.native_sleep_suppressed = false;
	mutex_unlock(&rpmhpd_lock);
	pm_runtime_disable(dev);
	a14_dpu_mmcx_detach(dev);
}

static void a14_dpu_mmcx_pd_release(void *data)
{
	mutex_lock(&a14_lpass_lock);
	a14_dpu_mmcx_release_locked(data);
	mutex_unlock(&a14_lpass_lock);
}

int qcom_a14_dpu_mmcx_vote_init(struct device *consumer)
{
	struct platform_device *pdev;
	int ret;

	if (!consumer || consumer->of_node || !qcom_a14_acpi_ipc_enabled() ||
	    !device_property_read_bool(consumer, "qcom,dpu-managed-dvfs"))
		return -ENODEV;

	mutex_lock(&a14_lpass_lock);
	if (!a14_lpass_supplier) {
		ret = -EPROBE_DEFER;
		goto out;
	}
	if (a14_dpu_mmcx_vote_dev || a14_dpu_mmcx_quarantined) {
		ret = -EBUSY;
		goto out;
	}
	ret = a14_dpu_mmcx_prepare(consumer);
	if (ret)
		goto out;
	pdev = platform_device_alloc("a14-dpu-mmcx-vote", PLATFORM_DEVID_AUTO);
	if (!pdev) {
		ret = -ENOMEM;
		goto out;
	}
	pdev->dev.parent = consumer;
	ret = platform_device_add(pdev);
	if (ret) {
		platform_device_put(pdev);
		goto out;
	}
	ret = pm_genpd_add_device(&mmcx.pd, &pdev->dev);
	if (ret) {
		platform_device_unregister(pdev);
		goto out;
	}
	ret = pm_runtime_set_suspended(&pdev->dev);
	if (ret) {
		a14_dpu_mmcx_detach(&pdev->dev);
		goto out;
	}
	pm_runtime_enable(&pdev->dev);
	ret = pm_runtime_resume_and_get(&pdev->dev);
	if (ret) {
		a14_dpu_mmcx_quarantine(&pdev->dev, ret);
		goto out;
	}
	a14_dpu_mmcx_vote_dev = &pdev->dev;
	ret = dev_pm_genpd_set_performance_state(a14_dpu_mmcx_vote_dev,
						  RPMH_REGULATOR_LEVEL_SVS);
	if (ret) {
		a14_dpu_mmcx_quarantine(&pdev->dev, ret);
		goto out;
	}
	ret = devm_add_action(consumer, a14_dpu_mmcx_pd_release, &pdev->dev);
	if (ret) {
		a14_dpu_mmcx_release_locked(&pdev->dev);
		goto out;
	}
	dev_info(consumer, "A14 DPU MMCX: ARC voting available\n");
out:
	mutex_unlock(&a14_lpass_lock);
	return ret;
}

/* The active/wake corner and the inherited sleep floor remain unchanged. */
static int a14_rpmhpd_system_sleep(struct rpmhpd *pd, bool sleep)
{
	bool old = pd->native_sleep_suppressed;
	unsigned int corner = pd->enabled ? max(pd->corner, pd->enable_corner) : 0;
	int ret;

	lockdep_assert_held(&rpmhpd_lock);
	if (old == sleep)
		return 0;
	if (!pd->state_synced || !pd->native_floor_sampled || !pd->peer)
		return -ENODEV;
	if (sleep && ((pd->native_floor_error && pd->native_floor_error != -ENOENT) ||
		      pd->active_only || pd->pd.device_count != 1 ||
		      pd->peer->pd.device_count || pd->peer->enabled))
		return 0;
	pd->native_sleep_suppressed = sleep;
	ret = rpmhpd_aggregate_corner(pd, corner);
	if (ret)
		pd->native_sleep_suppressed = old;
	return ret;
}

int qcom_a14_dpu_mmcx_system_sleep(struct device *consumer, bool sleep);
int qcom_a14_dpu_mmcx_system_sleep(struct device *consumer, bool sleep)
{
	int ret = 0;

	if (!consumer || consumer->of_node)
		return 0;
	mutex_lock(&a14_lpass_lock);
	if (!a14_dpu_mmcx_vote_dev || a14_dpu_mmcx_quarantined ||
	    a14_dpu_mmcx_vote_dev->parent != consumer)
		goto out;
#ifdef CONFIG_PM_SLEEP
	if (sleep && (!consumer->power.is_suspended ||
		      !pm_runtime_status_suspended(consumer) ||
		      device_may_wakeup(consumer) || device_wakeup_path(consumer)))
		goto out;
#endif
	mutex_lock(&rpmhpd_lock);
	ret = a14_rpmhpd_system_sleep(&mmcx, sleep);
	mutex_unlock(&rpmhpd_lock);
out:
	mutex_unlock(&a14_lpass_lock);
	return ret;
}

#if IS_BUILTIN(CONFIG_QCOM_RPMHPD)
int qcom_a14_usb_cx_system_sleep(struct device *supplier, bool sleep)
{
	int ret = 0;

	if (!supplier || supplier->of_node ||
	    strcmp(dev_name(supplier), "x1e-usb-domain.3407") ||
	    supplier->pm_domain != &cx.pd.domain || !supplier->parent ||
	    strcmp(dev_name(supplier->parent), "x1e-acpi-usb"))
		return 0;
	mutex_lock(&rpmhpd_lock);
	ret = a14_rpmhpd_system_sleep(&cx, sleep);
	mutex_unlock(&rpmhpd_lock);
	return ret;
}
#endif

int qcom_a14_dpu_mmcx_vote(unsigned int level)
{
	int ret;

	switch (level) {
	case RPMH_REGULATOR_LEVEL_LOW_SVS:
	case RPMH_REGULATOR_LEVEL_SVS:
	case RPMH_REGULATOR_LEVEL_SVS_L1:
	case RPMH_REGULATOR_LEVEL_NOM:
	case RPMH_REGULATOR_LEVEL_NOM_L1:
		break;
	default:
		return -EINVAL;
	}
	mutex_lock(&a14_lpass_lock);
	if (!a14_dpu_mmcx_vote_dev || a14_dpu_mmcx_quarantined)
		ret = -ENODEV;
	else
		ret = dev_pm_genpd_set_performance_state(a14_dpu_mmcx_vote_dev, level);
	mutex_unlock(&a14_lpass_lock);
	return ret;
}

int qcom_x1e_dpu_mmcx_retain(struct device *consumer)
{
	int ret = -ENODEV;

	mutex_lock(&a14_lpass_lock);
	if (a14_dpu_mmcx_vote_dev && consumer &&
	    a14_dpu_mmcx_vote_dev->parent == consumer) {
		a14_dpu_mmcx_quarantine(a14_dpu_mmcx_vote_dev, -EIO);
		ret = 0;
	}
	mutex_unlock(&a14_lpass_lock);
	return ret;
}

static void a14_lpass_pd_release(void *data)
{
	struct device *dev = data;
	int ret;

	pm_runtime_disable(dev);
	ret = pm_genpd_remove_device(dev);
	if (ret) {
		/* Keep the object alive if the genpd still references it. */
		dev_err(dev, "native LPASS domain detach failed: %d; retaining device\n", ret);
		return;
	}
	platform_device_unregister(to_platform_device(dev));
}

struct device *devm_qcom_a14_lpass_pd_get(struct device *consumer,
                                        enum qcom_a14_lpass_domain id)
{
	struct generic_pm_domain *domain;
	struct platform_device *pdev;
	int ret;

	if (!consumer || consumer->of_node || !qcom_a14_acpi_ipc_enabled())
		return ERR_PTR(-ENODEV);
	if (id != QCOM_A14_LCX && id != QCOM_A14_LMX)
		return ERR_PTR(-EINVAL);
	mutex_lock(&a14_lpass_lock);
	if (!a14_lpass_supplier) {
		ret = -EPROBE_DEFER;
		goto unlock;
	}
	domain = id == QCOM_A14_LCX ? &lcx.pd : &lmx.pd;
	ret = a14_lpass_pd_prepare(id == QCOM_A14_LCX ? &lcx : &lmx);
	if (ret)
		goto unlock;
	pdev = platform_device_alloc("a14-lpass-domain", PLATFORM_DEVID_AUTO);
	if (!pdev) {
		ret = -ENOMEM;
		goto unlock;
	}
	pdev->dev.parent = consumer;
	ret = platform_device_add(pdev);
	if (ret) {
		platform_device_put(pdev);
		goto unlock;
	}
	ret = pm_genpd_add_device(domain, &pdev->dev);
	if (ret) {
		platform_device_unregister(pdev);
		goto unlock;
	}
	ret = pm_runtime_set_suspended(&pdev->dev);
	if (ret) {
		a14_lpass_pd_release(&pdev->dev);
		goto unlock;
	}
	pm_runtime_enable(&pdev->dev);
	ret = devm_add_action_or_reset(consumer, a14_lpass_pd_release, &pdev->dev);
	mutex_unlock(&a14_lpass_lock);
	return ret ? ERR_PTR(ret) : &pdev->dev;
unlock:
	mutex_unlock(&a14_lpass_lock);
	return ERR_PTR(ret);
}
EXPORT_SYMBOL_GPL(devm_qcom_a14_lpass_pd_get);

int qcom_a14_lpass_pd_snapshot(struct device *dev,
			      struct qcom_a14_lpass_pd_state *state)
{
	struct rpmhpd *pd;

	if (!dev || !state || !qcom_a14_acpi_ipc_enabled())
		return -EINVAL;
	if (dev->pm_domain == &lcx.pd.domain)
		pd = &lcx;
	else if (dev->pm_domain == &lmx.pd.domain)
		pd = &lmx;
	else
		return -ENODEV;

	guard(mutex)(&rpmhpd_lock);
	if (pd->dev != a14_lpass_supplier ||
	    pd->enable_corner >= pd->level_count ||
	    pd->level_count > RPMH_ARC_MAX_LEVELS)
		return -ENODEV;
	*state = (struct qcom_a14_lpass_pd_state) {
		.state_synced = pd->state_synced,
		.enabled = pd->enabled,
		.corner = pd->corner,
		.active_corner = pd->active_corner,
		.enable_corner = pd->enable_corner,
		.min_level = pd->level[pd->enable_corner],
		.max_level = pd->level[pd->level_count - 1],
		.level_count = pd->level_count,
		.vote_requests = pd->vote_requests,
		.vote_errors = pd->vote_errors,
	};
	return 0;
}
EXPORT_SYMBOL_GPL(qcom_a14_lpass_pd_snapshot);

#ifndef MODULE
static bool a14_camera_power_test;
static bool a14_camera_power_passed;
static bool a14_camera_power_uncertain;

static int __init a14_camera_power_test_setup(char *value)
{
	return !kstrtobool(value, &a14_camera_power_test);
}
__setup("a14.acpi.camcc_power_test=", a14_camera_power_test_setup);

static int a14_camera_read_corner(struct rpmhpd *pd, unsigned int *corner)
{
	struct tcs_cmd cmd = { .addr = pd->addr };
	int ret;

	if (pd->dev != a14_lpass_supplier || !pd->addr ||
	    !pd->level_count || pd->level_count > RPMH_ARC_MAX_LEVELS)
		return -ENODEV;
	ret = rpmh_read(pd->dev, &cmd);
	if (ret)
		return ret;
	if (cmd.data >= pd->level_count)
		return -ERANGE;
	*corner = cmd.data;
	return 0;
}

static int a14_camera_read_corners(unsigned int corners[2])
{
	int ret;

	guard(mutex)(&rpmhpd_lock);
	ret = a14_camera_read_corner(&mxc, &corners[0]);
	if (ret)
		return ret;
	return a14_camera_read_corner(&mmcx, &corners[1]);
}

static int a14_camera_prepare_mxc(unsigned int floor)
{
	guard(mutex)(&rpmhpd_lock);
	/* X1E80100 does not expose MXC's active-only peer as a genpd. */
	if (mxc.dev != a14_lpass_supplier || mxc.parent || !mxc.addr ||
	    mxc.peer != &mxc_ao || mxc_ao.peer != &mxc ||
	    mxc_ao.dev || mxc_ao.enabled || mxc_ao.pd.device_count ||
	    !mxc.level_count || floor >= mxc.level_count ||
	    mxc.level[mxc.level_count - 1] < RPMH_REGULATOR_LEVEL_LOW_SVS ||
	    mxc.pd.device_count || mxc.enabled || mxc.corner)
		return -EINVAL;
	if (mxc.state_synced)
		return mxc.native_boot_corner == floor ? 0 : -EBUSY;

	mxc.native_boot_corner = floor;
	mxc.state_synced = true;
	return 0;
}

static int a14_camera_vote_get(struct device *parent, struct rpmhpd *pd,
			       struct platform_device **vote)
{
	struct platform_device *pdev;
	int ret;

	pdev = platform_device_register_data(parent, "a14-camera-arc-vote",
					     PLATFORM_DEVID_AUTO, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	ret = pm_genpd_add_device(&pd->pd, &pdev->dev);
	if (ret)
		goto unregister;

	ret = pm_runtime_set_suspended(&pdev->dev);
	if (ret)
		goto detach;
	pm_runtime_enable(&pdev->dev);
	ret = dev_pm_genpd_set_performance_state(&pdev->dev,
						 RPMH_REGULATOR_LEVEL_LOW_SVS);
	if (ret) {
		pm_runtime_disable(&pdev->dev);
		goto detach;
	}

	ret = pm_runtime_resume_and_get(&pdev->dev);
	if (ret) {
		/* RPMh may have applied an active vote before reporting an error. */
		a14_camera_power_uncertain = true;
		dev_err(parent, "%s resume failed (%d), retaining vote device\n",
			pd->res_name, ret);
		return ret;
	}
	*vote = pdev;
	return 0;

detach:
	if (pm_genpd_remove_device(&pdev->dev)) {
		a14_camera_power_uncertain = true;
		dev_err(parent, "%s detach failed, retaining vote device\n", pd->res_name);
		return ret;
	}
unregister:
	platform_device_unregister(pdev);
	return ret;
}

static int a14_camera_vote_put(struct platform_device *vote)
{
	int ret;

	if (!vote)
		return 0;
	ret = pm_runtime_put_sync_suspend(&vote->dev);
	if (ret < 0) {
		pm_runtime_get_noresume(&vote->dev);
		goto uncertain;
	}
	pm_runtime_disable(&vote->dev);
	ret = pm_genpd_remove_device(&vote->dev);
	if (ret)
		goto uncertain;

	platform_device_unregister(vote);
	return 0;

uncertain:
	a14_camera_power_uncertain = true;
	dev_err(&vote->dev, "camera power release failed (%d), retaining device\n", ret);
	return ret;
}

static int a14_camera_read_camcc(struct device *dev)
{
	/* TITAN_TOP GDSCR, in the X1E80100 CAMCC aperture. */
	const resource_size_t reg = 0x0ade0000 + 0x13a6c;
	void __iomem *base;
	u32 status;

	if (!request_mem_region(reg, sizeof(status), "a14-camcc-preflight"))
		return -EBUSY;
	base = ioremap(reg, sizeof(status));
	if (!base) {
		release_mem_region(reg, sizeof(status));
		return -ENOMEM;
	}
	status = readl(base);
	iounmap(base);
	release_mem_region(reg, sizeof(status));

	dev_info(dev, "A14 CAMCC: TITAN_TOP GDSCR=%#010x\n", status);
	return status == U32_MAX ? -EIO : 0;
}

static int a14_camera_run_power_test(struct device *dev, struct regmap *map,
				    struct clk *iface, bool read_camcc)
{
	struct platform_device *mx = NULL, *mmx = NULL;
	unsigned int initial[2], active[2], final[2], cbcr;
	const unsigned int cbcr_mask = BIT(31) | BIT(0);
	int ret, check, drop;
	bool enabled = false;

	if (!a14_dpu_mmcx_floor_valid || a14_dpu_mmcx_quarantined ||
	    !mmcx.state_synced || !mmcx_ao.state_synced ||
	    mmcx.dev != dev || mmcx_ao.dev != dev)
		return -EAGAIN;
	ret = regmap_read(map, 0, &cbcr);
	if (ret)
		return ret;
	if ((cbcr & cbcr_mask) != BIT(31))
		return -EBUSY;

	ret = a14_camera_read_corners(initial);
	if (ret)
		return dev_err_probe(dev, ret, "A14 camera ARC: starting readback failed\n");
	ret = a14_camera_prepare_mxc(initial[0]);
	if (ret)
		return dev_err_probe(dev, ret, "A14 camera ARC: MXC topology check failed\n");

	ret = a14_camera_vote_get(dev, &mxc, &mx);
	if (ret)
		goto release;
	ret = a14_camera_vote_get(dev, &mmcx, &mmx);
	if (ret)
		goto release;

	ret = a14_camera_read_corners(active);
	if (ret)
		goto release;
	dev_info(dev, "A14 camera ARC: request=64 MXC=%u->%u MMCX=%u->%u\n",
		 mxc.level[initial[0]], mxc.level[active[0]],
		 mmcx.level[initial[1]], mmcx.level[active[1]]);
	if (mxc.level[active[0]] < RPMH_REGULATOR_LEVEL_LOW_SVS ||
	    mmcx.level[active[1]] < RPMH_REGULATOR_LEVEL_LOW_SVS ||
	    active[0] < initial[0] || active[1] < initial[1]) {
		ret = -EIO;
		goto release;
	}

	ret = clk_prepare_enable(iface);
	if (!ret) {
		enabled = true;
		ret = regmap_read_poll_timeout(map, 0, cbcr,
					       (cbcr & cbcr_mask) == BIT(0), 10, 1000);
		if (!ret) {
			dev_info(dev, "A14 camera AHB: running CBCR=%#010x\n", cbcr);
			if (read_camcc)
				ret = a14_camera_read_camcc(dev);
		}
	}
	if (enabled)
		clk_disable_unprepare(iface);
	check = regmap_read_poll_timeout(map, 0, cbcr,
					 (cbcr & cbcr_mask) == BIT(31), 10, 1000);
	if (check) {
		a14_camera_power_uncertain = true;
		dev_err(dev, "A14 camera AHB: gate did not stop (%d), retaining power\n",
			check);
		return check;
	}
	dev_info(dev, "A14 camera AHB: stopped CBCR=%#010x\n", cbcr);

release:
	drop = a14_camera_vote_put(mmx);
	check = a14_camera_vote_put(mx);
	if (!drop)
		drop = check;
	check = a14_camera_read_corners(final);
	if (check) {
		a14_camera_power_uncertain = true;
		dev_err(dev, "A14 camera ARC: release readback failed (%d)\n", check);
		return ret ?: drop ?: check;
	}

	dev_info(dev, "A14 camera ARC: released MXC=%u MMCX=%u\n",
		 mxc.level[final[0]], mmcx.level[final[1]]);
	if (final[0] != initial[0] || final[1] != initial[1]) {
		dev_err(dev, "A14 camera ARC: starting votes were not restored\n");
		a14_camera_power_uncertain = true;
		return ret ?: drop ?: -EIO;
	}
	return ret ?: drop;
}

static ssize_t camera_power_test_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct device *gcc;
	struct resource *res;
	struct regmap *map;
	struct clk *iface;
	bool read_camcc;
	int ret;

	if (sysfs_streq(buf, "1"))
		read_camcc = false;
	else if (sysfs_streq(buf, "2"))
		read_camcc = true;
	else
		return -EINVAL;

	guard(mutex)(&a14_lpass_lock);
	if (a14_camera_power_uncertain || (read_camcc && !a14_camera_power_passed))
		return -EPERM;
	gcc = bus_find_device_by_name(&platform_bus_type, NULL, "gcc-x1e80100.2");
	if (!gcc)
		return -ENODEV;
	device_lock(gcc);
	res = platform_get_resource(to_platform_device(gcc), IORESOURCE_MEM, 0);
	map = dev_get_regmap(gcc, NULL);
	if (!res || res->start != 0x00126004 || res->end != 0x0012601f ||
	    !map || !gcc->driver ||
	    !device_property_read_bool(gcc, "qcom,a14-acpi-gcc-camera")) {
		ret = -ENODEV;
		goto put_gcc;
	}
	iface = clk_get_sys("camcc-x1e80100", "iface");
	if (IS_ERR(iface)) {
		ret = PTR_ERR(iface);
		goto put_gcc;
	}
	ret = a14_camera_run_power_test(dev, map, iface, read_camcc);
	clk_put(iface);
	if (!ret) {
		a14_camera_power_passed = true;
		dev_info(dev, "A14 camera power test: phase=%u passed\n", read_camcc ? 2 : 1);
	}
put_gcc:
	device_unlock(gcc);
	put_device(gcc);
	if (ret)
		return ret;
	return count;
}
static DEVICE_ATTR_WO(camera_power_test);

int qcom_a14_camcc_power_on(struct platform_device *votes[2])
{
	unsigned int initial[2], active[2];
	int ret;

	guard(mutex)(&a14_lpass_lock);
	if (a14_camera_power_uncertain)
		return -EIO;
	if (!a14_lpass_supplier || !a14_dpu_mmcx_floor_valid ||
	    a14_dpu_mmcx_quarantined || !mmcx.state_synced || !mmcx_ao.state_synced)
		return -EPROBE_DEFER;
	ret = a14_camera_read_corners(initial);
	if (ret)
		return ret;
	ret = a14_camera_prepare_mxc(initial[0]);
	if (ret)
		return ret;
	ret = a14_camera_vote_get(a14_lpass_supplier, &mxc, &votes[0]);
	if (ret)
		return ret;
	ret = a14_camera_vote_get(a14_lpass_supplier, &mmcx, &votes[1]);
	if (ret)
		goto release;
	ret = a14_camera_read_corners(active);
	if (ret)
		goto release;
	if (mxc.level[active[0]] < RPMH_REGULATOR_LEVEL_LOW_SVS ||
	    mmcx.level[active[1]] < RPMH_REGULATOR_LEVEL_LOW_SVS ||
	    active[0] < initial[0] || active[1] < initial[1]) {
		ret = -EIO;
		goto release;
	}
	return 0;

release:
	a14_camera_vote_put(votes[1]);
	a14_camera_vote_put(votes[0]);
	votes[0] = NULL;
	votes[1] = NULL;
	return ret;
}

int qcom_a14_camcc_power_off(struct platform_device *votes[2])
{
	int ret, second;

	guard(mutex)(&a14_lpass_lock);
	ret = a14_camera_vote_put(votes[1]);
	second = a14_camera_vote_put(votes[0]);
	votes[0] = NULL;
	votes[1] = NULL;
	return ret ?: second;
}


static void a14_camera_add_test(struct device *dev)
{
	const char *model = dmi_get_system_info(DMI_PRODUCT_NAME);
	int ret;

	if (!a14_camera_power_test || !model ||
	    strcmp(model, "ASUS Zenbook A14 UX3407RA_UX3407RA") ||
	    !qcom_a14_acpi_ipc_enabled())
		return;
	ret = device_create_file(dev, &dev_attr_camera_power_test);
	if (ret)
		dev_warn(dev, "A14 camera power test unavailable (%d)\n", ret);
}
#else
static inline void a14_camera_add_test(struct device *dev) { }
#endif


/* Read the cached software policy only; no RPMh transaction is issued. */
static ssize_t native_arc_floors_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct rpmhpd *domains[] = { &cx, &mmcx };
	int len = 0, i;

	guard(mutex)(&rpmhpd_lock);
	for (i = 0; i < ARRAY_SIZE(domains); i++) {
		struct rpmhpd *pd = domains[i];

		if (pd->dev != dev || !pd->native_floor_sampled) {
			len += sysfs_emit_at(buf, len, "%s sampled=0\n", pd->res_name);
			continue;
		}
		len += sysfs_emit_at(buf, len,
			"%s sampled=1 pair_error=%d addr=0x%x active_floor=%u sleep_floor=%u wake_floor=%u active_request=%u normal_enabled=%u normal_corner=%u ao_enabled=%u ao_corner=%u requests=%u errors=%u\n",
			pd->res_name, pd->native_floor_error, pd->addr,
			pd->native_boot_corner, pd->native_sleep_corner,
			pd->native_wake_corner, pd->active_corner, pd->enabled,
			pd->corner, pd->peer->enabled, pd->peer->corner,
			pd->vote_requests + pd->peer->vote_requests,
			pd->vote_errors + pd->peer->vote_errors);
	}
	return len;
}
static DEVICE_ATTR_RO(native_arc_floors);

static struct attribute *native_arc_attrs[] = {
	&dev_attr_native_arc_floors.attr,
	NULL,
};
static const struct attribute_group native_arc_group = {
	.attrs = native_arc_attrs,
};

static int rpmhpd_probe(struct platform_device *pdev)
{
	int i, ret;
	size_t num_pds;
	struct device *dev = &pdev->dev;
	struct genpd_onecell_data *data;
	struct rpmhpd **rpmhpds;
	const struct rpmhpd_desc *desc;

	desc = a14_rpmhpd_passive(dev) ? &x1e80100_desc :
		of_device_get_match_data(dev);
	if (!desc)
		return -EINVAL;
	if (a14_rpmhpd_passive(dev)) {
		ret = a14_rpmhpd_preflight(dev, desc);
		if (ret)
			return ret;
	}

	rpmhpds = desc->rpmhpds;
	num_pds = desc->num_pds;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->domains = devm_kcalloc(dev, num_pds, sizeof(*data->domains),
				     GFP_KERNEL);
	if (!data->domains)
		return -ENOMEM;

	data->num_domains = num_pds;

	for (i = 0; i < num_pds; i++) {
		if (!rpmhpds[i])
			continue;

		rpmhpds[i]->dev = dev;
		rpmhpds[i]->addr = cmd_db_read_addr(rpmhpds[i]->res_name);
		if (!rpmhpds[i]->addr) {
			dev_err(dev, "Could not find RPMh address for resource %s\n",
				rpmhpds[i]->res_name);
			return -ENODEV;
		}

		ret = cmd_db_read_slave_id(rpmhpds[i]->res_name);
		if (ret != CMD_DB_HW_ARC) {
			dev_err(dev, "RPMh slave ID mismatch\n");
			return -EINVAL;
		}

		ret = rpmhpd_update_level_mapping(rpmhpds[i]);
		if (ret)
			return ret;

		rpmhpds[i]->pd.power_off = rpmhpd_power_off;
		rpmhpds[i]->pd.power_on = rpmhpd_power_on;
		rpmhpds[i]->pd.set_performance_state = rpmhpd_set_performance_state;
		pm_genpd_init(&rpmhpds[i]->pd, NULL, true);

		data->domains[i] = &rpmhpds[i]->pd;
	}

	/* Add subdomains */
	for (i = 0; i < num_pds; i++) {
		if (!rpmhpds[i])
			continue;
		if (rpmhpds[i]->parent)
			pm_genpd_add_subdomain(rpmhpds[i]->parent,
					       &rpmhpds[i]->pd);
	}

	if (a14_rpmhpd_passive(dev)) {
		if (qcom_a14_acpi_ipc_enabled()) {
			mutex_lock(&a14_lpass_lock);
			a14_lpass_supplier = dev;
			mutex_unlock(&a14_lpass_lock);
			ret = devm_device_add_group(dev, &native_arc_group);
			if (ret)
				dev_warn(dev, "A14 ARC floor status unavailable (%d)\n", ret);
		}
		a14_camera_add_test(dev);
		dev_info(dev, "A14_RPMHPD: X1E domains=%zu preflight=ok votes=0 of_provider=0\n", num_pds);
		return 0;
	}
	return of_genpd_add_provider_onecell(pdev->dev.of_node, data);
}

static void rpmhpd_sync_state(struct device *dev)
{
	const struct rpmhpd_desc *desc;
	struct rpmhpd **rpmhpds;

	if (a14_rpmhpd_passive(dev))
		return; /* No firmware voltage vote before an ACPI consumer exists. */
	desc = of_device_get_match_data(dev);
	rpmhpds = desc->rpmhpds;
	unsigned int corner;
	struct rpmhpd *pd;
	unsigned int i;
	int ret;

	of_genpd_sync_state(dev->of_node);

	mutex_lock(&rpmhpd_lock);
	for (i = 0; i < desc->num_pds; i++) {
		pd = rpmhpds[i];
		if (!pd)
			continue;

		pd->state_synced = true;
		if (pd->enabled)
			corner = max(pd->corner, pd->enable_corner);
		else
			corner = 0;

		ret = rpmhpd_aggregate_corner(pd, corner);
		if (ret)
			dev_err(dev, "failed to sync %s\n", pd->res_name);
	}
	mutex_unlock(&rpmhpd_lock);
}

static struct platform_driver rpmhpd_driver = {
	.driver = {
		.name = "qcom-rpmhpd",
		.of_match_table = rpmhpd_match_table,
		.suppress_bind_attrs = true,
		.sync_state = rpmhpd_sync_state,
	},
	.probe = rpmhpd_probe,
};

static int __init rpmhpd_init(void)
{
	return platform_driver_register(&rpmhpd_driver);
}
core_initcall(rpmhpd_init);

MODULE_DESCRIPTION("Qualcomm Technologies, Inc. RPMh Power Domain Driver");
MODULE_LICENSE("GPL v2");
