/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2012-2020, The Linux Foundation. All rights reserved.
 */

#ifndef _DP_CTRL_H_
#define _DP_CTRL_H_

#include "dp_aux.h"
#include "dp_panel.h"
#include "dp_link.h"

struct msm_dp_bridge_state;

struct msm_dp_ctrl {
	bool wide_bus_en;
};

struct phy;

int msm_dp_ctrl_a14_set_link_limits(struct msm_dp_ctrl *ctrl,
		struct msm_dp_panel *panel, u32 rate, u8 lanes);
int msm_dp_a14_typec_lane_limit(struct device *dev);
int msm_dp_ctrl_a14_refresh_link_limits(struct msm_dp_ctrl *ctrl,
				       struct msm_dp_panel *panel, bool allow_reduce);
int msm_dp_ctrl_on_link(struct msm_dp_ctrl *msm_dp_ctrl,
			struct msm_dp_panel *panel);
int msm_dp_ctrl_on_stream(struct msm_dp_ctrl *msm_dp_ctrl, struct msm_dp_panel *panel,
			  const struct msm_dp_bridge_state *state);
int msm_dp_ctrl_prepare_stream_on(struct msm_dp_ctrl *msm_dp_ctrl,
				  struct msm_dp_panel *panel,
				  bool force_link_train);
int msm_dp_ctrl_recover_active_stream(struct msm_dp_ctrl *msm_dp_ctrl,
				     struct msm_dp_panel *panel,
				     const struct msm_dp_bridge_state *state);
void msm_dp_ctrl_off_link(struct msm_dp_ctrl *msm_dp_ctrl,
			  struct msm_dp_panel *panel);
void msm_dp_ctrl_off_pixel_clk(struct msm_dp_ctrl *msm_dp_ctrl, enum msm_dp_stream_id stream_id);
void msm_dp_ctrl_push_idle(struct msm_dp_ctrl *msm_dp_ctrl);
irqreturn_t msm_dp_ctrl_isr(struct msm_dp_ctrl *msm_dp_ctrl,
			    struct msm_dp_panel *panel);
void msm_dp_ctrl_handle_sink_request(struct msm_dp_ctrl *msm_dp_ctrl,
				     struct msm_dp_panel *panel);
struct msm_dp_ctrl *msm_dp_ctrl_get(struct device *dev,
				    struct msm_dp_link *link,
				    struct drm_dp_aux *aux,
				    struct phy *phy,
				    void __iomem *ahb_base,
				    void __iomem *link_base,
				    void __iomem *mst2link_base,
				    void __iomem *mst3link_base);

void msm_dp_ctrl_reset(struct msm_dp_ctrl *msm_dp_ctrl,
		       struct msm_dp_panel *panel);
int msm_dp_ctrl_phy_init(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_phy_exit(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_irq_phy_exit(struct msm_dp_ctrl *msm_dp_ctrl);

void msm_dp_ctrl_set_psr(struct msm_dp_ctrl *msm_dp_ctrl,
			 struct msm_dp_panel *panel, bool enable);
int msm_dp_ctrl_a14_psr_prepare(struct msm_dp_ctrl *msm_dp_ctrl,
				struct msm_dp_panel *panel);
void msm_dp_ctrl_a14_psr_abort(struct msm_dp_ctrl *msm_dp_ctrl);
bool msm_dp_ctrl_a14_psr_quiesce(struct msm_dp_ctrl *msm_dp_ctrl,
				 struct msm_dp_panel *panel);
bool msm_dp_ctrl_a14_psr_begin_exit(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_a14_psr_finish_exit(struct msm_dp_ctrl *msm_dp_ctrl);
bool msm_dp_ctrl_a14_psr_resync_pending(struct msm_dp_ctrl *msm_dp_ctrl);
bool msm_dp_ctrl_a14_psr_color_pending(struct msm_dp_ctrl *msm_dp_ctrl);
int msm_dp_ctrl_a14_psr_confirm_exit(struct msm_dp_ctrl *msm_dp_ctrl);
int msm_dp_ctrl_a14_psr_wake(struct msm_dp_ctrl *msm_dp_ctrl,
			    struct msm_dp_panel *panel, bool supported,
			    const struct msm_dp_bridge_state *state);
bool msm_dp_ctrl_a14_psr_allowed(struct msm_dp_ctrl *msm_dp_ctrl);
bool msm_dp_ctrl_a14_psr_recovery_needed(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_config_psr(struct msm_dp_ctrl *msm_dp_ctrl,
			    struct msm_dp_panel *panel, bool enable);

int msm_dp_ctrl_core_clk_enable(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_core_clk_disable(struct msm_dp_ctrl *msm_dp_ctrl);

void msm_dp_ctrl_enable_irq(struct msm_dp_ctrl *msm_dp_ctrl);
void msm_dp_ctrl_disable_irq(struct msm_dp_ctrl *msm_dp_ctrl);

void msm_dp_ctrl_reinit_phy(struct msm_dp_ctrl *msm_dp_ctrl);
bool msm_dp_ctrl_stream_clks_on(struct msm_dp_ctrl *dp_ctrl,
				enum msm_dp_stream_id stream_id);
#endif /* _DP_CTRL_H_ */
