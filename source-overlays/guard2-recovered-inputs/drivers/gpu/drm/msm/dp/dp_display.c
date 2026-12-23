// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2017-2020, The Linux Foundation. All rights reserved.
 */

#include <linux/module.h>
#include <linux/soc/qcom/x1e-usb.h>
#include <linux/backlight.h>
#include <linux/dmi.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/debugfs.h>
#include <linux/component.h>
#include <linux/of_irq.h>
#include <linux/phy/phy.h>
#include <linux/delay.h>
#include <linux/string_choices.h>
#include <linux/workqueue.h>
#include <drm/display/drm_dp_aux_bus.h>
#include <drm/display/drm_hdmi_audio_helper.h>
#include <drm/display/drm_hdmi_helper.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_bridge.h>
#include <drm/drm_edid.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>

#include "msm_drv.h"
#include "msm_kms.h"
#include "dp_ctrl.h"
#include "dp_aux.h"
#include "dp_reg.h"
#include "dp_link.h"
#include "dp_panel.h"
#include "dp_display.h"
#include "dp_drm.h"
#include "dp_utils.h"
#include "dp_audio.h"
#include "dp_debug.h"

static bool psr_enabled = false;
module_param(psr_enabled, bool, 0);
MODULE_PARM_DESC(psr_enabled, "enable PSR for eDP and DP displays");

/*
 * Experimental modes are exposed only by an explicit boot parameter.
 * This changes the pixel clock, never the firmware link/voltage envelope.
 */
static unsigned int a14_panel_oc_max;
module_param(a14_panel_oc_max, uint, 0444);
MODULE_PARM_DESC(a14_panel_oc_max, "A14 experimental panel ceiling, 0 disables, 62..90 Hz");

/* Optional HDMI transport tests; neither is enabled at startup. */
static bool a14_hdmi_rgb10;
module_param_named(a14_hdmi_rgb10, a14_hdmi_rgb10, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_rgb10,
		 "Enable EDID/TMDS-constrained 10-bpc RGB on A14 DP2 HDMI");

static bool a14_hdmi_yuv420_10bit;
module_param_named(a14_hdmi_yuv420_10bit, a14_hdmi_yuv420_10bit, bool, 0444);
MODULE_PARM_DESC(a14_hdmi_yuv420_10bit,
		 "Disabled PS185 native DP YCbCr420 input transport");

bool msm_dp_a14_yuv420_10bit_mode(const struct drm_connector *connector,
					  const struct drm_display_mode *mode)
{
	return false;
}

/*
 * A14 PS185 HDMI: the validated 3840x2160 60 Hz path is 10-bpc YCbCr422,
 * CTA quantization and BT.709 colorimetry signaled with DP MSA. Other modes
 * retain normal format selection. Boot parameters can override these defaults.
 */
static bool a14_hdmi_yuv422_10bit = true;
module_param_named(a14_hdmi_yuv422_10bit, a14_hdmi_yuv422_10bit, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_yuv422_10bit,
		 "Use 10-bpc YCbCr422 for compatible 4K60 A14 PS185 HDMI sinks");

static bool a14_hdmi_yuv422_legacy_msa = true;
module_param_named(a14_hdmi_yuv422_legacy_msa,
                   a14_hdmi_yuv422_legacy_msa, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_yuv422_legacy_msa,
                 "Signal BT.709 YCbCr422 via DP MSA (default) or VSC SDP");

/* MSA YCbCr422 requires CTA quantization. Full range is VSC-only. */
static bool a14_hdmi_yuv422_full_range;
module_param_named(a14_hdmi_yuv422_full_range,
		   a14_hdmi_yuv422_full_range, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_yuv422_full_range,
		 "Opt-in VSC full-range YCbCr422 experiment");

bool msm_dp_a14_yuv422_10bit_mode(const struct drm_connector *connector,
					  const struct drm_display_mode *mode)
{
	const struct drm_display_info *info = &connector->display_info;

	if (!READ_ONCE(a14_hdmi_yuv422_10bit) ||
	    connector->connector_type != DRM_MODE_CONNECTOR_HDMIA ||
	    !info->is_hdmi ||
	    !(info->color_formats & BIT(DRM_OUTPUT_COLOR_FORMAT_YCBCR422)) ||
	    info->max_tmds_clock < 594000)
		return false;

	return mode->hdisplay == 3840 && mode->vdisplay == 2160 &&
	       mode->clock >= 592000 && mode->clock <= 595000 &&
	       drm_mode_vrefresh(mode) >= 59 &&
	       drm_mode_vrefresh(mode) <= 61;
}

bool msm_dp_a14_yuv422_full_range_mode(const struct drm_connector *connector,
					   const struct drm_display_mode *mode)
{
	return READ_ONCE(a14_hdmi_yuv422_full_range) &&
		msm_dp_a14_yuv422_10bit_mode(connector, mode);
}

bool msm_dp_a14_yuv420_mode(const struct drm_connector *connector,
				    const struct drm_display_mode *mode)
{
	return drm_mode_is_420_only(&connector->display_info, mode) ||
	       msm_dp_a14_yuv420_10bit_mode(connector, mode);
}

static bool a14_hdmi_hpd_service;
module_param_named(a14_hdmi_hpd_service, a14_hdmi_hpd_service, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_hpd_service,
		 "Handle A14 DP2 short HPD IRQs through DPCD sink service");

/* Optional converter power-down during system suspend. */
static bool a14_hdmi_sleep_d3;
module_param_named(a14_hdmi_sleep_d3, a14_hdmi_sleep_d3, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_sleep_d3,
		 "Send DPCD sink-power D3/D0 to A14 DP2 HDMI bridge on system suspend");

static bool a14_hdmi_resume_full_modeset = true;
module_param_named(a14_hdmi_resume_full_modeset,
		   a14_hdmi_resume_full_modeset, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_resume_full_modeset,
		 "Request a full HDMI modeset after post-resume DP2 HPD rearm");

static bool a14_hdmi_rearm_source = true;
module_param_named(a14_hdmi_rearm_source, a14_hdmi_rearm_source, bool, 0644);
MODULE_PARM_DESC(a14_hdmi_rearm_source,
		 "Reapply DP2 10-bit video timing and SDP after active HDMI link rearm");

#define HPD_STRING_SIZE 30

enum {
	ISR_DISCONNECTED,
	ISR_CONNECT_PENDING,
	ISR_CONNECTED,
	ISR_HPD_IO_GLITCH_COUNT,
	ISR_IRQ_HPD_PULSE_COUNT,
	ISR_HPD_REPLUG_COUNT,
};

struct msm_dp_display_private {
	int irq;

	unsigned int id;

	/* state variables */
	bool core_initialized;
	bool phy_initialized;
	bool audio_supported;
	/* Pending DPU peripheral flush, set before encoder enable. */
	bool sdp_needs_flush;
	/* Block asynchronous video tests while an HDR stream is pending or active. */
	bool video_test_blocked;
	bool stream_pm_active;
	bool stream_link_attempted;
	/*
	 * A14 HDMI PS185: HPD may drop while DPU scanout is still running.
	 * Store only the values needed to restore the last *committed*
	 * DP stream without touching a live DRM bridge-state pointer.
	 * All access is serialized by plugged_lock.
	 */
	bool a14_live_hpd_rearm_needed;
	bool a14_sleep_d3_sent;
	bool a14_edp_d0_required;
	bool a14_edp_power_managed;
	u8 a14_edp_power_base;
	u32 a14_edp_fw_rate;
	u8 a14_edp_fw_lanes;
	struct msm_dp_bridge_state a14_committed_stream;
	bool a14_committed_stream_valid;
	bool a14_hdmi_system_suspending;
	u64 a14_hdmi_resume_generation;
	u64 a14_last_resume_modeset_generation;
	struct work_struct link_status_work;
	struct delayed_work a14_typec_check;
	bool a14_typec_bound;
	bool a14_typec_stream;
	bool a14_typec_notified;
	struct delayed_work a14_psr_resync_work;
	bool a14_psr_poll_enabled;

	/* Serializes HPD, stream and PSR operations while runtime active. */
	struct mutex plugged_lock;
	bool plugged;
	/* Protected by plugged_lock, including accesses from link_status_work. */
	bool link_failed;
	bool link_status_notified;
	/* A14 PS185HDM: one LINK_STATUS_BAD recovery for boot HPD bounce. */
	bool a14_hpd_recovery_sent;

	struct drm_device *drm_dev;

	struct drm_dp_aux *aux;
	struct backlight_device *a14_backlight;
	struct drm_edp_backlight_info a14_bl_info;
	struct mutex a14_bl_lock;
	struct msm_dp_link    *link;
	struct msm_dp_panel   *panel;
	struct msm_dp_ctrl    *ctrl;

	struct msm_dp msm_dp_display;

	/* wait for audio signaling */
	struct completion audio_comp;

	/* HPD IRQ handling */
	spinlock_t irq_thread_lock;
	u32 hpd_isr_status;

	bool wide_bus_supported;

	struct msm_dp_audio *audio;

	void __iomem *ahb_base;
	size_t ahb_len;

	void __iomem *aux_base;
	size_t aux_len;

	void __iomem *link_base;
	size_t link_len;

	void __iomem *mst2link_base;
	size_t mst2link_len;

	void __iomem *mst3link_base;
	size_t mst3link_len;

	void __iomem *pixel_base[DP_STREAM_MAX];
	size_t pixel_len[DP_STREAM_MAX];
};

void msm_dp_set_system_pm_phase(struct msm_dp *display, enum msm_dp_pm_phase phase)
{
	struct msm_dp_display_private *dp;

	if (!display || !device_property_read_bool(&display->pdev->dev,
						  "qcom,a14-acpi-dp2-external"))
		return;

	dp = container_of(display, struct msm_dp_display_private, msm_dp_display);
	mutex_lock(&dp->plugged_lock);
	switch (phase) {
	case MSM_DP_PM_BEGIN:
		dp->a14_hdmi_system_suspending = true;
		break;
	case MSM_DP_PM_CANCEL:
		dp->a14_hdmi_system_suspending = false;
		break;
	case MSM_DP_PM_COMPLETE:
		if (!dp->a14_hdmi_system_suspending)
			break;
		dp->a14_hdmi_system_suspending = false;
		if (++dp->a14_hdmi_resume_generation == 0) {
			dp->a14_hdmi_resume_generation = 1;
			dp->a14_last_resume_modeset_generation = 0;
		}
		break;
	}
	mutex_unlock(&dp->plugged_lock);
}

static void msm_dp_reset_pm_state(struct msm_dp_display_private *dp)
{
	mutex_lock(&dp->plugged_lock);
	dp->a14_hdmi_system_suspending = false;
	dp->a14_hdmi_resume_generation = 0;
	dp->a14_last_resume_modeset_generation = 0;
	mutex_unlock(&dp->plugged_lock);
}

static bool msm_dp_claim_resume_modeset_locked(struct msm_dp_display_private *dp)
{
	lockdep_assert_held(&dp->plugged_lock);
	if (!READ_ONCE(a14_hdmi_resume_full_modeset) ||
	    !dp->a14_hdmi_resume_generation ||
	    dp->a14_hdmi_resume_generation == dp->a14_last_resume_modeset_generation)
		return false;

	dp->a14_last_resume_modeset_generation = dp->a14_hdmi_resume_generation;
	dp->link_failed = true;
	dp->link_status_notified = false;
	return true;
}

struct msm_dp_desc {
	phys_addr_t io_start;
	unsigned int id;
	bool wide_bus_supported;
};

static const struct msm_dp_desc msm_dp_desc_glymur[] = {
	{ .io_start = 0x0af54000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0af5c000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x0af64000, .id = MSM_DP_CONTROLLER_2, .wide_bus_supported = true },
	{ .io_start = 0x0af6c000, .id = MSM_DP_CONTROLLER_3, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sa8775p[] = {
	{ .io_start = 0x0af54000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0af5c000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x22154000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x2215c000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sdm845[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0 },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sc7180[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sc7280[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0aea0000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sc8180x[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0ae98000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x0ae9a000, .id = MSM_DP_CONTROLLER_2, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sc8280xp[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0ae98000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x0ae9a000, .id = MSM_DP_CONTROLLER_2, .wide_bus_supported = true },
	{ .io_start = 0x0aea0000, .id = MSM_DP_CONTROLLER_3, .wide_bus_supported = true },
	{ .io_start = 0x22090000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x22098000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x2209a000, .id = MSM_DP_CONTROLLER_2, .wide_bus_supported = true },
	{ .io_start = 0x220a0000, .id = MSM_DP_CONTROLLER_3, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_sm8650[] = {
	{ .io_start = 0x0af54000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{}
};

static const struct msm_dp_desc msm_dp_desc_x1e80100[] = {
	{ .io_start = 0x0ae90000, .id = MSM_DP_CONTROLLER_0, .wide_bus_supported = true },
	{ .io_start = 0x0ae98000, .id = MSM_DP_CONTROLLER_1, .wide_bus_supported = true },
	{ .io_start = 0x0ae9a000, .id = MSM_DP_CONTROLLER_2, .wide_bus_supported = true },
	{ .io_start = 0x0aea0000, .id = MSM_DP_CONTROLLER_3, .wide_bus_supported = true },
	{}
};

static const struct of_device_id msm_dp_dt_match[] = {
	{ .compatible = "qcom,glymur-dp", .data = &msm_dp_desc_glymur },
	{ .compatible = "qcom,sa8775p-dp", .data = &msm_dp_desc_sa8775p },
	{ .compatible = "qcom,sc7180-dp", .data = &msm_dp_desc_sc7180 },
	{ .compatible = "qcom,sc7280-dp", .data = &msm_dp_desc_sc7280 },
	{ .compatible = "qcom,sc7280-edp", .data = &msm_dp_desc_sc7280 },
	{ .compatible = "qcom,sc8180x-dp", .data = &msm_dp_desc_sc8180x },
	{ .compatible = "qcom,sc8180x-edp", .data = &msm_dp_desc_sc8180x },
	{ .compatible = "qcom,sc8280xp-dp", .data = &msm_dp_desc_sc8280xp },
	{ .compatible = "qcom,sc8280xp-edp", .data = &msm_dp_desc_sc8280xp },
	{ .compatible = "qcom,sdm845-dp", .data = &msm_dp_desc_sdm845 },
	{ .compatible = "qcom,sm8350-dp", .data = &msm_dp_desc_sc7180 },
	{ .compatible = "qcom,sm8650-dp", .data = &msm_dp_desc_sm8650 },
	{ .compatible = "qcom,x1e80100-dp", .data = &msm_dp_desc_x1e80100 },
	{}
};
MODULE_DEVICE_TABLE(of, msm_dp_dt_match);

static struct msm_dp_display_private *dev_get_dp_display_private(struct device *dev)
{
	struct msm_dp *dp = dev_get_drvdata(dev);

	return container_of(dp, struct msm_dp_display_private, msm_dp_display);
}

void msm_dp_display_signal_audio_start(struct msm_dp *msm_dp_display)
{
	struct msm_dp_display_private *dp;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	reinit_completion(&dp->audio_comp);
}

void msm_dp_display_signal_audio_complete(struct msm_dp *msm_dp_display)
{
	struct msm_dp_display_private *dp;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	complete_all(&dp->audio_comp);
}

/*
 * A14 PS185HDM: the cold-boot trace shows a real HPD fall/reassert while
 * video remains enabled. The successful manual replug includes an atomic
 * post-disable and full re-enable. Ask DRM userspace to re-modeset instead
 * of manipulating a live DP PHY directly from the HPD thread.
 */
static bool a14_hdmi_hpd_recover_requested;

static int __init a14_hdmi_hpd_recover_setup(char *value)
{
	return kstrtobool(value, &a14_hdmi_hpd_recover_requested) ? 0 : 1;
}
__setup("a14.acpi.hdmi_hpd_recover=", a14_hdmi_hpd_recover_setup);

static void msm_dp_display_reset_link_status(struct msm_dp_display_private *dp)
{
	lockdep_assert_held(&dp->plugged_lock);

	dp->link_failed = false;
	dp->link_status_notified = false;
}

static void msm_dp_display_link_status_work(struct work_struct *work)
{
	struct msm_dp_display_private *dp = container_of(work,
			struct msm_dp_display_private, link_status_work);
	struct drm_connector *connector = dp->msm_dp_display.connector;
	bool notify;

	scoped_guard(mutex, &dp->plugged_lock) {
		/* Skip failures superseded before this work starts. */
		if (!dp->link_failed)
			return;

		notify = !dp->link_status_notified;
		dp->link_status_notified = true;
	}

	/* The helper takes connection_mutex, so drop plugged_lock first. */
	drm_connector_set_link_status_property(connector,
					       DRM_MODE_LINK_STATUS_BAD);

	/* fbdev can retry the modeset synchronously from this notification. */
	if (notify)
		drm_kms_helper_connector_hotplug_event(connector);
}

static int msm_dp_display_bind(struct device *dev, struct device *master,
			   void *data)
{
	int rc = 0;
	struct msm_dp_display_private *dp = dev_get_dp_display_private(dev);
	struct msm_drm_private *priv = dev_get_drvdata(master);
	struct drm_device *drm = priv->dev;

	msm_dp_reset_pm_state(dp);
	dp->msm_dp_display.drm_dev = drm;
	priv->kms->dp[dp->id] = &dp->msm_dp_display;

	dp->drm_dev = drm;
	dp->aux->drm_dev = drm;
	rc = msm_dp_aux_register(dp->aux);
	if (rc) {
		DRM_ERROR("DRM DP AUX register failed\n");
		goto end;
	}
	scoped_guard(mutex, &dp->plugged_lock) {
		dp->a14_psr_poll_enabled =
			device_property_read_bool(dev, "qcom,a14-acpi-dp3-native");
		dp->a14_typec_bound = device_property_present(dev, "qcom,a14-acpi-typec-port");
	}

	return 0;
end:
	return rc;
}

static void msm_dp_display_unbind(struct device *dev, struct device *master,
			      void *data)
{
	struct msm_dp_display_private *dp = dev_get_dp_display_private(dev);
	struct msm_drm_private *priv = dev_get_drvdata(master);

	scoped_guard(mutex, &dp->plugged_lock) {
		dp->a14_psr_poll_enabled = false;
		dp->a14_typec_bound = false;
		dp->a14_typec_stream = false;
	}
	cancel_delayed_work_sync(&dp->a14_typec_check);
	cancel_delayed_work_sync(&dp->a14_psr_resync_work);
	cancel_work_sync(&dp->link_status_work);
	of_dp_aux_depopulate_bus(dp->aux);

	msm_dp_aux_unregister(dp->aux);
	dp->drm_dev = NULL;
	dp->aux->drm_dev = NULL;
	priv->kms->dp[dp->id] = NULL;
	msm_dp_reset_pm_state(dp);
}

static const struct component_ops msm_dp_display_comp_ops = {
	.bind = msm_dp_display_bind,
	.unbind = msm_dp_display_unbind,
};

static int msm_dp_display_lttpr_init(struct msm_dp_display_private *dp, u8 *dpcd)
{
	int rc, lttpr_count;

	if (drm_dp_read_lttpr_common_caps(dp->aux, dpcd, dp->link->lttpr_common_caps))
		return 0;

	lttpr_count = drm_dp_lttpr_count(dp->link->lttpr_common_caps);
	rc = drm_dp_lttpr_init(dp->aux, lttpr_count);
	if (rc) {
		DRM_ERROR("failed to set LTTPRs transparency mode, rc=%d\n", rc);
		return 0;
	}

	return lttpr_count;
}

/* A14 native OLED brightness uses the panel's existing DPCD control mode. */
/*
 * Native eDP advertises SET_POWER control. Only use D3 on a real stream
 * teardown, never on a self-refresh transition. Keep AUX/PHY and the stream
 * PM reference alive until the sink has received the power command.
 */
static bool a14_edp_native(struct msm_dp_display_private *dp)
{
	return dp->msm_dp_display.is_edp &&
		device_property_read_bool(&dp->msm_dp_display.pdev->dev,
					  "qcom,a14-acpi-dp3-native");
}

static int a14_edp_psr_disable_sink(struct msm_dp_display_private *dp)
{
	u8 cfg;
	int ret;

	if (!dp->panel->psr_cap.version)
		return 0;

	ret = drm_dp_dpcd_writeb(dp->aux, DP_PSR_EN_CFG, 0);
	if (ret != 1)
		return ret < 0 ? ret : -EIO;
	ret = drm_dp_dpcd_readb(dp->aux, DP_PSR_EN_CFG, &cfg);
	if (ret != 1)
		return ret < 0 ? ret : -EIO;
	return cfg & DP_PSR_ENABLE ? -EIO : 0;
}

static void a14_edp_power_down_locked(struct msm_dp_display_private *dp,
				     bool aborting)
{
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	u8 cap, power, observed;
	int ret, readback;

	lockdep_assert_held(&dp->plugged_lock);
	if (!a14_edp_native(dp) || !dp->phy_initialized)
		return;
	if (!aborting && (!dp->msm_dp_display.power_on ||
			  !dp->stream_pm_active || !dp->plugged))
		return;

	guard(mutex)(&dp->a14_bl_lock);
	if (dp->a14_edp_d0_required ||
	    (aborting && !dp->a14_edp_power_managed))
		return;

	ret = drm_dp_dpcd_readb(dp->aux, DP_EDP_GENERAL_CAP_1, &cap);
	if (ret != 1) {
		dev_warn(dev, "A14 eDP power capability read failed: %d\n", ret);
		return;
	}
	if (!(cap & DP_EDP_SET_POWER_CAP))
		return;

	ret = drm_dp_dpcd_readb(dp->aux, DP_SET_POWER, &power);
	if (ret != 1) {
		dev_warn(dev, "A14 eDP power-state read failed: %d\n", ret);
		return;
	}

	ret = a14_edp_psr_disable_sink(dp);
	if (ret) {
		dev_warn(dev, "A14 eDP PSR disable before D3 failed: %d; skip D3\n", ret);
		return;
	}

	/*
	 * Even a failed AUX transaction may have reached the receiver.
	 * Require a checked D0 before the next capability read or training.
	 */
	dp->a14_edp_power_base = power & ~DP_SET_POWER_MASK;
	dp->a14_edp_power_managed = true;
	dp->a14_edp_d0_required = true;
	ret = drm_dp_dpcd_writeb(dp->aux, DP_SET_POWER,
				dp->a14_edp_power_base | DP_SET_POWER_D3);
	if (ret != 1) {
		dev_warn(dev, "A14 eDP D3 write failed: %d; D0 required\n", ret);
		return;
	}
	readback = drm_dp_dpcd_readb(dp->aux, DP_SET_POWER, &observed);
	if (readback == 1 && (observed & DP_SET_POWER_MASK) == DP_SET_POWER_D3)
		dev_info(dev, "A14 eDP D3 acknowledged and read back\n");
	else
		dev_warn(dev, "A14 eDP D3 acknowledged, readback unconfirmed: rc=%d state=%#x\n",
			 readback, readback == 1 ? observed : 0);
}

static int a14_edp_power_up_locked(struct msm_dp_display_private *dp)
{
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	u8 observed;
	int ret = -EIO;
	int i;

	lockdep_assert_held(&dp->plugged_lock);
	if (!a14_edp_native(dp))
		return 0;

	guard(mutex)(&dp->a14_bl_lock);
	if (!dp->a14_edp_d0_required)
		return 0;

	/* The receiver may not service ordinary reads while in D3. */
	for (i = 0; i < 3; i++) {
		ret = drm_dp_dpcd_writeb(dp->aux, DP_SET_POWER,
					dp->a14_edp_power_base | DP_SET_POWER_D0);
		usleep_range(1000, 2000);
		if (ret != 1) {
			ret = ret < 0 ? ret : -EIO;
			continue;
		}
		ret = drm_dp_dpcd_readb(dp->aux, DP_SET_POWER, &observed);
		if (ret == 1 && (observed & DP_SET_POWER_MASK) == DP_SET_POWER_D0) {
			ret = a14_edp_psr_disable_sink(dp);
			if (!ret) {
				u8 status[5];
				int rc;

				dp->a14_edp_d0_required = false;
				dev_info(dev, "A14 eDP D0 confirmed before discovery; receiver PSR state requires post-enable validation\n");
				if (dp->panel->psr_cap.version) {
					rc = drm_dp_dpcd_read(dp->aux,
						DP_PSR_ERROR_STATUS, status, sizeof(status));
					if (rc == sizeof(status))
						dev_info(dev, "A14 eDP post-D0 receiver PSR status=%#x error=%#x sync=%#x\n",
							 status[2], status[0], status[4]);
					else
						dev_warn(dev, "A14 eDP post-D0 receiver status unavailable: %d\n", rc);
				}
				return 0;
			}
		} else {
			ret = ret < 0 ? ret : -EIO;
		}
	}

	dev_err(dev, "A14 eDP D0/PSR reset failed: %d\n", ret);
	/* Keep the pending D0 requirement across a partially completed wake. */
	i = drm_dp_dpcd_writeb(dp->aux, DP_SET_POWER,
			      dp->a14_edp_power_base | DP_SET_POWER_D3);
	if (i != 1)
		dev_warn(dev, "A14 eDP failed-wake D3 rollback: %d\n", i);
	return ret;
}

static int a14_aux_backlight_get(struct backlight_device *bl)
{
	struct msm_dp_display_private *dp = bl_get_data(bl);
	u8 level[2];
	int ret;

	ret = pm_runtime_get_if_in_use(&dp->msm_dp_display.pdev->dev);
	if (ret <= 0)
		return ret < 0 ? ret : -EAGAIN;
	mutex_lock(&dp->a14_bl_lock);
	if (dp->a14_edp_d0_required)
		ret = -EAGAIN;
	else
		ret = drm_dp_dpcd_read_data(dp->aux, DP_EDP_BACKLIGHT_BRIGHTNESS_MSB,
					   level, sizeof(level));
	mutex_unlock(&dp->a14_bl_lock);
	pm_runtime_put_autosuspend(&dp->msm_dp_display.pdev->dev);
	return ret < 0 ? ret : (level[0] << 8) | level[1];
}

static int a14_aux_backlight_update(struct backlight_device *bl)
{
	struct msm_dp_display_private *dp = bl_get_data(bl);
	int ret;

	ret = pm_runtime_get_if_in_use(&dp->msm_dp_display.pdev->dev);
	if (ret <= 0)
		return ret < 0 ? ret : -EAGAIN;
	mutex_lock(&dp->a14_bl_lock);
	if (dp->a14_edp_d0_required || !dp->msm_dp_display.power_on)
		ret = -ENXIO;
	else
		ret = drm_edp_backlight_set_level(dp->aux, &dp->a14_bl_info,
						 backlight_get_brightness(bl));
	mutex_unlock(&dp->a14_bl_lock);
	pm_runtime_put_autosuspend(&dp->msm_dp_display.pdev->dev);
	return ret;
}

static const struct backlight_ops a14_aux_backlight_ops = {
	.update_status = a14_aux_backlight_update,
	.get_brightness = a14_aux_backlight_get,
};

/* Called with a14_bl_lock held after a successful native stream enable. */
static void a14_aux_backlight_register(struct msm_dp_display_private *dp)
{
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	struct backlight_properties props = { .type = BACKLIGHT_RAW };
	u8 caps[EDP_DISPLAY_CTL_CAP_SIZE], state[4];
	unsigned int bits, level;
	int ret;

	if (!device_property_read_bool(dev, "qcom,a14-acpi-dp3-native") ||
	    !dmi_match(DMI_PRODUCT_NAME, "ASUS Zenbook A14 UX3407RA_UX3407RA"))
		return;
	if (dp->a14_backlight) {
		ret = drm_edp_backlight_set_level(dp->aux, &dp->a14_bl_info,
						 backlight_get_brightness(dp->a14_backlight));
		if (ret < 0)
			dev_warn(dev, "A14 AUX backlight restore failed: %d\n", ret);
		return;
	}
	ret = drm_dp_dpcd_read_data(dp->aux, DP_EDP_DPCD_REV, caps, sizeof(caps));
	if (ret < 0)
		goto fail;
	if (!drm_edp_backlight_supported(caps) ||
	    !(caps[2] & DP_EDP_BACKLIGHT_BRIGHTNESS_AUX_SET_CAP) ||
	    !(caps[2] & DP_EDP_BACKLIGHT_BRIGHTNESS_BYTE_COUNT))
		return;
	ret = drm_dp_dpcd_read_data(dp->aux, DP_EDP_BACKLIGHT_MODE_SET_REGISTER,
				   state, sizeof(state));
	if (ret < 0)
		goto fail;
	if ((state[0] & DP_EDP_BACKLIGHT_CONTROL_MODE_MASK) !=
	    DP_EDP_BACKLIGHT_CONTROL_MODE_DPCD)
		return;
	bits = state[3] & DP_EDP_PWMGEN_BIT_COUNT_MASK;
	if (!bits || bits > 16)
		return;
	level = (state[1] << 8) | state[2];
	props.max_brightness = (1U << bits) - 1;
	if (level > props.max_brightness)
		return;
	props.brightness = level;
	props.power = BACKLIGHT_POWER_ON;
	dp->a14_bl_info.aux_set = true;
	dp->a14_bl_info.lsb_reg_used = true;
	dp->a14_bl_info.max = props.max_brightness;
	dp->a14_backlight = devm_backlight_device_register(dev, "a14-oled", dev, dp,
						    &a14_aux_backlight_ops, &props);
	if (IS_ERR(dp->a14_backlight)) {
		ret = PTR_ERR(dp->a14_backlight);
		dp->a14_backlight = NULL;
		goto fail;
	}
	dev_info(dev, "A14 AUX backlight registered: level=%u max=%u mode=DPCD initial_writes=0\n",
		 level, props.max_brightness);
	return;
fail:
	dev_warn(dev, "A14 AUX backlight unavailable: %d\n", ret);
}

#define A14_TYPEC_DP_HPD BIT(8)
#define A14_TYPEC_DP_IRQ BIT(9)
#define A14_TYPEC_DP_LOST BIT(10)
#define A14_TYPEC_DP_LANES GENMASK(2, 0)

static atomic_t a14_typec_dp_state[2];

static int a14_typec_dp_port(struct device *dev)
{
	u32 port;

	if (device_property_read_u32(dev, "qcom,a14-acpi-typec-port", &port) ||
	    port >= ARRAY_SIZE(a14_typec_dp_state))
		return -ENODEV;

	return port;
}

int msm_dp_a14_typec_lane_limit(struct device *dev)
{
	int port = a14_typec_dp_port(dev);
	int state, lanes;

	if (port < 0)
		return port;
	state = atomic_read(&a14_typec_dp_state[port]);
	lanes = state & A14_TYPEC_DP_LANES;
	if (!(state & A14_TYPEC_DP_HPD) || (state & A14_TYPEC_DP_LOST) ||
	    (lanes != 2 && lanes != 4))
		return -ENOLINK;
	return lanes;
}

static void a14_typec_dp_notify(unsigned int port)
{
	const struct software_node *glink = qcom_x1e_usb_glink_node();
	struct fwnode_handle *connector;
	unsigned int state;

	if (!glink)
		return;

	connector = fwnode_get_named_child_node(software_node_fwnode(glink),
					       port ? "connector@1" : "connector@0");
	if (!connector)
		return;

	state = atomic_read(&a14_typec_dp_state[port]);
	drm_connector_oob_hotplug_event(connector, state & A14_TYPEC_DP_HPD ?
					connector_status_connected :
					connector_status_disconnected);
	fwnode_handle_put(connector);
}

static void a14_typec_dp_notify0(struct work_struct *work)
{
	a14_typec_dp_notify(0);
}

static void a14_typec_dp_notify1(struct work_struct *work)
{
	a14_typec_dp_notify(1);
}

static DECLARE_WORK(a14_typec_dp_work0, a14_typec_dp_notify0);
static DECLARE_WORK(a14_typec_dp_work1, a14_typec_dp_notify1);

static struct work_struct *a14_typec_dp_work(int port)
{
	return port ? &a14_typec_dp_work1 : &a14_typec_dp_work0;
}

static void a14_typec_dp_replay(int port)
{
	queue_work(system_freezable_wq, a14_typec_dp_work(port));
}

/*
 * The GLINK provider publishes only successfully applied firmware mux
 * configurations. Keep the level for connector registration and coalesce
 * pending short pulses until the sink service handler can read the DPCD.
 */
bool qcom_x1e_typec_dp_hpd(unsigned int port, unsigned int lanes, bool hpd, bool irq)
{
	int prev, state, next;

	if (port >= ARRAY_SIZE(a14_typec_dp_state) ||
	    !qcom_x1e_acpi_typec_dp_enabled())
		return false;

	state = 0;
	if (hpd && (lanes == 2 || lanes == 4))
		state = lanes | A14_TYPEC_DP_HPD | (irq ? A14_TYPEC_DP_IRQ : 0);

	prev = atomic_read(&a14_typec_dp_state[port]);
	do {
		next = state | (prev & A14_TYPEC_DP_LOST);
		if (state & prev & A14_TYPEC_DP_HPD)
			next |= prev & A14_TYPEC_DP_IRQ;
		if ((prev & A14_TYPEC_DP_HPD) && !(state & A14_TYPEC_DP_HPD))
			next |= A14_TYPEC_DP_LOST;
	} while (!atomic_try_cmpxchg(&a14_typec_dp_state[port], &prev, next));

	a14_typec_dp_replay(port);
	return true;
}
EXPORT_SYMBOL_GPL(qcom_x1e_typec_dp_hpd);

/* The stream PM reference spans the check. No periodic AUX polling. */
static bool a14_typec_dp_can_check(struct msm_dp_display_private *dp, int port)
{
	lockdep_assert_held(&dp->plugged_lock);

	return port >= 0 && dp->a14_typec_bound && dp->a14_typec_stream &&
		dp->stream_pm_active && dp->msm_dp_display.power_on &&
		dp->plugged && dp->phy_initialized && dp->panel->link_caps_valid &&
		dp->link->sink_count && !dp->panel->video_test &&
		!(dp->link->sink_request & (DP_TEST_LINK_TRAINING |
						 DP_TEST_LINK_PHY_TEST_PATTERN)) &&
		(atomic_read(&a14_typec_dp_state[port]) &
		 (A14_TYPEC_DP_HPD | A14_TYPEC_DP_LOST)) == A14_TYPEC_DP_HPD;
}

static void a14_typec_dp_check_later(struct msm_dp_display_private *dp,
				    unsigned int delay_ms)
{
	int port = a14_typec_dp_port(&dp->msm_dp_display.pdev->dev);

	if (a14_typec_dp_can_check(dp, port))
		mod_delayed_work(system_freezable_wq, &dp->a14_typec_check,
				 msecs_to_jiffies(delay_ms));
}

static void a14_typec_dp_check_work(struct work_struct *work)
{
	struct msm_dp_display_private *dp = container_of(to_delayed_work(work),
			struct msm_dp_display_private, a14_typec_check);
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	int port = a14_typec_dp_port(dev);
	int rc;

	guard(mutex)(&dp->plugged_lock);
	if (!a14_typec_dp_can_check(dp, port))
		return;

	if (dp->link->link_params.num_lanes >
	    (atomic_read(&a14_typec_dp_state[port]) & A14_TYPEC_DP_LANES))
		rc = -ESTALE;
	else
		rc = msm_dp_ctrl_recover_active_stream(dp->ctrl, dp->panel, NULL);

	if (!a14_typec_dp_can_check(dp, port))
		return;
	if (!rc) {
		dp->a14_typec_notified = false;
		dp->link->sink_request &= ~DP_LINK_STATUS_UPDATED;
		return;
	}

	if (dp->a14_typec_notified)
		return;

	dev_warn_ratelimited(dev, "Type-C DP link lost (%d), requesting modeset\n", rc);
	dp->a14_typec_notified = true;
	dp->link_failed = true;
	schedule_work(&dp->link_status_work);
}

static int msm_dp_display_process_hpd_high(struct msm_dp_display_private *dp)
{
	struct drm_connector *connector = dp->msm_dp_display.connector;
	const struct drm_display_info *info = &connector->display_info;
	int rc = 0;
	u8 dpcd[DP_RECEIVER_CAP_SIZE];
	const struct drm_edid *drm_edid = NULL;

	if (dp->msm_dp_display.is_edp && dp->panel->caps_cached) {
		memcpy(dpcd, dp->panel->dpcd, sizeof(dpcd));
	} else {
		/*
		 * Do not invalidate the checked mode while the A14 HDMI DPU
		 * encoder is live: drm_atomic_check() rejects every commit with
		 * -EINVAL when link_caps_valid is false, including GNOME flips.
		 */
		if (!(device_property_read_bool(&dp->msm_dp_display.pdev->dev,
						"qcom,a14-acpi-dp2-external") &&
		      dp->msm_dp_display.power_on &&
		      dp->panel->link_caps_valid))
			dp->panel->link_caps_valid = false;
		rc = drm_dp_read_dpcd_caps(dp->aux, dpcd);
		if (rc)
			goto end;
	}

	/* Reapply the LTTPR mode even when receiver capabilities are cached. */
	dp->link->lttpr_count = msm_dp_display_lttpr_init(dp, dpcd);

	if (device_property_read_bool(&dp->msm_dp_display.pdev->dev,
				      "qcom,a14-acpi-dp2-external") &&
	    dp->msm_dp_display.power_on && dp->panel->link_caps_valid) {
		/*
		 * read_link_caps() clears the validated link mode BEFORE AUX
		 * reads, and leaves it invalid on a transient failure. Snapshot
		 * the active CRTC's checked caps; retain them if the new read
		 * fails so unrelated GNOME atomic page flips are not rejected
		 * forever with -EINVAL. Only this bridge's active HDMI stream.
		 */
		struct msm_dp_panel old_panel = *dp->panel;

		rc = msm_dp_panel_read_link_caps(dp->panel, connector);
		if (rc) {
			memcpy(dp->panel->dpcd, old_panel.dpcd,
			       sizeof(dp->panel->dpcd));
			memcpy(dp->panel->downstream_ports,
			       old_panel.downstream_ports,
			       sizeof(dp->panel->downstream_ports));
			dp->panel->link_info = old_panel.link_info;
			dp->panel->psr_cap = old_panel.psr_cap;
			dp->panel->caps_cached = old_panel.caps_cached;
			dp->panel->vsc_sdp_supported = old_panel.vsc_sdp_supported;
			dp->panel->link_caps_valid = old_panel.link_caps_valid;
			dev_warn(&dp->msm_dp_display.pdev->dev,
				 "A14 HDMI v20: receiver caps reread failed (%d); retained active checked CRTC link caps\n",
				 rc);
			goto end;
		}
	} else {
		rc = msm_dp_panel_read_link_caps(dp->panel, connector);
		if (rc)
			goto end;
	}

	if (a14_typec_dp_port(&dp->msm_dp_display.pdev->dev) >= 0) {
		int port = a14_typec_dp_port(&dp->msm_dp_display.pdev->dev);
		int state = atomic_read(&a14_typec_dp_state[port]);

		if (!(state & A14_TYPEC_DP_HPD))
			return -ENOLINK;
		dp->panel->link_info.num_lanes =
			min_t(u32, dp->panel->link_info.num_lanes,
			      state & A14_TYPEC_DP_LANES);
	}

	if (a14_edp_native(dp)) {
		u32 rate = dp->a14_edp_fw_rate;
		u8 lanes = dp->a14_edp_fw_lanes;

		/*
		 * Only the first firmware-trained link is the firmware envelope.
		 * D3 may clear the sink's programming, and subsequent training
		 * reflects our own selections, not new firmware limits.
		 */
		if (!rate) {
			u8 config[2];

			rc = drm_dp_dpcd_read_data(dp->aux, DP_LINK_BW_SET,
						   config, sizeof(config));
			if (rc)
				goto end;
			rate = drm_dp_bw_code_to_link_rate(config[0]);
			lanes = config[1] & DP_LANE_COUNT_MASK;
		}
		rc = msm_dp_ctrl_a14_set_link_limits(dp->ctrl, dp->panel,
						   rate, lanes);
		if (rc)
			goto end;
		dp->a14_edp_fw_rate = rate;
		dp->a14_edp_fw_lanes = lanes;
	}

	drm_edid = drm_edid_read_ddc(connector, &dp->aux->ddc);
	drm_edid_connector_update(connector, drm_edid);

	if (!drm_edid) {
		DRM_ERROR("panel edid read failed\n");
		/* check edid read fail is due to unplug */
		if (!msm_dp_aux_is_link_connected(dp->aux))
			return -ETIMEDOUT;
	}

	msm_dp_link_process_request(dp->link);

	if (!dp->msm_dp_display.is_edp)
		drm_dp_set_subconnector_property(connector,
						 connector_status_connected,
						 dp->panel->dpcd,
						 dp->panel->downstream_ports);

	dp->msm_dp_display.psr_supported = dp->panel->psr_cap.version && psr_enabled;

	dp->audio_supported = info->has_audio;
	msm_dp_panel_handle_sink_request(dp->panel, drm_edid);

	/*
	 * set sink to normal operation mode -- D0
	 * before dpcd read
	 */
	msm_dp_link_psm_config(dp->link, &dp->panel->link_info, false);

	msm_dp_link_reset_phy_params_vx_px(dp->link);

end:
	drm_edid_free(drm_edid);
	return rc;
}

/**
 * msm_dp_display_host_phy_init() - start up DP PHY
 * @dp: main display data structure
 *
 * Prepare DP PHY for the AUX transactions to succeed.
 *
 * Returns: 1 if this call initialized the PHY, 0 if it was already
 * initialized, or a negative error code on failure.
 */
static int msm_dp_display_host_phy_init(struct msm_dp_display_private *dp)
{
	int ret;

	drm_dbg_dp(dp->drm_dev, "type=%d core_init=%d phy_init=%d\n",
		dp->msm_dp_display.connector_type, dp->core_initialized,
		dp->phy_initialized);

	if (!dp->phy_initialized) {
		ret = msm_dp_ctrl_phy_init(dp->ctrl);
		if (ret)
			return ret;
		dp->phy_initialized = true;
		return 1;
	}

	return 0;
}

static void msm_dp_display_host_phy_exit(struct msm_dp_display_private *dp)
{
	drm_dbg_dp(dp->drm_dev, "type=%d core_init=%d phy_init=%d\n",
		dp->msm_dp_display.connector_type, dp->core_initialized,
		dp->phy_initialized);

	if (dp->phy_initialized) {
		msm_dp_ctrl_phy_exit(dp->ctrl);
		dp->phy_initialized = false;
	}
}

static void msm_dp_display_host_init(struct msm_dp_display_private *dp)
{
	drm_dbg_dp(dp->drm_dev, "type=%d core_init=%d phy_init=%d\n",
		dp->msm_dp_display.connector_type, dp->core_initialized,
		dp->phy_initialized);

	msm_dp_ctrl_core_clk_enable(dp->ctrl);
	msm_dp_ctrl_reset(dp->ctrl, dp->panel);
	msm_dp_ctrl_enable_irq(dp->ctrl);
	msm_dp_aux_init(dp->aux);
	dp->core_initialized = true;
}

static void msm_dp_display_host_deinit(struct msm_dp_display_private *dp)
{
	drm_dbg_dp(dp->drm_dev, "type=%d core_init=%d phy_init=%d\n",
		dp->msm_dp_display.connector_type, dp->core_initialized,
		dp->phy_initialized);

	msm_dp_ctrl_reset(dp->ctrl, dp->panel);
	msm_dp_ctrl_disable_irq(dp->ctrl);
	msm_dp_aux_deinit(dp->aux);
	msm_dp_ctrl_core_clk_disable(dp->ctrl);
	dp->core_initialized = false;
}

static int msm_dp_display_set_video_test_locked(struct msm_dp_display_private *dp,
						bool enable)
{
	lockdep_assert_held(&dp->plugged_lock);

	if (enable && dp->video_test_blocked)
		return -EBUSY;

	dp->panel->video_test = enable;
	return 0;
}

static void msm_dp_display_handle_video_request(struct msm_dp_display_private *dp)
{
	if (dp->link->sink_request & DP_TEST_LINK_VIDEO_PATTERN) {
		if (msm_dp_display_set_video_test_locked(dp, true))
			dp->link->test_response = DP_TEST_NAK;
		msm_dp_link_send_test_response(dp->link);
	}
}

static int msm_dp_display_handle_irq_hpd(struct msm_dp_display_private *dp)
{
	u32 sink_request = dp->link->sink_request;

	drm_dbg_dp(dp->drm_dev, "%d\n", sink_request);

	msm_dp_ctrl_handle_sink_request(dp->ctrl, dp->panel);

	if (sink_request & DP_TEST_LINK_VIDEO_PATTERN)
		msm_dp_display_handle_video_request(dp);

	return 0;
}

static int msm_dp_hpd_plug_handle(struct msm_dp_display_private *dp)
{
	int ret;
	struct platform_device *pdev = dp->msm_dp_display.pdev;

	drm_dbg_dp(dp->drm_dev, "Before, type=%d sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	ret = pm_runtime_resume_and_get(&pdev->dev);
	if (ret) {
		DRM_ERROR("failed to pm_runtime_resume\n");
		return ret;
	}

	mutex_lock(&dp->plugged_lock);

	/* eDP calls this for every enable, including automatic retries. */
	if (!dp->msm_dp_display.is_edp && !dp->plugged)
		msm_dp_display_reset_link_status(dp);

	msm_dp_aux_enable_xfers(dp->aux, true);

	ret = msm_dp_display_host_phy_init(dp);
	if (ret < 0) {
		msm_dp_aux_enable_xfers(dp->aux, false);
		mutex_unlock(&dp->plugged_lock);
		pm_runtime_put_sync(&pdev->dev);
		return ret;
	}

	/* Restore the powered-down panel before reading its caps or EDID. */
	ret = a14_edp_power_up_locked(dp);
	if (ret) {
		msm_dp_aux_enable_xfers(dp->aux, false);
		msm_dp_display_host_phy_exit(dp);
		mutex_unlock(&dp->plugged_lock);
		pm_runtime_put_sync(&pdev->dev);
		return ret;
	}

	ret = msm_dp_display_process_hpd_high(dp);
	if (ret && a14_typec_dp_port(&pdev->dev) >= 0) {
		msm_dp_aux_enable_xfers(dp->aux, false);
		if (!dp->msm_dp_display.power_on)
			msm_dp_display_host_phy_exit(dp);
		mutex_unlock(&dp->plugged_lock);
		pm_runtime_put_sync(&pdev->dev);
		return ret;
	}
	if (ret && a14_edp_native(dp) && !dp->msm_dp_display.power_on)
		a14_edp_power_down_locked(dp, true);

	drm_dbg_dp(dp->drm_dev, "After, type=%d sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	dp->plugged = true;
	mutex_unlock(&dp->plugged_lock);

	return ret;
};

static void msm_dp_display_handle_plugged_change(struct msm_dp *msm_dp_display,
		bool plugged)
{
	struct msm_dp_display_private *dp;

	dp = container_of(msm_dp_display,
			struct msm_dp_display_private, msm_dp_display);

	/* notify audio subsystem only if sink supports audio */
	if (dp->audio_supported)
		drm_connector_hdmi_audio_plugged_notify(msm_dp_display->connector,
							plugged);
}

static int msm_dp_hpd_unplug_handle(struct msm_dp_display_private *dp)
{
	struct platform_device *pdev = dp->msm_dp_display.pdev;
	bool a14_live_stream;

	mutex_lock(&dp->plugged_lock);
	a14_live_stream =
		device_property_read_bool(&pdev->dev, "qcom,a14-acpi-dp2-external") &&
		dp->msm_dp_display.power_on && dp->phy_initialized;
	if (a14_live_stream)
		dp->a14_live_hpd_rearm_needed = true;
	if (dp->a14_typec_bound) {
		dp->a14_typec_notified = false;
		cancel_delayed_work(&dp->a14_typec_check);
	}

	if (!dp->msm_dp_display.is_edp)
		msm_dp_display_reset_link_status(dp);

	dp->panel->video_test = false;

	msm_dp_aux_enable_xfers(dp->aux, false);

	drm_dbg_dp(dp->drm_dev, "Before, type=%d sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	/*
	 * A short downstream HPD drop must not invalidate the active CRTC's
	 * checked link caps. The next full modeset or completed PHY stop can
	 * invalidate them normally; the reconnected sink is still probed.
	 */
	if (!dp->msm_dp_display.is_edp && !a14_live_stream) {
		dp->panel->link_caps_valid = false;
		dp->panel->caps_cached = false;
	}
	if (!dp->plugged) {
		mutex_unlock(&dp->plugged_lock);
		return 0;
	}

	/* Don't forget modes for eDP */
	if (!dp->msm_dp_display.is_edp)
		drm_edid_connector_update(dp->msm_dp_display.connector, NULL);

	/*
	 * Critical A14 PS185 bridge bug: on a short HPD dropout the
	 * link->sink_count becomes 0, but power_on still means DPU is
	 * sending frames. Tearing down the PHY here destroys active DP
	 * video; the following HPD high only reprobes EDID and cannot
	 * restore a stream because msm_dp_display_enable() early-returns
	 * when power_on is true.
	 *
	 * Keep the PHY until the atomic disable path tears down the CRTC,
	 * or the replug replays the already checked stream below.
	 */
	if (!a14_live_stream &&
	    (dp->a14_typec_bound ? !dp->msm_dp_display.power_on : !dp->link->sink_count))
		msm_dp_display_host_phy_exit(dp);
	if (a14_live_stream)
		dev_info(&pdev->dev,
			 "A14 HDMI v19: HPD low with live video; preserve PHY/caps, await receiver rearm\n");

	/*
	 * We don't need separate work for disconnect as
	 * connect/attention interrupts are disabled
	 */
	if (!dp->msm_dp_display.is_edp)
		drm_dp_set_subconnector_property(dp->msm_dp_display.connector,
						 connector_status_disconnected,
						 dp->panel->dpcd,
						 dp->panel->downstream_ports);

	/* signal the disconnect event early to ensure proper teardown */
	msm_dp_display_handle_plugged_change(&dp->msm_dp_display, false);

	drm_dbg_dp(dp->drm_dev, "After, type=%d, sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	dp->plugged = false;
	mutex_unlock(&dp->plugged_lock);

	pm_runtime_put_sync(&pdev->dev);

	return 0;
}

static int msm_dp_irq_hpd_handle(struct msm_dp_display_private *dp)
{
	u32 sink_request;
	int rc = 0;

	guard(mutex)(&dp->plugged_lock);

	if (a14_hdmi_hpd_service &&
	    device_property_read_bool(&dp->msm_dp_display.pdev->dev,
				      "qcom,a14-acpi-dp2-external") &&
	    (!dp->plugged || !dp->phy_initialized ||
	     !dp->panel->link_caps_valid))
		return -ENODEV;

	/* irq_hpd can happen at either connected or disconnected state */
	drm_dbg_dp(dp->drm_dev, "Before, type=%d, sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	/* check for any test request issued by sink */
	rc = msm_dp_link_process_request(dp->link);
	if (!rc) {
		sink_request = dp->link->sink_request;
		drm_dbg_dp(dp->drm_dev, "sink_request=%d\n", sink_request);
		if (sink_request & DS_PORT_STATUS_CHANGED) {
			msm_dp_display_reset_link_status(dp);
			rc = msm_dp_display_process_hpd_high(dp);
		} else if (dp->a14_typec_bound && sink_request == DP_LINK_STATUS_UPDATED) {
			/* The Type-C worker serializes link maintenance with disable. */
			dp->link->sink_request &= ~DP_LINK_STATUS_UPDATED;
		} else {
			rc = msm_dp_display_handle_irq_hpd(dp);
		}
	}

	drm_dbg_dp(dp->drm_dev, "After, type=%d, sink_count=%d\n",
			dp->msm_dp_display.connector_type,
			dp->link->sink_count);

	return rc;
}

static void msm_dp_display_deinit_sub_modules(struct msm_dp_display_private *dp)
{
	msm_dp_audio_put(dp->audio);
	msm_dp_aux_put(dp->aux);
}

static int msm_dp_init_sub_modules(struct msm_dp_display_private *dp)
{
	int rc = 0;
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	struct phy *phy;

	phy = devm_phy_get(dev, "dp");
	if (IS_ERR(phy)) {
		if (PTR_ERR(phy) == -ENODEV && !dev->of_node &&
		    device_property_read_bool(dev, "qcom,a14-acpi-dp3-native"))
			return -EPROBE_DEFER;
		return PTR_ERR(phy);
	}

	rc = phy_set_mode_ext(phy, PHY_MODE_DP,
			      dp->msm_dp_display.is_edp ? PHY_SUBMODE_EDP : PHY_SUBMODE_DP);
	if (rc) {
		DRM_ERROR("failed to set phy submode, rc = %d\n", rc);
		goto error;
	}

	dp->aux = msm_dp_aux_get(dev, phy, dp->msm_dp_display.is_edp, dp->aux_base);
	if (IS_ERR(dp->aux)) {
		rc = PTR_ERR(dp->aux);
		DRM_ERROR("failed to initialize aux, rc = %d\n", rc);
		dp->aux = NULL;
		goto error;
	}

	dp->link = msm_dp_link_get(dev, dp->aux);
	if (IS_ERR(dp->link)) {
		rc = PTR_ERR(dp->link);
		DRM_ERROR("failed to initialize link, rc = %d\n", rc);
		dp->link = NULL;
		goto error_link;
	}

	dp->panel = msm_dp_panel_get(dev, dp->aux, dp->link, dp->link_base,
				     dp->mst2link_base, dp->mst3link_base, dp->pixel_base[0]);
	if (IS_ERR(dp->panel)) {
		rc = PTR_ERR(dp->panel);
		DRM_ERROR("failed to initialize panel, rc = %d\n", rc);
		dp->panel = NULL;
		goto error_link;
	}

	dp->ctrl = msm_dp_ctrl_get(dev, dp->link, dp->aux,
			       phy, dp->ahb_base, dp->link_base,
			       dp->mst2link_base, dp->mst3link_base);
	if (IS_ERR(dp->ctrl)) {
		rc = PTR_ERR(dp->ctrl);
		DRM_ERROR("failed to initialize ctrl, rc = %d\n", rc);
		dp->ctrl = NULL;
		goto error_link;
	}

	dp->audio = msm_dp_audio_get(dp->msm_dp_display.pdev, dp->link_base);
	if (IS_ERR(dp->audio)) {
		rc = PTR_ERR(dp->audio);
		pr_err("failed to initialize audio, rc = %d\n", rc);
		dp->audio = NULL;
		goto error_link;
	}

	return rc;

error_link:
	msm_dp_aux_put(dp->aux);
error:
	return rc;
}

static int msm_dp_display_set_mode(struct msm_dp *msm_dp_display,
				   const struct drm_display_mode *adjusted_mode,
				   struct msm_dp_panel *msm_dp_panel,
				   const struct msm_dp_bridge_state *state,
				   const struct msm_dp_bridge_state *old_state)
{
	struct msm_dp_display_private *dp;
	u32 bpp;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);

	dp->video_test_blocked = state->hdr_enabled;

	/* A checked HDR modeset supersedes any intervening video test request. */
	if (state->hdr_enabled)
		dp->panel->video_test = false;

	if (dp->panel->video_test)
		bpp = msm_dp_link_bit_depth_to_bpp(dp->link->test_video.test_bit_depth);
	else
		bpp = state->bpp;

	dp->sdp_needs_flush = old_state->vsc_enabled || state->vsc_enabled ||
		old_state->hdr_enabled || state->hdr_enabled;
	msm_dp_panel_init_panel_info(msm_dp_panel, adjusted_mode, bpp ? bpp : 24);
	if (device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp3-native"))
		dev_info(&msm_dp_display->pdev->dev,
			 "A14_DP5_MODE: %dx%d clock_khz=%d requested_bpp=%u stream_bpp=%u caps_khz=%u lanes=%u\n",
			 adjusted_mode->hdisplay, adjusted_mode->vdisplay,
			 adjusted_mode->clock, bpp ? bpp : 24,
			 (unsigned int)msm_dp_panel->msm_dp_mode.bpp,
			 (unsigned int)msm_dp_panel->link_info.rate,
			 (unsigned int)msm_dp_panel->link_info.num_lanes);

	/* populate wide_bus_support to different layers */
	dp->ctrl->wide_bus_en =
		msm_dp_panel->msm_dp_mode.out_fmt_is_yuv_420 ? false : dp->wide_bus_supported;
	if (msm_dp_panel->msm_dp_mode.out_fmt_is_yuv_422)
		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI DP2: YCbCr422 configured bpp=%u wide_bus=%d\n",
			 msm_dp_panel->msm_dp_mode.bpp, dp->ctrl->wide_bus_en);
	return 0;
}

int msm_dp_display_atomic_check(struct msm_dp *msm_dp_display,
				struct msm_dp_bridge_state *state,
				const struct drm_display_mode *mode,
				const struct drm_connector_state *conn_state)
{
	const struct drm_display_info *info = &conn_state->connector->display_info;
	struct msm_dp_display_private *dp;
	unsigned int clock = mode->clock;
	int bpp, ret;
	unsigned int max_bpc;
	bool a14_acpi_dp2, a14_typec_hdmi, yuv420, force_yuv420_10, force_yuv422_10;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);

	if (!dp->panel->link_caps_valid) {
		if (device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp2-external"))
			dev_warn_ratelimited(&msm_dp_display->pdev->dev,
				 "A14 HDMI v20: atomic_check -EINVAL: invalid link caps; plugged=%d power=%d sink_count=%u\n",
				 dp->plugged, msm_dp_display->power_on,
				 dp->link->sink_count);
		return -EINVAL;
	}

	ret = msm_dp_utils_pack_hdr_sdp(conn_state, &state->hdr_sdp);
	if (ret)
		return ret;

	state->hdr_enabled = !!conn_state->hdr_output_metadata;
	if (state->hdr_enabled && dp->panel->hw_revision < DP_HW_VERSION_1_0)
		return -EINVAL;

	/*
	 * Keep SDR HDMI at 8 bpc unless RGB Deep Color is enabled and the
	 * sink explicitly supports it at the selected pixel clock. The DP
	 * link's independent transport budget is checked by the bpp selector.
	 */
	a14_acpi_dp2 = device_property_read_bool(&msm_dp_display->pdev->dev,
						  "qcom,a14-acpi-dp2-external");
	force_yuv420_10 = a14_acpi_dp2 &&
		msm_dp_a14_yuv420_10bit_mode(conn_state->connector, mode);
	yuv420 = msm_dp_a14_yuv420_mode(conn_state->connector, mode);
	force_yuv422_10 = a14_acpi_dp2 &&
		msm_dp_a14_yuv422_10bit_mode(conn_state->connector, mode);
	state->a14_yuv422_full_range = force_yuv422_10 &&
		msm_dp_a14_yuv422_full_range_mode(conn_state->connector, mode);
	if ((force_yuv420_10 || force_yuv422_10) && state->hdr_enabled)
		return -EINVAL;

	max_bpc = conn_state->max_requested_bpc ?: 8;
	if (force_yuv420_10 || force_yuv422_10)
		max_bpc = 10;
	if (!state->hdr_enabled) {
		if (a14_acpi_dp2 && !force_yuv420_10 && !force_yuv422_10 &&
		    (!a14_hdmi_rgb10 || !info->is_hdmi ||
		     !(info->edid_hdmi_rgb444_dc_modes & DRM_EDID_HDMI_DC_30) ||
		     info->max_tmds_clock <= 0 ||
		     (u64)clock * 10 > (u64)info->max_tmds_clock * 8))
			max_bpc = min(max_bpc, 8U);
		if (device_property_read_bool(&msm_dp_display->pdev->dev,
					      "qcom,a14-acpi-dp3-native"))
			max_bpc = min(max_bpc, 8U);
	}

	/*
	 * The HDMI sink behind a Type-C DP converter has a TMDS limit
	 * independent of the upstream DP payload budget.
	 */
	a14_typec_hdmi = info->is_hdmi &&
		device_property_present(&msm_dp_display->pdev->dev,
					"qcom,a14-acpi-typec-port");
	if (a14_typec_hdmi && info->max_tmds_clock > 0) {
		enum drm_output_color_format format = yuv420 ?
			DRM_OUTPUT_COLOR_FORMAT_YCBCR420 : DRM_OUTPUT_COLOR_FORMAT_RGB444;
		u64 limit = (u64)info->max_tmds_clock * 1000;
		u64 tmds_8 = drm_hdmi_compute_mode_clock(mode, 8, format);
		u64 tmds_10 = drm_hdmi_compute_mode_clock(mode, 10, format);

		if (!tmds_8 || tmds_8 > limit)
			return -EINVAL;
		if (!tmds_10 || tmds_10 > limit)
			max_bpc = min(max_bpc, 8U);
	}

	bpp = msm_dp_utils_select_bpp(info->bpc, max_bpc,
				      clock, dp->panel->link_info.rate,
				      dp->panel->link_info.num_lanes,
				      yuv420, force_yuv422_10,
				      state->hdr_enabled && state->hdr_sdp.db[2] !=
				      HDMI_EOTF_TRADITIONAL_GAMMA_SDR);
	if (bpp < 0)
		return bpp;

	if (a14_typec_hdmi && bpp < 24)
		return -EINVAL;

	state->bpp = bpp;
	if ((force_yuv420_10 || force_yuv422_10) && bpp != 30)
		return -EINVAL;

	if (a14_acpi_dp2)
		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI DP2: atomic mode %ux%u clock_khz=%u SDR=%d bpp=%d max_bpc=%u yuv420=%d yuv422=%d\n",
			 mode->hdisplay, mode->vdisplay, clock,
			 !state->hdr_enabled, bpp, max_bpc, yuv420, force_yuv422_10);
	if ((force_yuv420_10 || force_yuv422_10) &&
	    conn_state->colorspace != DRM_MODE_COLORIMETRY_DEFAULT &&
	    conn_state->colorspace != DRM_MODE_COLORIMETRY_BT709_YCC)
		return -EINVAL;
	state->colorspace = (force_yuv420_10 || force_yuv422_10) ?
		DRM_MODE_COLORIMETRY_BT709_YCC : conn_state->colorspace;
	/*
	 * Both MSA and VSC can describe YCbCr 4:2:2. Select only one.
	 * Legacy MSA encodes BT.709 explicitly in MISC0[4:1] and must
	 * use CTA limited-range values.
	 */
	if (force_yuv422_10 && READ_ONCE(a14_hdmi_yuv422_legacy_msa) &&
	    state->a14_yuv422_full_range)
		return -EINVAL;

	state->vsc_enabled = yuv420 ||
			     (force_yuv422_10 &&
			      !READ_ONCE(a14_hdmi_yuv422_legacy_msa)) ||
			     (state->colorspace != DRM_MODE_COLORIMETRY_DEFAULT &&
			      !(force_yuv422_10 &&
				READ_ONCE(a14_hdmi_yuv422_legacy_msa))) ||
			     state->hdr_enabled;
	if (force_yuv422_10)
		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI 422: signal=%s bpc=%d range=%s\n",
			 state->vsc_enabled ? "VSC" : "MSA",
			 bpp / 3,
			 state->a14_yuv422_full_range ? "full" : "CTA");
	if (!state->vsc_enabled)
		return 0;

	if (dp->panel->link_caps_valid && !dp->panel->vsc_sdp_supported)
		return -EINVAL;

	return msm_dp_utils_pack_vsc_sdp(&state->vsc_sdp, state->colorspace,
					bpp / 3, yuv420, force_yuv422_10,
					state->a14_yuv422_full_range);
}

static int msm_dp_display_prepare(struct msm_dp_display_private *dp)
{
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;
	int rc;

	if (msm_dp_display->is_edp) {
		rc = msm_dp_hpd_plug_handle(dp);
		if (rc)
			return rc;
	}

	rc = pm_runtime_resume_and_get(&msm_dp_display->pdev->dev);
	if (rc) {
		DRM_ERROR("failed to pm_runtime_resume\n");
		scoped_guard(mutex, &dp->plugged_lock) {
			if (dp->plugged && !msm_dp_display->power_on)
				a14_edp_power_down_locked(dp, true);
		}
		return rc;
	}

	dp->stream_pm_active = true;

	return 0;
}

static int msm_dp_display_prepare_link_locked(struct msm_dp_display_private *dp,
					      const struct msm_dp_bridge_state *state)
{
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;
	int rc = 0;
	bool force_link_train = false;

	drm_dbg_dp(dp->drm_dev, "sink_count=%d\n", dp->link->sink_count);

	lockdep_assert_held(&dp->plugged_lock);

	if (state->vsc_enabled && !dp->panel->vsc_sdp_supported)
		return -EINVAL;

	if (dp->link->sink_count == 0)
		return -ENOTCONN;

	if (!msm_dp_display->power_on) {
		rc = msm_dp_display_host_phy_init(dp);
		if (rc < 0)
			return rc;
		/* Native Type-C validates the link trained below before retraining. */
		force_link_train =
			!device_property_present(&msm_dp_display->pdev->dev,
						 "qcom,a14-acpi-typec-port") ||
			dp->panel->video_test ||
			(dp->link->sink_request & (DP_TEST_LINK_TRAINING |
						    DP_TEST_LINK_PHY_TEST_PATTERN));
	}

	/*
	 * Power the external PS185 DP receiver back on before retraining.
	 * This is only needed if an opt-in system suspend sent DP D3.
	 */
	if (dp->a14_sleep_d3_sent) {
		rc = msm_dp_link_psm_config(dp->link, &dp->panel->link_info,
					    false);
		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI sleep: PS185 D0 resume rc=%d\n", rc);
		if (rc)
			return rc;
		dp->a14_sleep_d3_sent = false;
	}

	dp->stream_link_attempted = true;
	rc = msm_dp_ctrl_on_link(dp->ctrl, dp->panel);
	if (rc) {
		DRM_ERROR("Failed link training (rc=%d)\n", rc);
		return rc;
	}

	return msm_dp_ctrl_prepare_stream_on(dp->ctrl, dp->panel, force_link_train);
}

static int msm_dp_display_enable(struct msm_dp_display_private *dp,
				 struct msm_dp_panel *msm_dp_panel,
				 const struct msm_dp_bridge_state *state)
{
	int rc = 0;
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;

	lockdep_assert_held(&dp->plugged_lock);

	drm_dbg_dp(dp->drm_dev, "sink_count=%d\n", dp->link->sink_count);
	if (msm_dp_display->power_on) {
		drm_dbg_dp(dp->drm_dev, "Link already setup, return\n");
		return 0;
	}

	rc = msm_dp_ctrl_on_stream(dp->ctrl, msm_dp_panel, state);
	if (!rc) {
		if (device_property_read_bool(&msm_dp_display->pdev->dev,
					      "qcom,a14-acpi-dp2-external")) {
			struct msm_dp_bridge_state *saved = &dp->a14_committed_stream;

			/* Do not retain DRM bridge-state pointers across commits. */
			saved->bpp = state->bpp;
			saved->colorspace = state->colorspace;
			saved->vsc_enabled = state->vsc_enabled;
			saved->a14_yuv422_full_range = state->a14_yuv422_full_range;
			saved->vsc_sdp = state->vsc_sdp;
			saved->hdr_enabled = state->hdr_enabled;
			saved->hdr_sdp = state->hdr_sdp;
			dp->a14_committed_stream_valid = true;
		}
		msm_dp_display->power_on = true;
	}

	return rc;
}

static int msm_dp_display_post_enable(struct msm_dp *msm_dp_display,
				      const struct msm_dp_bridge_state *state)
{
	struct msm_dp_display_private *dp;
	u32 rate;
	int ret;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	lockdep_assert_held(&dp->plugged_lock);

	if (a14_edp_native(dp)) {
		ret = msm_dp_ctrl_a14_psr_wake(dp->ctrl, dp->panel,
					      msm_dp_display->psr_supported, state);
		if (ret)
			return ret;
	}

	rate = dp->link->link_params.rate;

	if (dp->audio_supported) {
		dp->audio->bw_code = drm_dp_link_rate_to_bw_code(rate);
		dp->audio->lane_count = dp->link->link_params.num_lanes;
	}

	/* signal the connect event late to synchronize video and display */
	msm_dp_display_handle_plugged_change(msm_dp_display, true);

	if (!a14_edp_native(dp) && msm_dp_display->psr_supported)
		msm_dp_ctrl_config_psr(dp->ctrl, dp->panel, !state->vsc_enabled);

	return 0;
}

static void msm_dp_display_audio_notify_disable(struct msm_dp_display_private *dp)
{
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;

	/* wait only if audio was enabled */
	if (msm_dp_display->audio_enabled) {
		/* signal the disconnect event */
		msm_dp_display_handle_plugged_change(msm_dp_display, false);
		if (!wait_for_completion_timeout(&dp->audio_comp,
				HZ * 5))
			DRM_ERROR("audio comp timeout\n");
	}

	msm_dp_display->audio_enabled = false;
}

static int msm_dp_display_disable(struct msm_dp_display_private *dp,
				  struct msm_dp_panel *msm_dp_panel)
{
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;

	lockdep_assert_held(&dp->plugged_lock);

	dp->video_test_blocked = false;

	if (!msm_dp_display->power_on)
		return 0;

	msm_dp_panel_disable_vsc_sdp(msm_dp_panel);
	msm_dp_panel_disable_hdr_sdp(msm_dp_panel);

	msm_dp_ctrl_off_pixel_clk(dp->ctrl, msm_dp_panel->stream_id);

	drm_dbg_dp(dp->drm_dev, "sink count: %d\n", dp->link->sink_count);
	return 0;
}

/**
 * msm_dp_display_mode_valid - callback to determine if specified mode is valid
 * @dp: Pointer to dp display structure
 * @info: display info
 * @mode: Pointer to drm mode structure
 * Returns: Validity status for specified mode
 */
enum drm_mode_status msm_dp_display_mode_valid(struct msm_dp *dp,
					       const struct drm_display_info *info,
					       const struct drm_display_mode *mode)
{
	const u32 num_components = 3, default_bpp = 24;
	struct msm_dp_display_private *msm_dp_display;
	struct msm_dp_link_info *link_info;
	u32 mode_rate_khz = 0, supported_rate_khz = 0, mode_bpp = 0;
	int mode_pclk_khz = mode->clock;
	int link_pclk_khz;
	bool is_yuv_420;

	if (!dp || !mode_pclk_khz || !dp->connector) {
		DRM_ERROR("invalid params\n");
		return -EINVAL;
	}

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);
	link_info = &msm_dp_display->panel->link_info;

	is_yuv_420 = msm_dp_a14_yuv420_mode(dp->connector, mode);

	/*
	 * YUV 420 is carried over DP by signalling the colorimetry through a
	 * VSC SDP, so a 420-only mode cannot be driven without VSC SDP support.
	 */
	if (is_yuv_420 && !msm_dp_display->panel->vsc_sdp_supported)
		return MODE_NO_420;

	link_pclk_khz = is_yuv_420 ? mode_pclk_khz / 2 : mode_pclk_khz;

	if (is_yuv_420 || msm_dp_display->wide_bus_supported)
		mode_pclk_khz /= 2;

	if (mode_pclk_khz > DP_MAX_PIXEL_CLK_KHZ)
		return MODE_CLOCK_HIGH;

	mode_bpp = dp->connector->display_info.bpc * num_components;
	if (!mode_bpp)
		mode_bpp = default_bpp;

	mode_bpp = msm_dp_panel_get_mode_bpp(msm_dp_display->panel,
			mode_bpp, link_pclk_khz);

	mode_rate_khz = link_pclk_khz * mode_bpp;
	supported_rate_khz = link_info->num_lanes * link_info->rate * 8;

	if (mode_rate_khz > supported_rate_khz)
		return MODE_BAD;

	return MODE_OK;
}

static int a14_add_oc_modes(struct msm_dp *dp, const struct drm_edid *edid)
{
	static const unsigned int rates[] = { 62, 65, 70, 75, 80, 85, 90 };
	const struct edid *raw = drm_edid_raw(edid);
	struct drm_connector *connector = dp->connector;
	struct drm_display_mode *mode, *base = NULL;
	unsigned int i;
	int count = 0;

	if (!a14_panel_oc_max || a14_panel_oc_max < 62 || a14_panel_oc_max > 90 ||
	    !raw || raw->mfg_id[0] != 0x4c || raw->mfg_id[1] != 0x83 ||
	    raw->prod_code[0] != 0x0d || raw->prod_code[1] != 0x42)
		return 0;

	list_for_each_entry(mode, &connector->probed_modes, head) {
		if ((mode->type & DRM_MODE_TYPE_PREFERRED) &&
		    mode->hdisplay == 1920 && mode->vdisplay == 1200 &&
		    mode->htotal == 2080 && mode->vtotal == 1236 &&
		    mode->clock == 154260) {
			base = mode;
			break;
		}
	}
	if (!base)
		return 0;

	for (i = 0; i < ARRAY_SIZE(rates); i++) {
		if (rates[i] > a14_panel_oc_max)
			break;
		mode = drm_mode_duplicate(connector->dev, base);
		if (!mode)
			break;
		mode->type = DRM_MODE_TYPE_DRIVER;
		mode->clock = DIV_ROUND_CLOSEST_ULL((u64)base->htotal *
						 base->vtotal * rates[i], 1000);
		drm_mode_set_name(mode);
		drm_mode_probed_add(connector, mode);
		count++;
	}
	dev_warn(&dp->pdev->dev, "A14_V14_OC: %d experimental modes, preferred=60Hz ceiling=%uHz; panel acceptance unverified\n",
		 count, a14_panel_oc_max);
	return count;
}

/* The native HPD reference keeps AUX powered until unplug takes plugged_lock. */
static int a14_typec_get_modes(struct msm_dp_display_private *dp,
			       struct drm_connector *connector)
{
	struct device *dev = &dp->msm_dp_display.pdev->dev;
	const struct drm_edid *edid;
	int port = a14_typec_dp_port(dev);
	int state, ret;

	if (port < 0)
		return 0;

	guard(mutex)(&dp->plugged_lock);
	state = atomic_read(&a14_typec_dp_state[port]);
	if (!dp->plugged || !dp->phy_initialized || !dp->panel->link_caps_valid ||
	    !dp->link->sink_count || !(state & A14_TYPEC_DP_HPD) ||
	    (state & A14_TYPEC_DP_LOST))
		return 0;

	/* Reprobe a settled receiver without narrowing a live checked mode. */
	ret = msm_dp_ctrl_a14_refresh_link_limits(dp->ctrl, dp->panel,
						 !dp->msm_dp_display.power_on);
	if (ret == -ENOLINK || ret == -EAGAIN)
		return 0;

	/* DRM may have dropped the property during an earlier disconnected probe. */
	if (!connector->edid_blob_ptr) {
		edid = drm_edid_read_ddc(connector, &dp->aux->ddc);
		if (!edid)
			return 0;
		if (!drm_edid_valid(edid) ||
		    ((atomic_read(&a14_typec_dp_state[port]) ^ state) &
		     (A14_TYPEC_DP_HPD | A14_TYPEC_DP_LOST | A14_TYPEC_DP_LANES))) {
			drm_edid_free(edid);
			return 0;
		}
		ret = drm_edid_connector_update(connector, edid);
		drm_edid_free(edid);
		if (ret)
			return 0;
		dp->audio_supported = connector->display_info.has_audio;
		dev_info_ratelimited(dev, "Type-C DP: recovered sink EDID during mode probe\n");
	}

	return drm_edid_connector_add_modes(connector);
}

int msm_dp_display_get_modes(struct msm_dp *dp)
{
	struct msm_dp_display_private *msm_dp_display;
	const struct drm_edid *edid = NULL;
	struct drm_connector *connector;
	struct device *dev;
	int ret;

	if (!dp) {
		DRM_ERROR("invalid params\n");
		return 0;
	}

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);
	connector = msm_dp_display->panel->connector;
	dev = &dp->pdev->dev;

	if (msm_dp_display->a14_typec_bound)
		return a14_typec_get_modes(msm_dp_display, connector);

	/*
	 * DT eDP panels populate EDID through their panel driver. The native
	 * ACPI panel has no such bridge: read EDID here, before DRM selects
	 * a mode. Reading it for the first time in atomic_enable is too late
	 * and makes the probe helper substitute 1024x768 fallback modes.
	 */
	if (!dev->of_node && dp->is_edp &&
	    device_property_read_bool(dev, "qcom,a14-acpi-dp3-native")) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret < 0) {
			drm_edid_connector_update(connector, NULL);
			dev_err(dev, "A14_DP3_EDID: AUX power-up failed: %d\n", ret);
			return 0;
		}
		mutex_lock(&msm_dp_display->plugged_lock);
		msm_dp_aux_enable_xfers(msm_dp_display->aux, true);

		/* The mode's bandwidth check needs DPCD limits as well as EDID. */
		ret = msm_dp_panel_read_link_caps(msm_dp_display->panel, connector);
		if (ret) {
			dev_err(dev, "A14_DP5_CAPS: sink capability read failed: %d\n", ret);
			ret = 0;
			goto out_edid;
		}
		{
			u8 config[2];

			ret = drm_dp_dpcd_read_data(msm_dp_display->aux, DP_LINK_BW_SET,
						    config, sizeof(config));
			if (!ret)
				ret = msm_dp_ctrl_a14_set_link_limits(msm_dp_display->ctrl,
						msm_dp_display->panel,
						drm_dp_bw_code_to_link_rate(config[0]),
						config[1] & DP_LANE_COUNT_MASK);
			if (ret) {
				ret = 0;
				goto out_edid;
			}
		}
		dev_info(dev,
			 "A14_DP5_CAPS: max_link_khz=%u max_lanes=%u before_mode_selection=1\n",
			 (unsigned int)msm_dp_display->panel->link_info.rate,
			 (unsigned int)msm_dp_display->panel->link_info.num_lanes);
		edid = drm_edid_read_ddc(connector, &msm_dp_display->aux->ddc);
		if (!drm_edid_valid(edid)) {
			dev_err(dev, "A14_DP3_EDID: no valid EDID; refusing fallback modes\n");
			ret = 0;
		} else {
			ret = drm_edid_connector_update(connector, edid);
			if (ret)
				dev_err(dev, "A14_DP3_EDID: connector update failed: %d\n", ret);
			else {
				ret = drm_edid_connector_add_modes(connector);
				if (ret > 0)
					ret += a14_add_oc_modes(dp, edid);
			}
		}
out_edid:
		if (ret <= 0)
			drm_edid_connector_update(connector, NULL);
		drm_edid_free(edid);
		mutex_unlock(&msm_dp_display->plugged_lock);
		/* IRQ work may take plugged_lock while synchronous suspend drains it. */
		pm_runtime_put_sync(dev);
		dev_info(dev, "A14_DP3_EDID: modes=%d read_before_mode_selection=1\n",
			 max(ret, 0));
		return max(ret, 0);
	}

	return drm_edid_connector_add_modes(connector);
}

bool msm_dp_display_check_video_test(struct msm_dp *dp)
{
	struct msm_dp_display_private *msm_dp_display;

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&msm_dp_display->plugged_lock);

	return msm_dp_display->panel->video_test;
}

int msm_dp_display_set_video_test(struct msm_dp *dp, bool enable)
{
	struct msm_dp_display_private *msm_dp_display;

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&msm_dp_display->plugged_lock);

	return msm_dp_display_set_video_test_locked(msm_dp_display, enable);
}

void msm_dp_snapshot(struct msm_disp_state *disp_state, struct msm_dp *dp)
{
	struct msm_dp_display_private *msm_dp_display;

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	/*
	 * if we are reading registers we need the link clocks to be on
	 * however till DP cable is connected this will not happen as we
	 * do not know the resolution to power up with. Hence check the
	 * power_on status before dumping DP registers to avoid crash due
	 * to unclocked access
	 */
	if (!dp->power_on)
		return;

	msm_disp_snapshot_add_block(disp_state, msm_dp_display->ahb_len,
				    msm_dp_display->ahb_base, "dp_ahb");
	msm_disp_snapshot_add_block(disp_state, msm_dp_display->aux_len,
				    msm_dp_display->aux_base, "dp_aux");
	msm_disp_snapshot_add_block(disp_state, msm_dp_display->link_len,
				    msm_dp_display->link_base, "dp_link");
	if (msm_dp_display->mst2link_base)
		msm_disp_snapshot_add_block(disp_state, msm_dp_display->mst2link_len,
					    msm_dp_display->mst2link_base, "dp_mst2link");
	if (msm_dp_display->mst3link_base)
		msm_disp_snapshot_add_block(disp_state, msm_dp_display->mst3link_len,
					    msm_dp_display->mst3link_base, "dp_mst3link");

	for (int i = 0; i < DP_STREAM_MAX; i++) {
		if (!msm_dp_ctrl_stream_clks_on(msm_dp_display->ctrl, i))
			continue;
		msm_disp_snapshot_add_block(disp_state, msm_dp_display->pixel_len[i],
					    msm_dp_display->pixel_base[i], "dp_p%d", i);
	}
}

bool msm_dp_display_a14_psr_allowed(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	return msm_dp_ctrl_a14_psr_allowed(dp->ctrl);
}

static void msm_dp_display_a14_psr_recover_locked(struct msm_dp_display_private *dp)
{
	lockdep_assert_held(&dp->plugged_lock);
	if (!msm_dp_ctrl_a14_psr_recovery_needed(dp->ctrl) ||
	    !dp->msm_dp_display.connector)
		return;
	/* Recovery work takes connection_mutex only after dropping plugged_lock. */
	dp->link_failed = true;
	schedule_work(&dp->link_status_work);
}

/*
 * Confirm the receiver exit even if continuous rendering keeps resetting
 * the DRM idle-entry timer. No extra runtime reference: the active stream
 * already owns one, and unprepare clears power_on under plugged_lock before
 * releasing it. A freezable workqueue excludes system-sleep MMIO/AUX access.
 */
static void msm_dp_display_a14_psr_poll_locked(struct msm_dp_display_private *dp)
{
	lockdep_assert_held(&dp->plugged_lock);
	if (dp->a14_psr_poll_enabled && dp->msm_dp_display.power_on &&
	    !dp->a14_edp_d0_required && dp->stream_pm_active &&
	    msm_dp_ctrl_stream_clks_on(dp->ctrl, dp->panel->stream_id) &&
	    msm_dp_ctrl_a14_psr_resync_pending(dp->ctrl))
		queue_delayed_work(system_freezable_wq, &dp->a14_psr_resync_work,
				   msecs_to_jiffies(100));
}

static void msm_dp_display_a14_psr_resync_work(struct work_struct *work)
{
	struct msm_dp_display_private *dp = container_of(to_delayed_work(work),
			struct msm_dp_display_private, a14_psr_resync_work);
	int ret;

	guard(mutex)(&dp->plugged_lock);
	if (!dp->a14_psr_poll_enabled || !dp->msm_dp_display.power_on ||
	    dp->a14_edp_d0_required || !dp->stream_pm_active ||
	    !msm_dp_ctrl_stream_clks_on(dp->ctrl, dp->panel->stream_id))
		return;

	ret = msm_dp_ctrl_a14_psr_confirm_exit(dp->ctrl);
	if (ret == -EAGAIN)
		msm_dp_display_a14_psr_poll_locked(dp);
	else if (ret)
		msm_dp_display_a14_psr_recover_locked(dp);
}

int msm_dp_display_a14_psr_prepare(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	int ret;

	guard(mutex)(&dp->plugged_lock);
	if (!display->power_on || !display->psr_supported || !dp->plugged)
		return -EAGAIN;
	ret = msm_dp_ctrl_a14_psr_prepare(dp->ctrl, dp->panel);
	if (ret)
		msm_dp_display_a14_psr_recover_locked(dp);
	msm_dp_display_a14_psr_poll_locked(dp);
	return ret;
}

void msm_dp_display_a14_psr_abort(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);
	if (display->power_on) {
		msm_dp_ctrl_a14_psr_abort(dp->ctrl);
		msm_dp_display_a14_psr_recover_locked(dp);
		msm_dp_display_a14_psr_poll_locked(dp);
	}
}

bool msm_dp_display_a14_psr_begin_exit(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);
	if (!display->power_on)
		return false;
	return msm_dp_ctrl_a14_psr_begin_exit(dp->ctrl);
}

void msm_dp_display_a14_psr_finish_exit(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);
	if (!display->power_on)
		return;
	msm_dp_ctrl_a14_psr_finish_exit(dp->ctrl);
	msm_dp_display_a14_psr_recover_locked(dp);
	msm_dp_display_a14_psr_poll_locked(dp);
}

bool msm_dp_display_a14_psr_quiesce(struct msm_dp *display)
{
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&dp->plugged_lock);
	if (!display->power_on)
		return false;
	return msm_dp_ctrl_a14_psr_quiesce(dp->ctrl, dp->panel);
}

void msm_dp_display_set_psr(struct msm_dp *msm_dp_display, bool enter)
{
	struct msm_dp_display_private *dp;

	if (!msm_dp_display) {
		DRM_ERROR("invalid params\n");
		return;
	}

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);
	guard(mutex)(&dp->plugged_lock);

	msm_dp_ctrl_set_psr(dp->ctrl, dp->panel, enter);
	if (!enter) {
		msm_dp_display_a14_psr_recover_locked(dp);
		msm_dp_display_a14_psr_poll_locked(dp);
	}
}

enum drm_connector_status msm_edp_bridge_detect(struct drm_bridge *bridge,
						struct drm_connector *connector)
{
	struct msm_dp *display = to_dp_bridge(bridge)->msm_dp_display;
	struct msm_dp_display_private *dp = container_of(display,
			struct msm_dp_display_private, msm_dp_display);
	struct drm_panel *panel;
	u8 dpcd[DP_RECEIVER_CAP_SIZE];
	bool prepared;
	int ret;

	/* The fixed panel's bandwidth capabilities survive power cycles. */
	scoped_guard(mutex, &dp->plugged_lock) {
		if (dp->panel->link_caps_valid)
			return connector_status_connected;
	}

	/* Discovery precedes the first modeset; do not power up in atomic check. */
	panel = of_drm_find_panel(display->next_bridge->of_node);
	if (IS_ERR(panel))
		return connector_status_unknown;

	ret = pm_runtime_resume_and_get(&display->pdev->dev);
	if (ret < 0)
		goto put_panel;

	prepared = panel->prepared;
	if (!prepared)
		drm_panel_prepare(panel);
	if (!panel->prepared) {
		ret = -EIO;
		goto put_pm;
	}

	scoped_guard(mutex, &dp->plugged_lock) {
		ret = drm_dp_read_dpcd_caps(dp->aux, dpcd);
		if (!ret) {
			dp->link->lttpr_count = msm_dp_display_lttpr_init(dp, dpcd);
			ret = msm_dp_panel_read_link_caps(dp->panel, connector);
		}
	}

	if (!prepared)
		drm_panel_unprepare(panel);
put_pm:
	pm_runtime_put_sync(&display->pdev->dev);
put_panel:
	drm_panel_put(panel);
	if (ret < 0)
		drm_dbg_dp(dp->drm_dev, "eDP capability discovery failed: %d\n", ret);

	/* A failed AUX access does not mean the fixed panel was disconnected. */
	return connector_status_connected;
}

/**
 * msm_dp_bridge_detect - callback to determine if connector is connected
 *
 * @bridge: Pointer to drm bridge structure
 * @connector: Pointer to drm connector structure
 *
 * Returns: where there is a display connected to the DPTX (returning
 * disconnected for branch devices without DP Sinks being connected).
 */
enum drm_connector_status msm_dp_bridge_detect(struct drm_bridge *bridge,
					       struct drm_connector *connector)
{
	struct msm_dp_bridge *msm_dp_bridge = to_dp_bridge(bridge);
	struct msm_dp *dp = msm_dp_bridge->msm_dp_display;
	int status = connector_status_disconnected;
	struct msm_dp_display_private *priv;
	u8 dpcd[DP_RECEIVER_CAP_SIZE];
	struct drm_dp_desc desc;
	bool phy_deinit;
	bool put;
	int ret;

	dp = to_dp_bridge(bridge)->msm_dp_display;

	priv = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	/* The Type-C HPD worker owns the PHY and the plugged reference. */
	if (a14_typec_dp_port(&dp->pdev->dev) >= 0) {
		guard(mutex)(&priv->plugged_lock);
		return priv->plugged && priv->panel->link_caps_valid &&
		       priv->link->sink_count ? connector_status_connected : status;
	}

	ret = pm_runtime_resume_and_get(&dp->pdev->dev);
	if (ret) {
		DRM_ERROR("failed to pm_runtime_resume\n");
		return status;
	}

	mutex_lock(&priv->plugged_lock);
	put = false;

	ret = msm_dp_display_host_phy_init(priv);
	if (ret < 0) {
		put = true;
		goto unlock;
	}
	phy_deinit = ret;

	msm_dp_aux_enable_xfers(priv->aux, true);

	ret = msm_dp_aux_is_link_connected(priv->aux);
	DRM_DEBUG_DP("aux link status: %x\n", ret);
	if (!priv->plugged && !ret) {
		DRM_DEBUG_DP("aux not connected\n");
		priv->plugged = false;
		goto end;
	}

	ret = drm_dp_read_dpcd_caps(priv->aux, dpcd);
	if (ret) {
		DRM_DEBUG_DP("failed to read caps\n");
		priv->plugged = false;
		goto end;
	}

	ret = drm_dp_read_desc(priv->aux, &desc, drm_dp_is_branch(dpcd));
	if (ret) {
		DRM_DEBUG_DP("failed to read desc\n");
		priv->plugged = false;
		goto end;
	}

	status = connector_status_connected;
	priv->plugged = true;

	if (drm_dp_read_sink_count_cap(connector, dpcd, &desc)) {
		int sink_count = drm_dp_read_sink_count(priv->aux);

		drm_dbg_dp(dp->drm_dev, "sink_count = %d\n", sink_count);

		if (sink_count <= 0)
			status = connector_status_disconnected;
	}

end:
	/*
	 * If we detected the DPRX, leave the controller on so that it doesn't
	 * lose the state.
	 */
	if (!priv->plugged) {
		if (phy_deinit) {
			msm_dp_aux_enable_xfers(priv->aux, false);
			msm_dp_display_host_phy_exit(priv);
		}

		put = true;
	}
unlock:
	mutex_unlock(&priv->plugged_lock);

	if (put)
		pm_runtime_put_sync(&dp->pdev->dev);

	return status;
}

static irqreturn_t msm_dp_display_irq_handler(int irq, void *dev_id)
{
	struct msm_dp_display_private *dp = dev_id;
	u32 hpd_isr_status;
	unsigned long flags;
	irqreturn_t ret = IRQ_HANDLED;

	hpd_isr_status = msm_dp_aux_get_hpd_intr_status(dp->aux);

	if (hpd_isr_status & 0x0F) {
		drm_dbg_dp(dp->drm_dev, "type=%d isr=0x%x\n",
			dp->msm_dp_display.connector_type, hpd_isr_status);

		spin_lock_irqsave(&dp->irq_thread_lock, flags);
		dp->hpd_isr_status |= hpd_isr_status;
		ret = IRQ_WAKE_THREAD;
		spin_unlock_irqrestore(&dp->irq_thread_lock, flags);
	}

	/* DP controller isr */
	ret |= msm_dp_ctrl_isr(dp->ctrl, dp->panel);

	return ret;
}

static irqreturn_t msm_dp_display_irq_thread(int irq, void *dev_id)
{
	struct msm_dp_display_private *dp = dev_id;
	irqreturn_t ret = IRQ_NONE;
	unsigned long flags;
	u32 hpd_isr_status;

	spin_lock_irqsave(&dp->irq_thread_lock, flags);
	hpd_isr_status = dp->hpd_isr_status;
	dp->hpd_isr_status = 0;
	spin_unlock_irqrestore(&dp->irq_thread_lock, flags);

	if (a14_typec_dp_port(&dp->msm_dp_display.pdev->dev) >= 0)
		return IRQ_HANDLED;

	if (hpd_isr_status & DP_DP_HPD_UNPLUG_INT_MASK)
		drm_bridge_hpd_notify(dp->msm_dp_display.bridge,
				      connector_status_disconnected);

	if (hpd_isr_status & DP_DP_HPD_PLUG_INT_MASK)
		drm_bridge_hpd_notify(dp->msm_dp_display.bridge,
				      connector_status_connected);

	/*
	 * A short HPD IRQ is a sink service request rather than a physical
	 * connection change. Leave legacy hotplug behavior in place until
	 * the DP2-specific service handler is explicitly enabled.
	 */
	if (a14_hdmi_hpd_service &&
	    device_property_read_bool(&dp->msm_dp_display.pdev->dev,
				      "qcom,a14-acpi-dp2-external") &&
	    (hpd_isr_status & DP_DP_HPD_REPLUG_INT_MASK) &&
	    !(hpd_isr_status & (DP_DP_HPD_PLUG_INT_MASK |
				DP_DP_HPD_UNPLUG_INT_MASK)))
		drm_bridge_hpd_notify(dp->msm_dp_display.bridge,
				      connector_status_connected);

	if (hpd_isr_status & DP_DP_IRQ_HPD_INT_MASK) {
		struct device *dev = &dp->msm_dp_display.pdev->dev;
		bool dp2 = device_property_read_bool(dev,
						  "qcom,a14-acpi-dp2-external");

		if (!dp2 || !a14_hdmi_hpd_service) {
			drm_bridge_hpd_notify(dp->msm_dp_display.bridge,
					      connector_status_connected);
		} else if (!(hpd_isr_status &
			     (DP_DP_HPD_PLUG_INT_MASK |
			      DP_DP_HPD_UNPLUG_INT_MASK |
			      DP_DP_HPD_REPLUG_INT_MASK)) &&
			   pm_runtime_get_if_in_use(dev) > 0) {
			int rc = 0;

			if (msm_dp_aux_is_link_connected(dp->aux) == ISR_CONNECTED)
				rc = msm_dp_irq_hpd_handle(dp);
			if (rc && rc != -ENODEV)
				dev_dbg(dev, "HPD IRQ service failed: %d\n", rc);

			/*
			 * A synchronous runtime-PM put could invoke disable_irq()
			 * from this same threaded IRQ and deadlock on itself.
			 */
			pm_runtime_put(dev);
		}
	}

	ret = IRQ_HANDLED;

	return ret;
}

static int msm_dp_display_request_irq(struct msm_dp_display_private *dp)
{
	int rc = 0;
	struct platform_device *pdev = dp->msm_dp_display.pdev;

	dp->irq = platform_get_irq(pdev, 0);
	if (dp->irq < 0) {
		DRM_ERROR("failed to get irq\n");
		return dp->irq;
	}

	spin_lock_init(&dp->irq_thread_lock);
	irq_set_status_flags(dp->irq, IRQ_NOAUTOEN);
	rc = devm_request_threaded_irq(&pdev->dev, dp->irq,
				       msm_dp_display_irq_handler,
				       msm_dp_display_irq_thread,
				       IRQ_TYPE_LEVEL_HIGH,
				       "dp_display_isr", dp);

	if (rc < 0) {
		DRM_ERROR("failed to request IRQ%u: %d\n",
				dp->irq, rc);
		return rc;
	}

	return 0;
}

static const struct drm_bridge_funcs a14_ps185_bridge_funcs = {
	.atomic_duplicate_state = drm_atomic_helper_bridge_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_bridge_destroy_state,
	.atomic_create_state = drm_atomic_helper_bridge_create_state,
};

static int a14_ps185_register(struct device *dev, struct msm_dp *dp)
{
	struct drm_bridge *bridge;
	int ret;

	bridge = __devm_drm_bridge_alloc(dev, sizeof(*bridge), 0,
					 &a14_ps185_bridge_funcs);
	if (IS_ERR(bridge))
		return PTR_ERR(bridge);

	bridge->type = DRM_MODE_CONNECTOR_HDMIA;
	bridge->interlace_allowed = true;

	ret = devm_drm_bridge_add(dev, bridge);
	if (ret)
		return ret;

	dp->next_bridge = bridge;
	dev_info(dev, "A14 HDMI: PS185HDM passive bridge registered\n");
	return 0;
}

static const struct msm_dp_desc *msm_dp_display_get_desc(struct platform_device *pdev)
{
	const struct msm_dp_desc *descs = of_device_get_match_data(&pdev->dev);
	struct resource *res;
	int i;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return NULL;
	if (!pdev->dev.of_node) {
		bool dp2 = device_property_read_bool(&pdev->dev,
						     "qcom,a14-acpi-dp2-external");
		bool dp3 = device_property_read_bool(&pdev->dev,
						     "qcom,a14-acpi-dp3-native");

		u32 index;

		if (!dmi_match(DMI_PRODUCT_NAME, "ASUS Zenbook A14 UX3407RA_UX3407RA"))
			return NULL;

		if (device_property_present(&pdev->dev, "qcom,a14-acpi-typec-port")) {
			if (dp2 || dp3 ||
			    device_property_read_u32(&pdev->dev, "qcom,a14-acpi-typec-port", &index) ||
			    index > 1 ||
			    !device_property_present(&pdev->dev, "qcom,typec-connector"))
				return NULL;
		} else {
			if (dp2 == dp3)
				return NULL;
			index = dp2 ? 2 : 3;
		}

		if (res->start != msm_dp_desc_x1e80100[index].io_start)
			return NULL;
		descs = msm_dp_desc_x1e80100;
	}
	if (!descs)
		return NULL;

	for (i = 0; descs[i].io_start; i++) {
		if (descs[i].io_start == res->start)
			return &descs[i];
	}

	dev_err(&pdev->dev, "unknown displayport instance\n");
	return NULL;
}

static int msm_dp_display_probe_tail(struct device *dev)
{
	struct msm_dp *dp = dev_get_drvdata(dev);
	int ret;

	/*
	 * External bridges are mandatory for eDP interfaces: one has to
	 * provide at least an eDP panel (which gets wrapped into panel-bridge).
	 *
	 * For DisplayPort interfaces external bridges are optional, so
	 * silently ignore an error if one is not present (-ENODEV).
	 */
	if (device_property_read_bool(dev, "qcom,a14-acpi-dp2-external")) {
		ret = a14_ps185_register(dev, dp);
		if (ret)
			return ret;
	} else {
		dp->next_bridge = devm_drm_of_get_bridge(&dp->pdev->dev,
							  dp->pdev->dev.of_node, 1, 0);
		if (IS_ERR(dp->next_bridge)) {
			ret = PTR_ERR(dp->next_bridge);
			dp->next_bridge = NULL;
			if (dp->is_edp || ret != -ENODEV)
				return ret;
		}
	}

	ret = component_add(dev, &msm_dp_display_comp_ops);
	if (ret)
		DRM_ERROR("component add failed, rc=%d\n", ret);

	return ret;
}

static int msm_dp_auxbus_done_probe(struct drm_dp_aux *aux)
{
	return msm_dp_display_probe_tail(aux->dev);
}

static int msm_dp_display_get_connector_type(struct platform_device *pdev,
					 const struct msm_dp_desc *desc)
{
	struct device_node *node = pdev->dev.of_node;
	struct device_node *aux_bus = of_get_child_by_name(node, "aux-bus");
	struct device_node *panel = of_get_child_by_name(aux_bus, "panel");
	int connector_type;

	if (panel)
		connector_type = DRM_MODE_CONNECTOR_eDP;
	else
		connector_type = DRM_MODE_SUBCONNECTOR_DisplayPort;

	of_node_put(panel);
	of_node_put(aux_bus);

	return connector_type;
}

static void __iomem *msm_dp_ioremap(struct platform_device *pdev, int idx, size_t *len)
{
	struct resource *res;
	void __iomem *base;

	base = devm_platform_get_and_ioremap_resource(pdev, idx, &res);
	if (!IS_ERR(base))
		*len = resource_size(res);

	return base;
}

static void __iomem *msm_dp_ioremap_optional(struct platform_device *pdev,
					     int idx, size_t *len)
{
	struct resource *res;
	void __iomem *base;

	if (len)
		*len = 0;

	res = platform_get_resource(pdev, IORESOURCE_MEM, idx);
	if (!res)
		return NULL;

	base = devm_ioremap_resource(&pdev->dev, res);
	if (!IS_ERR(base))
		*len = resource_size(res);

	return base;
}

#define DP_DEFAULT_AHB_OFFSET	0x0000
#define DP_DEFAULT_AHB_SIZE	0x0200
#define DP_DEFAULT_AUX_OFFSET	0x0200
#define DP_DEFAULT_AUX_SIZE	0x0200
#define DP_DEFAULT_LINK_OFFSET	0x0400
#define DP_DEFAULT_LINK_SIZE	0x0C00
#define DP_DEFAULT_P0_OFFSET	0x1000
#define DP_DEFAULT_P0_SIZE	0x0400

static int msm_dp_display_get_io(struct msm_dp_display_private *display)
{
	struct platform_device *pdev = display->msm_dp_display.pdev;
	int i;

	display->ahb_base = msm_dp_ioremap(pdev, 0, &display->ahb_len);
	if (IS_ERR(display->ahb_base))
		return PTR_ERR(display->ahb_base);

	display->aux_base = msm_dp_ioremap(pdev, 1, &display->aux_len);
	if (IS_ERR(display->aux_base)) {
		if (display->aux_base != ERR_PTR(-EINVAL)) {
			DRM_ERROR("unable to remap aux region: %pe\n", display->aux_base);
			return PTR_ERR(display->aux_base);
		}

		/*
		 * The initial binding had a single reg, but in order to
		 * support variation in the sub-region sizes this was split.
		 * msm_dp_ioremap() will fail with -EINVAL here if only a single
		 * reg is specified, so fill in the sub-region offsets and
		 * lengths based on this single region.
		 */
		if (display->ahb_len < DP_DEFAULT_P0_OFFSET + DP_DEFAULT_P0_SIZE) {
			DRM_ERROR("legacy memory region not large enough\n");
			return -EINVAL;
		}

		display->ahb_len = DP_DEFAULT_AHB_SIZE;
		display->aux_base = display->ahb_base + DP_DEFAULT_AUX_OFFSET;
		display->aux_len = DP_DEFAULT_AUX_SIZE;
		display->link_base = display->ahb_base + DP_DEFAULT_LINK_OFFSET;
		display->link_len = DP_DEFAULT_LINK_SIZE;
		display->pixel_base[0] = display->ahb_base + DP_DEFAULT_P0_OFFSET;
		display->pixel_len[DP_STREAM_0] = DP_DEFAULT_P0_SIZE;

		return 0;
	}

	display->link_base = msm_dp_ioremap(pdev, 2, &display->link_len);
	if (IS_ERR(display->link_base)) {
		DRM_ERROR("unable to remap link region: %pe\n", display->link_base);
		return PTR_ERR(display->link_base);
	}

	display->pixel_base[0] = msm_dp_ioremap(pdev, 3,
					  &display->pixel_len[DP_STREAM_0]);
	if (IS_ERR(display->pixel_base[0]))
		return PTR_ERR(display->pixel_base[0]);

	for (i = DP_STREAM_1; i < DP_STREAM_MAX; i++) {
		display->pixel_base[i] = msm_dp_ioremap_optional(pdev, i + 3,
							   &display->pixel_len[i]);
		if (IS_ERR(display->pixel_base[i]))
			return PTR_ERR(display->pixel_base[i]);
		if (!display->pixel_base[i])
			break;
	}

	display->mst2link_base = msm_dp_ioremap_optional(pdev, 7, &display->mst2link_len);
	if (IS_ERR(display->mst2link_base))
		return PTR_ERR(display->mst2link_base);

	display->mst3link_base = msm_dp_ioremap_optional(pdev, 8, &display->mst3link_len);
	if (IS_ERR(display->mst3link_base))
		return PTR_ERR(display->mst3link_base);

	return 0;
}

static int msm_dp_display_probe(struct platform_device *pdev)
{
	int rc = 0;
	struct msm_dp_display_private *dp;
	const struct msm_dp_desc *desc;

	if (!pdev) {
		DRM_ERROR("pdev not found\n");
		return -ENODEV;
	}

	dp = devm_kzalloc(&pdev->dev, sizeof(*dp), GFP_KERNEL);
	if (!dp)
		return -ENOMEM;

	desc = msm_dp_display_get_desc(pdev);
	if (!desc)
		return -EINVAL;

	dp->msm_dp_display.pdev = pdev;
	dp->id = desc->id;
	dp->msm_dp_display.connector_type = pdev->dev.of_node ?
		msm_dp_display_get_connector_type(pdev, desc) :
		(device_property_read_bool(&pdev->dev, "qcom,a14-acpi-dp2-external") ||
		 device_property_present(&pdev->dev, "qcom,a14-acpi-typec-port") ?
		 DRM_MODE_CONNECTOR_DisplayPort : DRM_MODE_CONNECTOR_eDP);
	dp->wide_bus_supported = desc->wide_bus_supported;
	dp->msm_dp_display.is_edp =
		(dp->msm_dp_display.connector_type == DRM_MODE_CONNECTOR_eDP);
	dp->hpd_isr_status = 0;

	mutex_init(&dp->plugged_lock);
	mutex_init(&dp->a14_bl_lock);
	INIT_WORK(&dp->link_status_work, msm_dp_display_link_status_work);
	INIT_DELAYED_WORK(&dp->a14_typec_check, a14_typec_dp_check_work);
	INIT_DELAYED_WORK(&dp->a14_psr_resync_work,
			  msm_dp_display_a14_psr_resync_work);

	rc = msm_dp_display_get_io(dp);
	if (rc)
		return rc;

	rc = msm_dp_init_sub_modules(dp);
	if (rc) {
		DRM_ERROR("init sub module failed\n");
		return -EPROBE_DEFER;
	}

	/* Store DP audio handle inside DP display */
	dp->msm_dp_display.msm_dp_audio = dp->audio;

	init_completion(&dp->audio_comp);

	platform_set_drvdata(pdev, &dp->msm_dp_display);

	rc = devm_pm_runtime_enable(&pdev->dev);
	if (rc)
		goto err;

	rc = msm_dp_display_request_irq(dp);
	if (rc)
		goto err;

	if (!pdev->dev.of_node) {
		if (device_property_read_bool(&pdev->dev, "qcom,a14-acpi-dp2-external"))
			rc = msm_dp_display_probe_tail(&pdev->dev);
		else
			rc = component_add(&pdev->dev, &msm_dp_display_comp_ops);
		if (rc)
			goto err;
	} else if (dp->msm_dp_display.is_edp) {
		rc = devm_of_dp_aux_populate_bus(dp->aux, msm_dp_auxbus_done_probe);
		if (rc) {
			DRM_ERROR("eDP auxbus population failed, rc=%d\n", rc);
			goto err;
		}
	} else {
		rc = msm_dp_display_probe_tail(&pdev->dev);
		if (rc)
			goto err;
	}

	return rc;

err:
	msm_dp_display_deinit_sub_modules(dp);
	return rc;
}

static void msm_dp_display_remove(struct platform_device *pdev)
{
	struct msm_dp_display_private *dp = dev_get_dp_display_private(&pdev->dev);

	if (dp->a14_backlight) {
		devm_backlight_device_unregister(&pdev->dev, dp->a14_backlight);
		dp->a14_backlight = NULL;
	}
	component_del(&pdev->dev, &msm_dp_display_comp_ops);
	msm_dp_display_deinit_sub_modules(dp);
	platform_set_drvdata(pdev, NULL);
}

static int msm_dp_pm_runtime_suspend(struct device *dev)
{
	struct msm_dp_display_private *dp = dev_get_dp_display_private(dev);

	disable_irq(dp->irq);

	if (dp->msm_dp_display.is_edp) {
		msm_dp_display_host_phy_exit(dp);
		msm_dp_aux_hpd_disable(dp->aux);
	} else if (a14_typec_dp_port(dev) >= 0) {
		msm_dp_aux_hpd_disable(dp->aux);
	}
	msm_dp_display_host_deinit(dp);

	return 0;
}

static int msm_dp_pm_runtime_resume(struct device *dev)
{
	struct msm_dp_display_private *dp = dev_get_dp_display_private(dev);
	int ret;

	/*
	 * for eDP, host cotroller, HPD block and PHY are enabled here
	 * but with HPD irq disabled
	 *
	 * for DP, only host controller is enabled here.
	 * HPD block is enabled at msm_dp_bridge_hpd_enable()
	 * PHY will be enabled at plugin handler later
	 */
	msm_dp_display_host_init(dp);
	if (dp->msm_dp_display.is_edp) {
		msm_dp_aux_hpd_enable(dp->aux);
		ret = msm_dp_display_host_phy_init(dp);
		if (ret < 0) {
			msm_dp_aux_hpd_disable(dp->aux);
			msm_dp_display_host_deinit(dp);
			return ret;
		}
	} else if (a14_typec_dp_port(dev) >= 0) {
		msm_dp_aux_hpd_enable(dp->aux);
		msm_dp_aux_hpd_intr_disable(dp->aux);
	}

	enable_irq(dp->irq);
	return 0;
}

static const struct dev_pm_ops msm_dp_pm_ops = {
	SET_RUNTIME_PM_OPS(msm_dp_pm_runtime_suspend, msm_dp_pm_runtime_resume, NULL)
	SET_SYSTEM_SLEEP_PM_OPS(pm_runtime_force_suspend,
				pm_runtime_force_resume)
};

static struct platform_driver msm_dp_display_driver = {
	.probe  = msm_dp_display_probe,
	.remove = msm_dp_display_remove,
	.driver = {
		.name = "msm-dp-display",
		.of_match_table = msm_dp_dt_match,
		.suppress_bind_attrs = true,
		.pm = &msm_dp_pm_ops,
	},
};

int __init msm_dp_register(void)
{
	int ret;

	ret = platform_driver_register(&msm_dp_display_driver);
	if (ret)
		DRM_ERROR("Dp display driver register failed");

	return ret;
}

void __exit msm_dp_unregister(void)
{
	platform_driver_unregister(&msm_dp_display_driver);
}

bool msm_dp_needs_periph_flush(const struct msm_dp *msm_dp_display,
			       const struct drm_display_mode *mode)
{
	struct msm_dp_display_private *dp = container_of(msm_dp_display,
					struct msm_dp_display_private, msm_dp_display);

	return dp->sdp_needs_flush;
}

bool msm_dp_wide_bus_available(const struct msm_dp *msm_dp_display)
{
	struct msm_dp_display_private *dp;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	if (dp->panel->msm_dp_mode.out_fmt_is_yuv_420)
		return false;

	return dp->wide_bus_supported;
}

void msm_dp_display_debugfs_init(struct msm_dp *msm_dp_display, struct dentry *root, bool is_edp)
{
	struct msm_dp_display_private *dp;
	struct device *dev;
	int rc;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);
	dev = &dp->msm_dp_display.pdev->dev;

	rc = msm_dp_debug_init(dev, dp->panel, dp->link, msm_dp_display, root, is_edp);
	if (rc)
		DRM_ERROR("failed to initialize debug, rc = %d\n", rc);
}

int msm_dp_modeset_init(struct msm_dp *msm_dp_display, struct drm_device *dev,
			struct drm_encoder *encoder, bool yuv_supported)
{
	struct msm_dp_display_private *msm_dp_priv;
	int ret;

	msm_dp_display->drm_dev = dev;

	msm_dp_priv = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	ret = msm_dp_bridge_init(msm_dp_display, dev, encoder, yuv_supported);
	if (ret) {
		DRM_DEV_ERROR(dev->dev,
			"failed to create dp bridge: %d\n", ret);
		return ret;
	}

	msm_dp_display->connector = msm_dp_drm_connector_init(msm_dp_display, encoder);
	if (IS_ERR(msm_dp_display->connector)) {
		ret = PTR_ERR(msm_dp_display->connector);
		DRM_DEV_ERROR(dev->dev,
			"failed to create dp connector: %d\n", ret);
		msm_dp_display->connector = NULL;
		return ret;
	}

	msm_dp_priv->panel->connector = msm_dp_display->connector;

	return 0;
}

void msm_dp_display_atomic_pre_enable(struct msm_dp *msm_dp_display,
				      struct drm_atomic_commit *state)
{
	struct msm_dp_display_private *dp;
	struct drm_crtc *crtc;
	struct drm_crtc_state *crtc_state;
	struct drm_bridge_state *bridge_state, *old_bridge_state;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	crtc = drm_atomic_get_new_crtc_for_encoder(state, msm_dp_display->bridge->encoder);
	if (!crtc)
		return;
	crtc_state = drm_atomic_get_new_crtc_state(state, crtc);
	bridge_state = drm_atomic_get_new_bridge_state(state, msm_dp_display->bridge);
	old_bridge_state = drm_atomic_get_old_bridge_state(state, msm_dp_display->bridge);

	/*
	 * The DPU encoder's .atomic_enable() reads the mode's YUV420 / wide bus
	 * state and runs before the bridge's .atomic_enable(), so the mode must
	 * be programmed here, in .atomic_pre_enable().
	 */
	msm_dp_display_set_mode(msm_dp_display, &crtc_state->adjusted_mode, dp->panel,
				to_dp_bridge_state(bridge_state),
				to_dp_bridge_state(old_bridge_state));
}

static void msm_dp_display_abort_enable_locked(struct msm_dp_display_private *dp)
{
	bool keep_aux;
	int ret;

	lockdep_assert_held(&dp->plugged_lock);

	if (dp->stream_pm_active && dp->plugged)
		a14_edp_power_down_locked(dp, true);

	keep_aux = !dp->msm_dp_display.is_edp && dp->plugged &&
		msm_dp_aux_is_link_connected(dp->aux);

	if (dp->stream_link_attempted) {
		/* The AUX peer is the remaining dongle, not its absent sink. */
		if (keep_aux && !dp->link->sink_count && dp->phy_initialized)
			msm_dp_link_psm_config(dp->link, &dp->panel->link_info, true);

		msm_dp_ctrl_off_pixel_clk(dp->ctrl, dp->panel->stream_id);
		msm_dp_ctrl_off_link(dp->ctrl, dp->panel);
		dp->stream_link_attempted = false;

		/* Mainlink power-off can also power down the AUX circuitry. */
		msm_dp_display_host_phy_exit(dp);
		if (keep_aux) {
			ret = msm_dp_display_host_phy_init(dp);
			if (ret < 0) {
				DRM_ERROR("Failed to restore AUX PHY: %d\n", ret);
				msm_dp_aux_enable_xfers(dp->aux, false);
			}
		}
	} else if (!keep_aux) {
		msm_dp_display_host_phy_exit(dp);
	}
	dp->msm_dp_display.power_on = false;
	dp->a14_committed_stream_valid = false;
}

static void msm_dp_display_unprepare(struct msm_dp_display_private *dp)
{
	struct msm_dp *msm_dp_display = &dp->msm_dp_display;

	/* MST-capable baseline releases the mainlink after stream disable. */
	scoped_guard(mutex, &dp->plugged_lock) {
		if (dp->stream_link_attempted) {
			if (READ_ONCE(a14_hdmi_sleep_d3) &&
			    dp->a14_hdmi_system_suspending &&
			    device_property_read_bool(&msm_dp_display->pdev->dev,
						      "qcom,a14-acpi-dp2-external") &&
			    dp->link->sink_count && dp->phy_initialized) {
				int rc = msm_dp_link_psm_config(dp->link,
							     &dp->panel->link_info, true);
				dev_info(&msm_dp_display->pdev->dev,
					 "A14 HDMI sleep: PS185 D3 suspend rc=%d\n", rc);
				dp->a14_sleep_d3_sent = !rc;
			} else if (!dp->link->sink_count && dp->phy_initialized) {
				msm_dp_link_psm_config(dp->link, &dp->panel->link_info, true);
			}
			msm_dp_ctrl_off_link(dp->ctrl, dp->panel);
			dp->stream_link_attempted = false;
			if (!dp->link->sink_count)
				msm_dp_ctrl_reinit_phy(dp->ctrl);
			else
				msm_dp_display_host_phy_exit(dp);
		}
		dp->msm_dp_display.power_on = false;
		dp->a14_live_hpd_rearm_needed = false;
		dp->a14_committed_stream_valid = false;
	}

	/* Runtime suspend may drain IRQ work taking plugged_lock. */
	if (dp->stream_pm_active) {
		pm_runtime_put_sync(&msm_dp_display->pdev->dev);
		dp->stream_pm_active = false;
	}

	drm_dbg_dp(dp->drm_dev, "type=%d Done\n", msm_dp_display->connector_type);
}

void msm_dp_display_atomic_enable(struct msm_dp *msm_dp_display,
				  struct drm_atomic_commit *state)
{
	struct drm_bridge_state *bridge_state;
	const struct msm_dp_bridge_state *dp_state;
	int rc = 0;
	struct msm_dp_display_private *dp;

	dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	bridge_state = drm_atomic_get_new_bridge_state(state, msm_dp_display->bridge);
	dp_state = to_dp_bridge_state(bridge_state);

	rc = msm_dp_display_prepare(dp);
	if (rc)
		goto err_prepare;

	mutex_lock(&dp->plugged_lock);

	rc = msm_dp_display_prepare_link_locked(dp, dp_state);
	if (rc) {
		DRM_ERROR("DP display prepare failed, rc=%d\n", rc);
		goto err;
	}

	rc = msm_dp_display_enable(dp, dp->panel, dp_state);
	if (rc) {
		DRM_ERROR("DP display enable failed, rc=%d\n", rc);
		goto err;
	}
	a14_aux_backlight_register(dp);
	rc = msm_dp_display_post_enable(msm_dp_display, dp_state);
	if (rc) {
		DRM_ERROR("DP display post enable failed, rc=%d\n", rc);
		goto err;
	}

	if (device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp3-native"))
		dev_info(&msm_dp_display->pdev->dev,
			 "A14_DP5_STREAM: enabled=1 link_khz=%u lanes=%u bpp=%u\n",
			 dp->link->link_params.rate, dp->link->link_params.num_lanes,
			 (unsigned int)dp->panel->msm_dp_mode.bpp);

	if (device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp3-native"))
		dev_info(&msm_dp_display->pdev->dev,
			 "A14_V14_STREAM: hdr=%u eotf=%u vsc=%u bpp=%u clock_khz=%d link_khz=%u lanes=%u color_handoff_pending=%u\n",
			 dp_state->hdr_enabled, dp_state->hdr_enabled ? dp_state->hdr_sdp.db[2] : 0,
			 dp_state->vsc_enabled, (unsigned int)dp->panel->msm_dp_mode.bpp,
			 dp->panel->msm_dp_mode.drm_mode.clock,
			 dp->link->link_params.rate, dp->link->link_params.num_lanes,
			 msm_dp_ctrl_a14_psr_color_pending(dp->ctrl));
	msm_dp_display_reset_link_status(dp);
	if (dp->a14_typec_bound) {
		dp->a14_typec_stream = true;
		dp->link->sink_request &= ~DP_LINK_STATUS_UPDATED;
		a14_typec_dp_check_later(dp, 1000);
	}
	mutex_unlock(&dp->plugged_lock);

	drm_dbg_dp(msm_dp_display->drm_dev, "type=%d Done\n", msm_dp_display->connector_type);
	return;

err:
	msm_dp_display_abort_enable_locked(dp);
	mutex_unlock(&dp->plugged_lock);
err_prepare:
	if (msm_dp_display->is_edp)
		msm_dp_hpd_unplug_handle(dp);
	msm_dp_display_unprepare(dp);
	scoped_guard(mutex, &dp->plugged_lock) {
		dp->video_test_blocked = false;
		dp->link_failed = true;
		/* Keep reporting BAD, but notify only once until recovery. */
		schedule_work(&dp->link_status_work);
	}
}

void msm_dp_display_atomic_disable(struct msm_dp *dp)
{
	struct msm_dp_display_private *msm_dp_display;

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	guard(mutex)(&msm_dp_display->plugged_lock);

	if (msm_dp_display->a14_typec_bound) {
		msm_dp_display->a14_typec_stream = false;
		cancel_delayed_work(&msm_dp_display->a14_typec_check);
	}

	/*
	 * If .atomic_enable() bailed out - link training failure is the common
	 * case - the mainlink was never brought up and ->power_on stayed false.
	 * Driving the PUSH_IDLE pattern into a controller that was never
	 * enabled times out, and .atomic_post_disable() then drops the
	 * controller's runtime-PM reference without tearing the PHY back down,
	 * because msm_dp_display_disable() returns early on !power_on.  On
	 * glymur (Snapdragon X2 Elite) that combination is answered by a
	 * TrustZone-level SOCCP/ADSP force-stop and a silent SoC reset.
	 * There is nothing to push idle, so leave it alone.
	 */
	if (!dp->power_on)
		return;

	msm_dp_ctrl_push_idle(msm_dp_display->ctrl);
}

void msm_dp_display_atomic_post_disable(struct msm_dp *dp)
{
	struct msm_dp_display_private *msm_dp_display;

	msm_dp_display = container_of(dp, struct msm_dp_display_private, msm_dp_display);

	if (dp->is_edp) {
		scoped_guard(mutex, &msm_dp_display->plugged_lock) {
			/* Cancel deferred source ownership before receiver D3. */
			msm_dp_ctrl_a14_psr_quiesce(msm_dp_display->ctrl,
						  msm_dp_display->panel);
			a14_edp_power_down_locked(msm_dp_display, false);
		}
		msm_dp_hpd_unplug_handle(msm_dp_display);
	}

	msm_dp_display_audio_notify_disable(msm_dp_display);

	scoped_guard(mutex, &msm_dp_display->plugged_lock)
		msm_dp_display_disable(msm_dp_display, msm_dp_display->panel);

	msm_dp_display_unprepare(msm_dp_display);
}

void msm_dp_bridge_hpd_enable(struct drm_bridge *bridge)
{
	struct msm_dp_bridge *msm_dp_bridge = to_dp_bridge(bridge);
	struct msm_dp *msm_dp_display = msm_dp_bridge->msm_dp_display;
	struct msm_dp_display_private *dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);
	int port = a14_typec_dp_port(&msm_dp_display->pdev->dev);

	if (port >= 0) {
		a14_typec_dp_replay(port);
		return;
	}

	/*
	 * this is for external DP with hpd irq enabled case,
	 * step-1: msm_dp_pm_runtime_resume() enable dp host only
	 * step-2: enable hdp block and have hpd irq enabled here
	 * step-3: waiting for plugin irq while phy is not initialized
	 * step-4: DP PHY is initialized at plugin handler before link training
	 *
	 */
	if (pm_runtime_resume_and_get(&msm_dp_display->pdev->dev)) {
		DRM_ERROR("failed to resume power\n");
		return;
	}

	msm_dp_aux_hpd_enable(dp->aux);
	msm_dp_aux_hpd_intr_enable(dp->aux);
}

void msm_dp_bridge_hpd_disable(struct drm_bridge *bridge)
{
	struct msm_dp_bridge *msm_dp_bridge = to_dp_bridge(bridge);
	struct msm_dp *msm_dp_display = msm_dp_bridge->msm_dp_display;
	struct msm_dp_display_private *dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);

	if (a14_typec_dp_port(&msm_dp_display->pdev->dev) >= 0)
		return;

	msm_dp_aux_hpd_intr_disable(dp->aux);
	msm_dp_aux_hpd_disable(dp->aux);

	pm_runtime_put_sync(&msm_dp_display->pdev->dev);
}

void msm_dp_bridge_hpd_notify(struct drm_bridge *bridge,
			      struct drm_connector *connector,
			      enum drm_connector_status status)
{
	struct msm_dp_bridge *msm_dp_bridge = to_dp_bridge(bridge);
	struct msm_dp *msm_dp_display = msm_dp_bridge->msm_dp_display;
	struct msm_dp_display_private *dp = container_of(msm_dp_display, struct msm_dp_display_private, msm_dp_display);
	u32 hpd_link_status = 0;
	bool a14_recover_fast_hpd = false;
	int port = a14_typec_dp_port(&msm_dp_display->pdev->dev);

	if (port >= 0) {
		int state;

		/*
		 * Bridge detection also invokes this callback. Only firmware
		 * work can perform the native HPD transition or service an IRQ.
		 */
		if (current_work() != a14_typec_dp_work(port))
			return;
		state = atomic_fetch_andnot(A14_TYPEC_DP_IRQ | A14_TYPEC_DP_LOST,
					    &a14_typec_dp_state[port]);
		if (state & A14_TYPEC_DP_LOST && READ_ONCE(dp->plugged))
			msm_dp_hpd_unplug_handle(dp);
		if (!(state & A14_TYPEC_DP_HPD))
			return;

		if (!READ_ONCE(dp->plugged)) {
			if (msm_dp_hpd_plug_handle(dp))
				return;
		} else if ((state & A14_TYPEC_DP_IRQ) &&
			   READ_ONCE(dp->phy_initialized)) {
			msm_dp_irq_hpd_handle(dp);
		}
		scoped_guard(mutex, &dp->plugged_lock)
			a14_typec_dp_check_later(dp, state & A14_TYPEC_DP_IRQ ? 0 : 100);
		return;
	}

	if (pm_runtime_resume_and_get(&msm_dp_display->pdev->dev)) {
		DRM_ERROR("failed to pm_runtime_resume\n");
		return;
	}

	hpd_link_status = msm_dp_aux_is_link_connected(dp->aux);
	if (device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp2-external"))
		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI DP2 HPD: notification=%d aux_hpd=%#x plugged=%d power_on=%d\n",
			 status, hpd_link_status, dp->plugged,
			 msm_dp_display->power_on);

	drm_dbg_dp(dp->drm_dev, "type=%d link hpd_link_status=0x%x, status=%d\n",
		   msm_dp_display->connector_type, hpd_link_status, status);

	/*
	 * Cold-plug HDMI trace:
	 * at 10.65 s HPD fell and at 11.05 s returned, but power_on stayed 1;
	 * after a physical replug the compositor finally disables the stream.
	 * Only a fast reassert while stale video is ON requests one recovery.
	 * Initial connect (power_on=0), internal eDP and normal IRQ pulses
	 * are never modified. No PHY reset or high-voltage clock change here.
	 */
	/*
	 * msm_dp_aux_is_link_connected() returns the 3-bit hardware HPD
	 * state: ISR_CONNECTED (2) means connected. v16 incorrectly compared
	 * it against ISR_HPD_REPLUG_COUNT (5), an unrelated event enum
	 * value, making the one-shot recovery unreachable on the observed
	 * AUX HPD=0x2 transition.
	 *
	 * Gate recovery on stale stream state, not the event counter:
	 * connected HPD while userspace still has an enabled DP stream
	 * (power_on) and the previous HPD notification unplugged the sink.
	 */
	if (a14_hdmi_hpd_recover_requested &&
	    status == connector_status_connected &&
	    hpd_link_status == ISR_CONNECTED &&
	    device_property_read_bool(&msm_dp_display->pdev->dev,
				      "qcom,a14-acpi-dp2-external")) {
		bool was_plugged, already_sent, stream_powered;

		mutex_lock(&dp->plugged_lock);
		was_plugged = dp->plugged;
		already_sent = dp->a14_hpd_recovery_sent;
		stream_powered = msm_dp_display->power_on;
		a14_recover_fast_hpd = !was_plugged &&
			stream_powered && !already_sent;
		mutex_unlock(&dp->plugged_lock);

		dev_info(&msm_dp_display->pdev->dev,
			 "A14 HDMI DP2 coldplug v17: hpd_state=%#x prev_plugged=%d stream_on=%d already_sent=%d candidate=%d\n",
			 hpd_link_status, was_plugged, stream_powered,
			 already_sent, a14_recover_fast_hpd);
	}

	if (status == connector_status_connected) {
		bool a14_dp2, duplicate, replay = false;
		bool a14_notify_resume_modeset = false;
		int rc = 0;

		a14_dp2 = device_property_read_bool(&msm_dp_display->pdev->dev,
						     "qcom,a14-acpi-dp2-external");
		mutex_lock(&dp->plugged_lock);
		duplicate = a14_dp2 && hpd_link_status == ISR_CONNECTED &&
			dp->plugged && dp->panel->link_caps_valid &&
			!dp->a14_live_hpd_rearm_needed;
		mutex_unlock(&dp->plugged_lock);

		if (duplicate) {
			dev_info(&msm_dp_display->pdev->dev,
				 "A14 HDMI v19: duplicate HPD connected ignored; live state preserved\n");
		} else if (hpd_link_status == ISR_HPD_REPLUG_COUNT) {
			msm_dp_hpd_unplug_handle(dp);
			rc = msm_dp_hpd_plug_handle(dp);
		} else if (hpd_link_status == ISR_IRQ_HPD_PULSE_COUNT) {
			rc = msm_dp_irq_hpd_handle(dp);
		} else {
			rc = msm_dp_hpd_plug_handle(dp);
		}

		/*
		 * If HPD fell with an active encoder, the old code exited
		 * the PHY without ever restoring VIDEO on replug. Now replay
		 * precisely the last checked bridge mode after the receiver
		 * has been reprobed, without a userspace LINK_STATUS_BAD and
		 * without touching internal eDP or DPU clocks.
		 */
		mutex_lock(&dp->plugged_lock);
		if (a14_dp2 && dp->a14_live_hpd_rearm_needed &&
		    dp->plugged && msm_dp_display->power_on && !rc &&
		    dp->panel->link_caps_valid && dp->phy_initialized) {
			replay = true;
			/*
			 * An HPD callback cannot run on_stream() a second time:
			 * its pixel clock is still enabled and the normal atomic
			 * enable path rejects double-enabling with -EINVAL.
			 * Existing link maintenance is built for active video.
			 */
			rc = msm_dp_ctrl_recover_active_stream(
				dp->ctrl, dp->panel,
				READ_ONCE(a14_hdmi_rearm_source) &&
				dp->a14_committed_stream_valid ?
				&dp->a14_committed_stream : NULL);
			if (rc == -ESTALE && msm_dp_claim_resume_modeset_locked(dp)) {
				a14_notify_resume_modeset = true;
				dev_warn(&msm_dp_display->pdev->dev,
					 "A14 HDMI: committed source depth no longer matches DP panel; full modeset required\n");
			}
			if (!rc) {
				dp->a14_live_hpd_rearm_needed = false;
				if (msm_dp_claim_resume_modeset_locked(dp))
					a14_notify_resume_modeset = true;
			}
		} else if (a14_dp2 && dp->a14_live_hpd_rearm_needed) {
			dev_warn(&msm_dp_display->pdev->dev,
				 "A14 HDMI v20: link maintenance deferred: plugged=%d power=%d caps=%d PHY=%d hpd_rc=%d\n",
				 dp->plugged, msm_dp_display->power_on,
				 dp->panel->link_caps_valid, dp->phy_initialized, rc);
		}
		mutex_unlock(&dp->plugged_lock);

		if (replay)
			dev_info(&msm_dp_display->pdev->dev,
				 "A14 HDMI v20: active mainlink recovery result=%d; DPU/clock reference preserved\n",
				 rc);

		/*
		 * Link maintenance only retrains the DP mainlink. An HDMI bridge
		 * that lost output timing can still require an atomic modeset.
		 * Let DRM/userspace rebuild the full HDMI display path after the
		 * first real HPD drop/reassert following each system resume.
		 * Never signal while holding plugged_lock: hotplug work can
		 * synchronously enter the DRM atomic modeset callbacks.
		 */
		if (a14_notify_resume_modeset) {
			dev_info(&msm_dp_display->pdev->dev,
				 "A14 HDMI resume: downstream HPD bounce after resume; requesting full atomic modeset\n");
			schedule_work(&dp->link_status_work);
		}
	} else {
		msm_dp_hpd_unplug_handle(dp);
	}

	/*
	 * The established link-status BAD + hotplug mechanism asks GNOME/DRM
	 * for a *complete atomic modeset* after a fast cold-boot HPD bounce.
	 * It preserves the internal eDP, and is deliberately limited to one
	 * request until the next kernel boot.
	 */
	if (a14_recover_fast_hpd) {
		bool send = false;

		mutex_lock(&dp->plugged_lock);
		if (dp->plugged && msm_dp_display->power_on &&
		    !dp->a14_hpd_recovery_sent) {
			dp->a14_hpd_recovery_sent = true;
			dp->link_failed = true;
			dp->link_status_notified = false;
			send = true;
		}
		mutex_unlock(&dp->plugged_lock);

		if (send) {
			dev_info(&msm_dp_display->pdev->dev,
				 "A14 HDMI DP2 coldplug v17: stale stream after HPD reconnect; LINK_STATUS_BAD hotplug notification queued\n");
			schedule_work(&dp->link_status_work);
		} else {
			dev_info(&msm_dp_display->pdev->dev,
				 "A14 HDMI DP2 coldplug v17: candidate superseded; no recovery request\n");
		}
	}

	pm_runtime_put_sync(&msm_dp_display->pdev->dev);
}
