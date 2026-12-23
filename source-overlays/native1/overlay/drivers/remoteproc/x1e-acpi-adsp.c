// SPDX-License-Identifier: GPL-2.0-only
/*
 * Native-ACPI full ADSP firmware handoff for Qualcomm X1E platforms.
 * Vendor firmware authentication uses the Qualcomm PAS trust boundary.
 * Firmware transitions are serialized and may be initiated once per boot.
 */
#include <linux/acpi.h>
#include <linux/a14-acpi-ipc.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/crypto.h>
#include <crypto/hash.h>
#include <crypto/sha2.h>
#include <linux/hex.h>
#include <linux/device.h>
#include <linux/elf.h>
#include <linux/err.h>
#include <linux/firmware.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/kmod.h>
#include <linux/workqueue.h>
#include <linux/cpufreq.h>
#include <sound/soc.h>
#include <linux/rpmsg.h>
#include <linux/firmware/qcom/qcom_pas.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/ioport.h>
#include <linux/mailbox/qcom-ipcc.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/interconnect.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/soc/qcom/apr.h>
#include <linux/soc/qcom/mdt_loader.h>
#include <linux/soc/qcom/qcom_aoss.h>
#include <linux/soc/qcom/smem.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include <dt-bindings/mailbox/qcom-ipcc.h>
#include <soc/qcom/x1e-icc.h>
#include "../pmdomain/qcom/qcom-a14-rpmhpd.h"
#include "x1e-acpi-adsp.h"
#include "a14_smp2p_state.h"
#include "a14_proxy_gate.h"

#define A14_SMEM_IN  0x1bbU
#define A14_SMEM_OUT 0x1adU
#define A14_REMOTE_PID 2U
#define A14_PAS_LIGHT 0x1fU
#define A14_PAS_LIGHT_DTB 0x29U
#define A14_PAS_FULL 1U
#define A14_PAS_FULL_DTB 0x24U
#define A14_Q6_FATAL BIT(0)
#define A14_Q6_READY BIT(1)
#define A14_Q6_HANDOVER BIT(2)
#define A14_Q6_STOP_ACK BIT(3)
#define A14_APM_VERIFY_MS 15000U
#define A14_READY_DIAG_MS 3000U

/*
 * This requires the separate opt-in ACPI ICC boot profile. The native
 * RPMh provider is topology-only by default; an ICC set_bw() success
 * without that boot mode must never be reported as a hardware vote.
 */
static bool native_icc_active;
module_param_named(native_icc_active, native_icc_active, bool, 0400);
MODULE_PARM_DESC(native_icc_active,
         "Enable host-controlled ADSP interconnect startup votes in the active ICC boot profile");

static bool autostart;
module_param(autostart, bool, 0400);
MODULE_PARM_DESC(autostart, "Start the verified native ACPI audio lifecycle automatically");


/* Exported by Qualcomm AudioReach when its independent RPMsg client binds. */
/* Exported by this kernel's rpmsg_core; not declared by linux/rpmsg.h. */

extern bool q6apm_is_adsp_ready(void);
extern struct device *rpmsg_find_device(struct device *parent,
				     struct rpmsg_channel_info *chinfo);


static_assert(sizeof(struct a14_smp2p_item) == 340);

struct a14_audio {
	const struct x1e_adsp_board_data *board;
	bool startup_attempted;
	const char *startup_stage;
	int startup_error;
	struct platform_device *pdev;
	struct device *glink_dev;
	struct device *aoss_dev;
	struct device *ipcc_dev;
	struct device *lcx_dev;
	struct device *lmx_dev;
	struct qmp *qmp;
	struct clk *xo;
	struct icc_path *icc_mem;
	struct icc_path *icc_clk_cfg;
	const struct firmware *main_fw;
	const struct firmware *dtb_fw;
	struct qcom_pas_context *main_ctx;
	struct qcom_pas_context *dtb_ctx;
	struct resource *main_resource;
	struct resource *dtb_resource;
	struct a14_smp2p_item *in;
	struct a14_smp2p_item *out;
	struct completion ready;
	struct mutex lock;
	struct mutex smp2p_lock;
	spinlock_t q6_lock;
	phys_addr_t main_reloc;
	phys_addr_t dtb_reloc;
	int watchdog_irq;
	int smp2p_irq;
	int slave_index;
	bool smp2p_sample_valid;
	u32 smp2p_invalid_samples;
	u32 smp2p_rebinds;
	u32 ssr_ack_count;
	int ssr_ack_kick_error;
	bool ssr_ack_allowed;
	struct a14_proxy_gate proxy_gate;
	bool proxy_release_attempted;
	bool proxy_released;
	int proxy_release_error;
	int proxy_recovery_error;
	int proxy_apm_pre_ack_error;
	int proxy_apm_post_ack_error;
	int proxy_apm_post_release_error;
	bool proxy_apm_pre_ack_checked;
	bool proxy_apm_post_ack_checked;
	bool proxy_apm_post_release_checked;
	bool watchdog_registered;
	bool smp2p_registered;
	u32 initial_slave;
	u32 last_slave;
	u32 event_count;
	u32 ready_rise_count;
	u32 ready_fall_count;
	bool ready_confirmed;
	u32 fatal_count;
	u32 handover_count;
	u32 stop_ack_count;
	bool saw_ready_low;
	bool fatal_event;
	bool watchdog_event;
	bool main_pas_requested;
	bool prepared;
	bool prepare_attempted;
	bool entered;
	bool ready_armed;
	bool complete;
	bool metadata_released;
	bool rpmsg_audio_announced;
	bool rpmsg_audio_bound;
	bool apm_responsive;
	bool ready_edge_observed;
	bool glink_rebound;
	bool icc_memory_found;
	bool icc_config_found;
	bool icc_votes_equivalent;
	bool icc_memory_voted;
	bool icc_mem_release_attempted;
	bool icc_mem_released;
	int icc_mem_release_error;
	int icc_mem_recovery_error;
	bool icc_config_voted;
	int icc_last_error;
	int icc_ebi_lookup_error;
	int icc_clk_lookup_error;
	int audio_verify_error;
	unsigned int audio_check_count;
	bool resources_pinned;
	bool qmp_attempted;
	int qmp_error;
	bool icc_attempted;
	bool icc_committed;
	bool icc_faulted;
	int icc_ebi_vote_error;
	int icc_clk_vote_error;
	bool transport_reset_verified;
	bool glink_detached;
	bool established;
	bool power_enabled[2];
	bool clock_enabled;
	bool qmp_voted;
	int failed_step;
	int first_error;
	const char *prepare_stage;
	int prepare_error;
	struct delayed_work boot_work;
	unsigned long boot_deadline;
	unsigned int boot_phase;
	const char *boot_stage;
	int boot_error;
	bool auto_power_ready;
	bool auto_native_attempted;
	bool auto_cpucp_attempted;
	bool auto_stopping;
};


static int a14_check_firmware(const struct firmware *fw,
			      const char *expected)
{
	struct crypto_shash *tfm;
	u8 got[SHA256_DIGEST_SIZE], want[SHA256_DIGEST_SIZE];
	int ret;

	if (!fw || !fw->data || !fw->size)
		return -EINVAL;
	ret = hex2bin(want, expected, sizeof(want));
	if (ret)
		return ret;
	tfm = crypto_alloc_shash("sha256", 0, 0);
	if (IS_ERR(tfm))
		return PTR_ERR(tfm);
	ret = crypto_shash_tfm_digest(tfm, fw->data, fw->size, got);
	crypto_free_shash(tfm);
	if (ret)
		return ret;
	if (memcmp(got, want, sizeof(got)))
		return -EBADMSG;
	return 0;
}

static int a14_acpi_platform(struct device **result, const char *hid)
{
	struct acpi_device *adev;

	adev = acpi_dev_get_first_match_dev(hid, NULL, -1);
	if (!adev)
		return -ENODEV;
	*result = bus_find_device_by_fwnode(&platform_bus_type,
					   acpi_fwnode_handle(adev));
	acpi_dev_put(adev);
	return *result ? 0 : -EPROBE_DEFER;
}

static int a14_validate_smem(struct a14_audio *a)
{
	struct a14_smp2p_header h;
	struct a14_smp2p_snapshot in;
	size_t n;
	void *p;

	p = qcom_smem_get(A14_REMOTE_PID, A14_SMEM_IN, &n);
	if (IS_ERR(p))
		return PTR_ERR(p);
	if (n < sizeof(struct a14_smp2p_item))
		return -EINVAL;
	a->in = p;
	if (!a14_smp2p_read(a->in, 2, 0, "slave-kernel", sizeof("slave-kernel") - 1, &in) ||
	    in.version != 1)
		return -EINVAL;
	if (!a->smp2p_registered) {
		a->slave_index = in.index;
		a->initial_slave = in.value;
		a->last_slave = in.value;
		a->saw_ready_low = !(in.value & A14_Q6_READY);
		a->smp2p_sample_valid = true;
	}
	dev_info(&a->pdev->dev, "initial slave-kernel=%#x (retained; not startup)\n",
		 a->initial_slave);

	p = qcom_smem_get(A14_REMOTE_PID, A14_SMEM_OUT, &n);
	if (IS_ERR(p))
		return PTR_ERR(p);
	if (n < sizeof(struct a14_smp2p_item))
		return -EINVAL;
	a->out = p;
	memcpy(&h, &a->out->header, sizeof(h));
	if (h.magic != A14_SMP2P_MAGIC || h.version != 1 ||
	    h.local_pid != 0 || h.remote_pid != 2 ||
	    h.total_entries != A14_SMP2P_MAX ||
	    h.valid_entries > 1)
		return -EINVAL;
	if (h.valid_entries == 1 &&
	    memcmp(a->out->entry[0].name, "master-kernel",
		   sizeof("master-kernel")))
		return -EBUSY;
	if (!h.valid_entries &&
	    memchr_inv(a->out->entry, 0, sizeof(a->out->entry)))
		return -EBUSY;

	return 0;
}

static int a14_register_master(struct a14_audio *a)
{
	struct a14_smp2p_header h;
	int ret;

	memcpy(&h, &a->out->header, sizeof(h));
	if (h.valid_entries == 1)
		return -EBUSY;
	if (h.valid_entries || memchr_inv(a->out->entry, 0,
					 sizeof(a->out->entry)))
		return -EBUSY;

	memcpy(a->out->entry[0].name, "master-kernel",
	       sizeof("master-kernel"));
	WRITE_ONCE(a->out->entry[0].value, 0);
	wmb();
	WRITE_ONCE(a->out->header.valid_entries, 1);
	wmb();

	ret = qcom_ipcc_send(a->ipcc_dev, IPCC_CLIENT_LPASS,
			    IPCC_MPROC_SIGNAL_SMP2P);
	if (ret)
		return ret;
	a->established = true;
	dev_info(&a->pdev->dev, "outbound master-kernel SMP2P registered\n");
	return 0;
}

static void a14_sample_q6v5_state(struct a14_audio *a)
{
	struct a14_smp2p_snapshot in;
	unsigned long flags;
	u32 now, rose, fell;
	bool notify = false;

	spin_lock_irqsave(&a->q6_lock, flags);
	if (!a14_smp2p_read(a->in, 2, 0, "slave-kernel", sizeof("slave-kernel") - 1, &in)) {
		a->smp2p_invalid_samples++;
		a14_proxy_invalidate(&a->proxy_gate);
		a->smp2p_sample_valid = false;
		a->saw_ready_low = false;
		spin_unlock_irqrestore(&a->q6_lock, flags);
		return;
	}
	now = in.value;
	if (!a->smp2p_sample_valid || a->slave_index != in.index) {
		a->smp2p_rebinds++;
		a14_proxy_invalidate(&a->proxy_gate);
		a->slave_index = in.index;
		a->last_slave = now;
		a->smp2p_sample_valid = true;
		a->saw_ready_low = !(now & A14_Q6_READY);
		if (now & A14_Q6_FATAL) {
			a->fatal_count++;
			a->fatal_event = true;
			notify = a->ready_armed;
		}
		spin_unlock_irqrestore(&a->q6_lock, flags);
		dev_info_ratelimited(&a->pdev->dev,
			"SMP2P rebind index=%d state=%#x features=%#x flags=%#x\n",
			in.index, in.value, in.features, in.flags);
		if (notify)
			complete(&a->ready);
		return;
	}

	rose = ~a->last_slave & now;
	fell = a->last_slave & ~now;
	a14_proxy_event(&a->proxy_gate, &in, rose);
	if (rose || fell) {
		a->event_count++;
		a->last_slave = now;
		if (fell & A14_Q6_READY) {
			a->saw_ready_low = true;
			a->ready_fall_count++;
		}
		if (rose & A14_Q6_READY) {
			a->ready_rise_count++;
			if (a->saw_ready_low && a->ready_armed &&
			    a->main_pas_requested) {
				a->ready_confirmed = true;
				notify = true;
			}
		}
		if (rose & A14_Q6_FATAL) {
			a->fatal_count++;
			a->fatal_event = true;
			if (a->ready_armed)
				notify = true;
		}
		if (rose & A14_Q6_HANDOVER)
			a->handover_count++;
		if (rose & A14_Q6_STOP_ACK)
			a->stop_ack_count++;
	}
	spin_unlock_irqrestore(&a->q6_lock, flags);
	if (rose || fell)
		dev_info_ratelimited(&a->pdev->dev,
			"Q6V5 SMP2P transition now=%#x rise=%#x fall=%#x\n",
			now, rose, fell);
	if (notify)
		complete(&a->ready);
}

static void a14_sample_q6v5(struct a14_audio *a)
{
	struct a14_smp2p_snapshot in, out;
	u32 flags;
	int ret;

	mutex_lock(&a->smp2p_lock);
	a14_sample_q6v5_state(a);
	if (!READ_ONCE(a->ssr_ack_allowed) ||
	    !READ_ONCE(a->main_pas_requested) || !a->established ||
	    READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
		goto done;
	if (!a14_smp2p_read(a->in, 2, 0, "slave-kernel", 12, &in) ||
	    !a14_smp2p_read(a->out, 0, 2, "master-kernel", 13, &out) ||
	    in.version != 1 || out.version != 1 || out.count != 1 ||
	    out.index != 0 || !a->smp2p_sample_valid ||
	    in.index != a->slave_index || in.value != a->last_slave ||
	    (in.value & A14_Q6_FATAL) ||
	    !a14_smp2p_restart_pending(&in, &out))
		goto done;
	if (READ_ONCE(a->in->header.flags) != in.flags ||
	    READ_ONCE(a->out->header.flags) != out.flags)
		goto done;

	flags = a14_smp2p_ack_flags(in.flags, out.flags);
	WRITE_ONCE(a->out->header.flags, flags);
	wmb();
	ret = qcom_ipcc_send(a->ipcc_dev, IPCC_CLIENT_LPASS,
			    IPCC_MPROC_SIGNAL_SMP2P);
	a->ssr_ack_count++;
	a->ssr_ack_kick_error = ret;
	a14_proxy_ack(&a->proxy_gate, &in, ret);
	dev_info(&a->pdev->dev, "SMP2P restart acknowledged flags=%#x kick=%d\n",
		 flags, ret);
done:
	mutex_unlock(&a->smp2p_lock);
}

static irqreturn_t a14_smp2p_interrupt(int irq, void *data)
{
	a14_sample_q6v5(data);
	return IRQ_HANDLED;
}

static irqreturn_t a14_watchdog_interrupt(int irq, void *data)
{
	struct a14_audio *a = data;

	WRITE_ONCE(a->watchdog_event, true);
	dev_err_ratelimited(&a->pdev->dev,
			    "ADSP watchdog interrupt while Q6V5 lifecycle active\n");
	if (READ_ONCE(a->ready_armed))
		complete(&a->ready);
	return IRQ_HANDLED;
}

static bool a14_no_system_ram(struct a14_audio *a)
{
	return region_intersects(a->board->main_phys, a->board->main_size,
				 IORESOURCE_SYSTEM_RAM, IORES_DESC_NONE) == REGION_DISJOINT &&
	       region_intersects(a->board->dtb_phys, a->board->dtb_size,
				 IORESOURCE_SYSTEM_RAM, IORES_DESC_NONE) == REGION_DISJOINT;
}

static void a14_release_firmware(struct a14_audio *a)
{
	if (a->main_fw) {
		release_firmware(a->main_fw);
		a->main_fw = NULL;
	}
	if (a->dtb_fw) {
		release_firmware(a->dtb_fw);
		a->dtb_fw = NULL;
	}
}

static int a14_acquire_power(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;
	struct qcom_a14_lpass_pd_state state;
	int ret;

	a->lcx_dev = devm_qcom_a14_lpass_pd_get(dev, QCOM_A14_LCX);
	if (IS_ERR(a->lcx_dev))
		return PTR_ERR(a->lcx_dev);
	a->lmx_dev = devm_qcom_a14_lpass_pd_get(dev, QCOM_A14_LMX);
	if (IS_ERR(a->lmx_dev))
		return PTR_ERR(a->lmx_dev);

	ret = qcom_a14_lpass_pd_snapshot(a->lcx_dev, &state);
	if (ret)
		return ret;
	if (state.enabled || state.vote_errors || state.vote_requests)
		return -EBUSY;
	if (!state.state_synced)
		return -EPROBE_DEFER;
	ret = qcom_a14_lpass_pd_snapshot(a->lmx_dev, &state);
	if (ret)
		return ret;
	if (state.enabled || state.vote_errors || state.vote_requests)
		return -EBUSY;
	if (!state.state_synced)
		return -EPROBE_DEFER;

	a->xo = devm_clk_get(dev, "bi_tcxo");
	if (IS_ERR(a->xo))
		return PTR_ERR(a->xo);
	if (clk_get_rate(a->xo) != a->board->xo_rate)
		return -EINVAL;

	/*
	 * AOSS QMP is a firmware-owned shared resource registered separately
	 * from the GPU's ACPI provider. Hold its platform device reference.
	 */
	a->aoss_dev = bus_find_device_by_name(&platform_bus_type, NULL,
					     "qcom_aoss_qmp");
	if (!a->aoss_dev)
		return -EPROBE_DEFER;
	a->qmp = dev_get_drvdata(a->aoss_dev);
	if (!a->qmp)
		return -EPROBE_DEFER;

	return 0;
}


/*
 * On ACPI the native interconnect provider can expose its graph while
 * leaving firmware RPMh votes untouched. Finding a path only establishes
 * topology, not equality with Windows RADS power/bus resource votes.
 */
/*
 * Native QNOC uses dynamic node ids, and icc_node_set_name() gives every
 * native node the suffix @<provider-device-name>. Bare DT node labels
 * never match the native ACPI ICC graph.
 */

static int a14_discover_icc_topology(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;

	/* A preflight or failed lookup must not satisfy a later lookup. */
	a->icc_memory_found = false;
	a->icc_config_found = false;
	a->icc_ebi_lookup_error = 0;
	a->icc_clk_lookup_error = 0;

	a->icc_mem = icc_get(dev, a->board->icc_master, a->board->icc_ebi);
	if (IS_ERR(a->icc_mem)) {
		a->icc_ebi_lookup_error = PTR_ERR(a->icc_mem);
		a->icc_mem = NULL;
	} else if (!a->icc_mem) {
		a->icc_ebi_lookup_error = -ENODEV;
	} else {
		a->icc_memory_found = true;
	}

	a->icc_clk_cfg = icc_get(dev, a->board->icc_master, a->board->icc_clk);
	if (IS_ERR(a->icc_clk_cfg)) {
		a->icc_clk_lookup_error = PTR_ERR(a->icc_clk_cfg);
		a->icc_clk_cfg = NULL;
	} else if (!a->icc_clk_cfg) {
		a->icc_clk_lookup_error = -ENODEV;
	} else {
		a->icc_config_found = true;
	}

	/* No RPMh writes during topology discovery. */
	a->icc_votes_equivalent = false;
	dev_info(dev,
		 "OEM BUSARB topology: LPASS->EBI=%u err=%d, LPASS->CLK_CTL=%u err=%d; no vote-equivalence claim\n",
		 a->icc_memory_found, a->icc_ebi_lookup_error,
		 a->icc_config_found, a->icc_clk_lookup_error);
	if (!a->icc_memory_found || !a->icc_config_found) {
		if (a->icc_mem) {
			icc_put(a->icc_mem);
			a->icc_mem = NULL;
		}
		if (a->icc_clk_cfg) {
			icc_put(a->icc_clk_cfg);
			a->icc_clk_cfg = NULL;
		}
		return a->icc_ebi_lookup_error ?: a->icc_clk_lookup_error ?: -ENODEV;
	}
	return 0;
}

static void a14_put_icc_paths(struct a14_audio *a)
{
	if (a->icc_mem) {
		icc_put(a->icc_mem);
		a->icc_mem = NULL;
	}
	if (a->icc_clk_cfg) {
		icc_put(a->icc_clk_cfg);
		a->icc_clk_cfg = NULL;
	}
}


/*
 * The upstream Q6V5 prepare path temporarily requests UINT_MAX peak
 * interconnect bandwidth until DSP startup/handover. Use that
 * established Linux startup convention on the two confirmed X1E
 * routes. The request is NOT equivalent to the Windows RADS values.
 */
static int a14_prepare(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;
	struct resource *mem, *dtb;
	int ret;

	if (a->prepare_attempted || a->prepared || a->entered)
		return -EBUSY;
	a->prepare_attempted = true;
	a->prepare_stage = "pas-check";
	if (!qcom_pas_is_available() ||
	    !qcom_pas_supported(A14_PAS_LIGHT) ||
	    !qcom_pas_supported(A14_PAS_LIGHT_DTB) ||
	    !qcom_pas_supported(A14_PAS_FULL) ||
	    !qcom_pas_supported(A14_PAS_FULL_DTB))
		return -ENOTSUPP;

	if (!a14_no_system_ram(a)) {
		dev_err(dev, "ADSP firmware windows overlap System RAM\n");
		return -EBUSY;
	}

	ret = a14_validate_smem(a);
	if (ret)
		return ret;
	/* The existing host entry has passed name and layout validation. */
	if (READ_ONCE(a->out->header.valid_entries) == 1)
		a->established = true;

	a->prepare_stage = "power-and-aoss";
	if (!a->auto_power_ready) {
		ret = a14_acquire_power(a);
		if (ret) {
			a->prepare_error = ret;
			dev_err(dev, "prepare failure stage=%s errno=%d\n", a->prepare_stage, ret);
			return ret;
		}
	}

	if (!a->dtb_fw) {
		ret = request_firmware(&a->dtb_fw, a->board->dtb_fw, dev);
		if (ret)
			goto release_fw;
	}
	ret = a14_check_firmware(a->dtb_fw, a->board->dtb_hash);
	if (ret)
		goto release_fw;

	if (!a->main_fw) {
		ret = request_firmware(&a->main_fw, a->board->main_fw, dev);
		if (ret)
			goto release_fw;
	}
	ret = a14_check_firmware(a->main_fw, a->board->main_hash);
	if (ret)
		goto release_fw;

	mem = request_mem_region(a->board->main_phys, a->board->main_size,
				 "a14-adsp-full-firmware");
	if (!mem) {
		ret = -EBUSY;
		goto release_fw;
	}
	a->main_resource = mem;

	dtb = request_mem_region(a->board->dtb_phys, a->board->dtb_size,
				 "a14-adsp-dtb-firmware");
	if (!dtb) {
		ret = -EBUSY;
		goto release_regions;
	}
	a->dtb_resource = dtb;

	a->main_ctx = devm_qcom_pas_context_alloc(dev, A14_PAS_FULL,
						   a->board->main_phys, a->board->main_size);
	if (IS_ERR(a->main_ctx)) {
		ret = PTR_ERR(a->main_ctx);
		goto release_regions;
	}
	a->dtb_ctx = devm_qcom_pas_context_alloc(dev, A14_PAS_FULL_DTB,
						  a->board->dtb_phys, a->board->dtb_size);
	if (IS_ERR(a->dtb_ctx)) {
		ret = PTR_ERR(a->dtb_ctx);
		goto release_regions;
	}

	if (strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi")) {
		ret = -ENODEV;
		goto release_regions;
	}

	a->prepare_stage = "icc-graph";
	ret = a14_discover_icc_topology(a);
	if (ret)
		goto release_regions;

	a->prepare_stage = "watchdog-irq";
	ret = platform_get_irq(a->pdev, 0);
	if (ret < 0)
		goto release_regions;
	a->watchdog_irq = ret;
	ret = request_threaded_irq(a->watchdog_irq, NULL,
				   a14_watchdog_interrupt, IRQF_ONESHOT,
				   "a14-q6v5-watchdog", a);
	if (ret)
		goto release_regions;
	a->watchdog_registered = true;

	a->prepare_stage = "q6v5-smp2p-irq";
	a->smp2p_irq = qcom_ipcc_get_irq(a->ipcc_dev,
					 IPCC_CLIENT_LPASS,
					 IPCC_MPROC_SIGNAL_SMP2P);
	if (a->smp2p_irq < 0) {
		ret = a->smp2p_irq;
		goto release_watchdog;
	}
	if (a->watchdog_irq == a->smp2p_irq) {
		ret = -EINVAL;
		goto release_watchdog;
	}
	ret = request_threaded_irq(a->smp2p_irq, NULL,
				   a14_smp2p_interrupt, IRQF_ONESHOT,
				   "a14-q6v5-smp2p", a);
	if (ret)
		goto release_watchdog;
	a->smp2p_registered = true;

	a->prepare_stage = "prepared";
	a->prepared = true;
	dev_info(dev, "full ADSP staged: OEM hashes, reserved memory, PAS, QMP, LPASS domains, XO, IRQ validated; no firmware restart\n");
	return 0;

release_watchdog:
	free_irq(a->watchdog_irq, a);
	a->watchdog_registered = false;
release_regions:
	if (a->dtb_resource) {
		release_mem_region(a->board->dtb_phys, a->board->dtb_size);
		a->dtb_resource = NULL;
	}
	if (a->main_resource) {
		release_mem_region(a->board->main_phys, a->board->main_size);
		a->main_resource = NULL;
	}
release_fw:
	a14_put_icc_paths(a);
	a14_release_firmware(a);
	a->prepare_error = ret;
	return ret;
}

/*
 * Hold LCX/LMX host RPMh runtime votes and the 38.4 MHz XO clock.
 * AOSS acknowledges ADSP load-state after both domains and XO are held.
 * PAS and ICC requests have separate entry points.
 */
static int a14_power_release(struct a14_audio *a)
{
    struct device *domains[2] = { a->lcx_dev, a->lmx_dev };
    int ret, first = 0;
    int i;

    if (a->resources_pinned || a->entered)
        return -EBUSY;
    if (a->clock_enabled) {
        clk_disable_unprepare(a->xo);
        a->clock_enabled = false;
    }
    for (i = 1; i >= 0; --i) {
        if (!a->power_enabled[i])
            continue;
        ret = pm_runtime_put_sync(domains[i]);
        a->power_enabled[i] = false;
        if (ret < 0) {
            dev_err(&a->pdev->dev, "LPASS domain %d release failed: %d\
",
                    i, ret);
            if (!first)
                first = ret;
        }
    }
    return first;
}

static int a14_power_acquire(struct a14_audio *a)
{
    struct qcom_a14_lpass_pd_state before, after;
    struct device *domains[2] = { a->lcx_dev, a->lmx_dev };
    int i, ret;

    if (!a->prepared || a->entered || a->complete)
        return -EBUSY;
    if (!a->in || !a->out || a->slave_index < 0 ||
        !a->watchdog_registered || !a->smp2p_registered ||
        !a->lcx_dev || !a->lmx_dev || !a->xo)
        return -ENODEV;
    if (a->power_enabled[0] || a->power_enabled[1] ||
        a->clock_enabled)
        return -EALREADY;
    /* The host master entry must be established before resource votes. */
    if (!a->established || a14_validate_smem(a))
        return -EBUSY;
    if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
        return -EIO;
    for (i = 0; i < 2; ++i) {
        ret = qcom_a14_lpass_pd_snapshot(domains[i], &before);
        if (ret)
            goto rollback;
        if (!before.state_synced || before.enabled ||
            before.vote_errors || before.vote_requests) {
            ret = -EBUSY;
            goto rollback;
        }
        ret = pm_runtime_resume_and_get(domains[i]);
        if (ret)
            goto rollback;
        a->power_enabled[i] = true;
        ret = qcom_a14_lpass_pd_snapshot(domains[i], &after);
        if (ret)
            goto rollback;
        if (!after.enabled ||
            after.vote_requests != before.vote_requests + 1 ||
            after.vote_errors != before.vote_errors) {
            ret = -EIO;
            goto rollback;
        }
    }
    ret = clk_prepare_enable(a->xo);
    if (ret)
        goto rollback;
    a->clock_enabled = true;
    __module_get(THIS_MODULE);
    a->resources_pinned = true;
    a->qmp_attempted = true;
    ret = qmp_send(a->qmp,
                   "{class: image, res: load_state, name: adsp, val: on}");
    a->qmp_error = ret;
    if (ret)
        return ret;
    a->qmp_voted = true;
    return 0;

rollback:
    a14_power_release(a);
    return ret;
}

static ssize_t power_store(struct device *dev,
                          struct device_attribute *attr,
                          const char *buf, size_t count)
{
    struct a14_audio *a = dev_get_drvdata(dev);
    int ret;

    mutex_lock(&a->lock);
    if (sysfs_streq(buf, "enable"))
        ret = a14_power_acquire(a);
    else if (sysfs_streq(buf, "disable"))
        ret = a14_power_release(a);
    else
        ret = -EINVAL;
    mutex_unlock(&a->lock);
    return ret ? ret : count;
}
static DEVICE_ATTR_WO(power);


static int a14_vote_startup_icc(struct a14_audio *a)
{
	int ret;

	if (!a->prepared || a->entered || a->icc_attempted ||
	    !a->qmp_voted || !a->clock_enabled ||
	    !a->power_enabled[0] || !a->power_enabled[1] ||
	    !a->icc_mem || !a->icc_clk_cfg || !native_icc_active)
		return -EBUSY;
	if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
		return -EIO;
	a->icc_attempted = true;
	ret = qcom_icc_native_lpass_set_bw(a->icc_mem, 8000, 16000);
	a->icc_ebi_vote_error = ret;
	if (ret)
		goto failed;
	a->icc_memory_voted = true;
	ret = qcom_icc_native_lpass_set_bw(a->icc_clk_cfg, 8000, 16000);
	a->icc_clk_vote_error = ret;
	if (ret)
		goto failed;
	a->icc_config_voted = true;
	a->icc_committed = true;
	return 0;
failed:
	a->icc_faulted = true;
	a->icc_last_error = ret;
	return ret;
}

static ssize_t icc_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "apply"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_vote_startup_icc(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(icc);


static int a14_find_audio_service(struct a14_audio *a)
{
	struct rpmsg_channel_info chinfo = {
		.src = RPMSG_ADDR_ANY,
		.dst = RPMSG_ADDR_ANY,
	};
	struct device *rpmsg_dev = NULL, *edge, *apm_dev;
	char edge_name[128], apm_name[64];
	bool (*apm_ready)(void);
	bool bound, responding = false;

	WRITE_ONCE(a->rpmsg_audio_announced, false);
	WRITE_ONCE(a->rpmsg_audio_bound, false);
	WRITE_ONCE(a->apm_responsive, false);
	strscpy(chinfo.name, "adsp_apps", sizeof(chinfo.name));
	snprintf(edge_name, sizeof(edge_name), "%s:glink-edge",
		 dev_name(a->glink_dev));
	edge = device_find_child_by_name(a->glink_dev, edge_name);
	if (edge) {
		rpmsg_dev = rpmsg_find_device(edge, &chinfo);
		put_device(edge);
	}
	if (!rpmsg_dev)
		return -ENOTCONN;
	WRITE_ONCE(a->rpmsg_audio_announced, true);
	bound = READ_ONCE(rpmsg_dev->driver) != NULL;
	WRITE_ONCE(a->rpmsg_audio_bound, bound);
	if (!bound) {
		put_device(rpmsg_dev);
		return -EAGAIN;
	}
	snprintf(apm_name, sizeof(apm_name), "gprsvc:q6apm:%x:%x",
		 GPR_DOMAIN_ID_ADSP, GPR_APM_MODULE_IID);
	apm_dev = device_find_child_by_name(rpmsg_dev, apm_name);
	put_device(rpmsg_dev);
	if (!apm_dev)
		return -EAGAIN;

	/* Serialize the readiness request with APM driver removal. */
	device_lock(apm_dev);
	if (apm_dev->driver) {
		apm_ready = symbol_get(q6apm_is_adsp_ready);
		if (apm_ready) {
			responding = apm_ready();
			symbol_put(q6apm_is_adsp_ready);
		}
	}
	device_unlock(apm_dev);
	put_device(apm_dev);
	WRITE_ONCE(a->apm_responsive, responding);
	return responding ? 0 : -EAGAIN;
}



static int a14_wait_for_audio_service(struct a14_audio *a)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(A14_APM_VERIFY_MS);
	int ret;

	do {
		if (READ_ONCE(a->watchdog_event) ||
		    READ_ONCE(a->fatal_event))
			return -EIO;
		WRITE_ONCE(a->audio_check_count, a->audio_check_count + 1);
		ret = a14_find_audio_service(a);
		WRITE_ONCE(a->audio_verify_error, ret);
		if (!ret)
			return 0;
		if (ret != -EAGAIN && ret != -ENOTCONN)
			return ret;
		msleep(175);
	} while (time_before(jiffies, deadline));
	return -ETIMEDOUT;
}

static int a14_detach_glink(struct a14_audio *a)
{
	int ret;

	if (strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi"))
		return -EBUSY;

	ret = device_set_driver_override(a->glink_dev, "a14-adsp-v41-held");
	if (ret)
		return ret;
	device_release_driver(a->glink_dev);
	if (a->glink_dev->driver)
		return -EBUSY;
	a->glink_detached = true;
	return 0;
}

static int a14_attach_glink(struct a14_audio *a)
{
	int ret;

	if (!a->glink_detached)
		return -EINVAL;
	if (a->glink_dev->driver)
		return -EBUSY;
	ret = device_set_driver_override(a->glink_dev, "qcom-glink-smem-acpi");
	if (ret)
		return ret;
	ret = device_attach(a->glink_dev);
	if (ret != 1)
		return ret < 0 ? ret : -ENODEV;
	a->glink_detached = false;
	a->glink_rebound = true;
	ret = device_set_driver_override(a->glink_dev, "");
	if (ret)
		return ret;
	return 0;
}


static int a14_transport_reset_check(struct a14_audio *a)
{
	const __le32 *descs;
	size_t size;

	if (!a->glink_detached || READ_ONCE(a->glink_dev->driver))
		return -EBUSY;
	descs = qcom_smem_get(A14_REMOTE_PID, 478, &size);
	if (IS_ERR(descs))
		return PTR_ERR(descs);
	if (size != 32)
		return -EINVAL;
	if (le32_to_cpu(READ_ONCE(descs[1])) ||
	    le32_to_cpu(READ_ONCE(descs[2])))
		return -EIO;
	a->transport_reset_verified = true;
	return 0;
}

static int a14_enter(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;
	struct a14_smp2p_snapshot in;
	bool pending = false;
	int ret;

	if (!a->prepared || a->entered || a->complete ||
	    !a->resources_pinned || !a->qmp_voted || a->qmp_error ||
	    !a->icc_committed || a->icc_faulted)
		return -EBUSY;
	if (!a->main_fw || !a->dtb_fw || !a->main_resource ||
	    !a->dtb_resource || !a->established ||
	    !a->watchdog_registered || !a->smp2p_registered)
		return -ENODEV;
	if (!qcom_pas_is_available() || !a14_no_system_ram(a))
		return -ENODEV;
	ret = a14_validate_smem(a);
	if (ret)
		return ret;
	a14_sample_q6v5(a);
	if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
		return -EIO;
	if (!a14_smp2p_read(a->in, 2, 0, "slave-kernel", sizeof("slave-kernel") - 1, &in) ||
	    !(in.value & A14_Q6_READY))
		return -EAGAIN;
	ret = a14_find_audio_service(a);
	if (a->rpmsg_audio_announced)
		return -EALREADY;
	if (ret != -ENOTCONN)
		return ret ?: -EALREADY;
	synchronize_irq(a->watchdog_irq);
	ret = irq_get_irqchip_state(a->watchdog_irq, IRQCHIP_STATE_PENDING,
				    &pending);
	if (ret || pending)
		return ret ?: -EBUSY;

	WRITE_ONCE(a->entered, true);
	a->failed_step = 1;
	ret = a14_detach_glink(a);
	if (ret)
		goto failed;
	ret = a14_transport_reset_check(a);
	if (ret)
		goto failed;

	a->failed_step = 2;
	ret = qcom_pas_shutdown(A14_PAS_LIGHT);
	if (ret)
		goto failed;
	a->failed_step = 3;
	ret = qcom_pas_shutdown(A14_PAS_LIGHT_DTB);
	if (ret)
		goto failed;
	a14_sample_q6v5(a);

	a->failed_step = 4;
	ret = qcom_mdt_pas_load(a->dtb_ctx, a->dtb_fw, a->board->dtb_fw,
				&a->dtb_reloc);
	if (ret)
		goto failed;
	if (a->dtb_reloc != a->board->dtb_phys) {
		ret = -EINVAL;
		goto failed;
	}
	a->failed_step = 5;
	ret = qcom_pas_prepare_and_auth_reset(a->dtb_ctx);
	if (ret)
		goto failed;
	a->failed_step = 6;
	ret = qcom_mdt_pas_load(a->main_ctx, a->main_fw, a->board->main_fw,
				&a->main_reloc);
	if (ret)
		goto failed;
	if (a->main_reloc != a->board->main_phys) {
		ret = -EINVAL;
		goto failed;
	}

	synchronize_irq(a->smp2p_irq);
	a14_sample_q6v5(a);
	reinit_completion(&a->ready);
	if (READ_ONCE(a->watchdog_event) || READ_ONCE(a->fatal_event)) {
		ret = -EIO;
		goto failed;
	}
	WRITE_ONCE(a->ready_confirmed, false);
	WRITE_ONCE(a->main_pas_requested, true);
	WRITE_ONCE(a->ready_armed, true);
	a->failed_step = 7;
	ret = qcom_pas_prepare_and_auth_reset(a->main_ctx);
	if (ret)
		goto failed;
	a->failed_step = 8;
	wait_for_completion_timeout(&a->ready,
				    msecs_to_jiffies(A14_READY_DIAG_MS));
	a14_sample_q6v5(a);
	WRITE_ONCE(a->ready_armed, false);
	a->ready_edge_observed = READ_ONCE(a->ready_confirmed);
	if (READ_ONCE(a->watchdog_event) || READ_ONCE(a->fatal_event)) {
		ret = -EIO;
		goto failed;
	}

	a->failed_step = 9;
	ret = a14_attach_glink(a);
	if (ret)
		goto failed;
	a->glink_rebound = true;
	a->failed_step = 10;
	ret = a14_wait_for_audio_service(a);
	if (ret)
		goto failed;
	if (READ_ONCE(a->watchdog_event) || READ_ONCE(a->fatal_event)) {
		ret = -EIO;
		goto failed;
	}
	qcom_pas_metadata_release(a->main_ctx);
	qcom_pas_metadata_release(a->dtb_ctx);
	a->metadata_released = true;
	a->failed_step = 0;
	a->complete = true;
	dev_info(dev, "full ADSP authenticated; remote audio channel and APM response verified\n");
	return 0;
failed:
	WRITE_ONCE(a->ready_armed, false);
	a->first_error = ret;
	dev_err(dev, "ADSP handoff failed: step=%d errno=%d; restart attempt retained\n",
		a->failed_step, ret);
	return ret;
}

static ssize_t enter_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "start-full-adsp"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_enter(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(enter);


static int a14_release_proxy(struct a14_audio *a)
{
	struct device *domains[2] = { a->lcx_dev, a->lmx_dev };
	struct a14_smp2p_snapshot in, out;
	struct qcom_a14_lpass_pd_state before[2], after;
	int ret = -EBUSY, i, err;
	bool xo_released = false;

	if (a->proxy_released)
		return 0;
	if (a->proxy_release_attempted || !a->complete || !a->entered ||
	    !a->metadata_released || !a->apm_responsive ||
	    !a->rpmsg_audio_bound || !a->glink_rebound ||
	    !a->resources_pinned || !a->qmp_voted || !a->icc_committed ||
	    a->icc_faulted || a->first_error)
		return -EBUSY;

	ret = a14_find_audio_service(a);
	a->proxy_apm_pre_ack_checked = true;
	a->proxy_apm_pre_ack_error = ret;
	if (ret)
		return ret;
	WRITE_ONCE(a->ssr_ack_allowed, true);
	{
		unsigned long deadline = jiffies + msecs_to_jiffies(A14_READY_DIAG_MS);

		do {
			a14_sample_q6v5(a);
			if (READ_ONCE(a->proxy_gate.handover_seen) ||
			    READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
				break;
			msleep(20);
		} while (time_before(jiffies, deadline));
	}
	WRITE_ONCE(a->ssr_ack_allowed, false);
	if (!READ_ONCE(a->proxy_gate.handover_seen) ||
	    READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event))
		return -EBUSY;

	ret = a14_find_audio_service(a);
	a->proxy_apm_post_ack_checked = true;
	a->proxy_apm_post_ack_error = ret;
	if (ret)
		return ret;

	ret = -EBUSY;

	a14_sample_q6v5(a);
	mutex_lock(&a->smp2p_lock);
	if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event) ||
	    !a->smp2p_sample_valid || !a->clock_enabled ||
	    !a->power_enabled[0] || !a->power_enabled[1] ||
	    !a14_smp2p_read(a->in, 2, 0, "slave-kernel", 12, &in) ||
	    !a14_smp2p_read(a->out, 0, 2, "master-kernel", 13, &out) ||
	    in.index != a->slave_index || out.count != 1 || out.index != 0 ||
	    !a14_proxy_authorized(&a->proxy_gate, &in, &out))
		goto done;
	for (i = 0; i < 2; ++i) {
		ret = qcom_a14_lpass_pd_snapshot(domains[i], &before[i]);
		if (ret)
			goto done;
		if (!before[i].enabled || !before[i].state_synced ||
		    atomic_read(&domains[i]->power.usage_count) != 1) {
			ret = -EBUSY;
			goto done;
		}
	}

	a->proxy_release_attempted = true;
	clk_disable_unprepare(a->xo);
	a->clock_enabled = false;
	xo_released = true;
	for (i = 1; i >= 0; --i) {
		ret = pm_runtime_put_sync(domains[i]);
		a->power_enabled[i] = false;
		if (ret < 0)
			goto restore;
		ret = qcom_a14_lpass_pd_snapshot(domains[i], &after);
		if (ret)
			goto restore;
		if (after.vote_errors != before[i].vote_errors ||
		    atomic_read(&domains[i]->power.usage_count) != 0 ||
		    after.enabled || after.active_corner) {
			ret = -EIO;
			goto restore;
		}
		if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event)) {
			ret = -EIO;
			goto restore;
		}
	}
	mutex_unlock(&a->smp2p_lock);
	ret = a14_find_audio_service(a);
	mutex_lock(&a->smp2p_lock);
	a->proxy_apm_post_release_checked = true;
	a->proxy_apm_post_release_error = ret;
	if (ret)
		goto restore;
	a14_sample_q6v5_state(a);
	if (READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event) ||
	    !a->smp2p_sample_valid ||
	    !a14_smp2p_read(a->in, 2, 0, "slave-kernel", 12, &in) ||
	    !a14_smp2p_read(a->out, 0, 2, "master-kernel", 13, &out) ||
	    in.index != a->slave_index || out.count != 1 || out.index != 0 ||
	    !a14_proxy_authorized(&a->proxy_gate, &in, &out)) {
		ret = -EIO;
		goto restore;
	}
	a->proxy_released = true;
	dev_info(&a->pdev->dev, "ADSP handover released LCX/LMX/XO proxy references\n");
	ret = 0;
	goto done;

restore:
	a->proxy_release_error = ret;
	for (i = 0; i < 2; ++i) {
		if (a->power_enabled[i])
			continue;
		err = pm_runtime_resume_and_get(domains[i]);
		if (err < 0) {
			a->proxy_recovery_error = err;
			continue;
		}
		a->power_enabled[i] = true;
	}
	if (xo_released) {
		err = clk_prepare_enable(a->xo);
		if (err)
			a->proxy_recovery_error = err;
		else
			a->clock_enabled = true;
	}
	if (!a->proxy_recovery_error) {
		mutex_unlock(&a->smp2p_lock);
		err = a14_find_audio_service(a);
		mutex_lock(&a->smp2p_lock);
		if (err)
			a->proxy_recovery_error = err;
	}
	dev_err(&a->pdev->dev, "ADSP proxy release failed %d; recovery %d\n",
		ret, a->proxy_recovery_error);
done:
	mutex_unlock(&a->smp2p_lock);
	return ret;
}

static ssize_t proxy_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "release"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_release_proxy(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(proxy);

static bool a14_icc_handover_valid(struct a14_audio *a)
{
	struct a14_smp2p_snapshot in, out;
	bool ok;

	a14_sample_q6v5(a);
	mutex_lock(&a->smp2p_lock);
	ok = !READ_ONCE(a->fatal_event) && !READ_ONCE(a->watchdog_event) &&
	     a->smp2p_sample_valid &&
	     a14_smp2p_read(a->in, 2, 0, "slave-kernel", 12, &in) &&
	     a14_smp2p_read(a->out, 0, 2, "master-kernel", 13, &out) &&
	     in.index == a->slave_index && out.count == 1 && out.index == 0 &&
	     a14_proxy_authorized(&a->proxy_gate, &in, &out);
	mutex_unlock(&a->smp2p_lock);
	return ok;
}

static int a14_release_memory_vote(struct a14_audio *a)
{
	int ret, err;

	if (a->icc_mem_released)
		return 0;
	if (a->icc_mem_release_attempted || !a->complete || !a->proxy_released ||
	    !a->icc_memory_voted || !a->icc_config_voted ||
	    !a->icc_committed || a->icc_faulted || !a->qmp_voted ||
	    !a->resources_pinned || !native_icc_active || !a->icc_mem ||
	    !a14_icc_handover_valid(a))
		return -EBUSY;

	ret = a14_find_audio_service(a);
	if (ret)
		return ret;
	if (!a14_icc_handover_valid(a))
		return -EBUSY;

	a->icc_mem_release_attempted = true;
	ret = qcom_icc_native_lpass_set_bw(a->icc_mem, 0, 0);
	if (ret) {
		a->icc_faulted = true;
		a->icc_mem_release_error = ret;
		return ret;
	}
	a->icc_memory_voted = false;
	ret = a14_find_audio_service(a);
	if (!ret && !a14_icc_handover_valid(a))
		ret = -EIO;
	if (!ret) {
		a->icc_mem_released = true;
		dev_info(&a->pdev->dev, "ADSP handover released startup memory bandwidth request\n");
		return 0;
	}

	a->icc_mem_release_error = ret;
	err = qcom_icc_native_lpass_set_bw(a->icc_mem, 8000, 16000);
	if (err) {
		a->icc_faulted = true;
		a->icc_mem_recovery_error = err;
		return ret;
	}
	a->icc_memory_voted = true;
	a->icc_mem_recovery_error = a14_find_audio_service(a);
	return ret;
}

static ssize_t memory_vote_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "release"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_release_memory_vote(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(memory_vote);

static ssize_t status_show(struct device *dev,
			   struct device_attribute *attr, char *buf)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	struct a14_smp2p_header h;
	struct a14_smp2p_snapshot in, out;
	bool in_valid, out_valid;
	int n = 0;

	mutex_lock(&a->lock);
	in_valid = a14_smp2p_read(a->in, 2, 0, "slave-kernel", sizeof("slave-kernel") - 1, &in);
	out_valid = a14_smp2p_read(a->out, 0, 2, "master-kernel", sizeof("master-kernel") - 1, &out);
	n += sysfs_emit_at(buf, n, "format=a14-full-adsp-v53\n");
	n += sysfs_emit_at(buf, n, "startup_attempted=%u startup_stage=%s startup_error=%d\n",
			   a->startup_attempted, a->startup_stage ?: "not-started",
			   a->startup_error);
	n += sysfs_emit_at(buf, n, "master_registered=%u\n", a->established);
	n += sysfs_emit_at(buf, n, "lcx_host_vote=%u lmx_host_vote=%u xo_host_clock=%u\n",
                       a->power_enabled[0], a->power_enabled[1],
                       a->clock_enabled);
	n += sysfs_emit_at(buf, n, "prepared=%u prepare_attempted=%u entered=%u complete=%u\n",
			   a->prepared, a->prepare_attempted, a->entered, a->complete);
	n += sysfs_emit_at(buf, n, "prepare_stage=%s prepare_error=%d\n",
			   a->prepare_stage ?: "not-started", a->prepare_error);
	n += sysfs_emit_at(buf, n, "watchdog_irq=%d smp2p_irq=%d initial_state=0x%x\n",
			   a->watchdog_irq, a->smp2p_irq, a->initial_slave);
	n += sysfs_emit_at(buf, n, "state_current=0x%x events=%u ready_rises=%u ready_falls=%u ready_low=%u ready_confirmed=%u fatal=%u watchdog=%u handover=%u stop_ack=%u\n",
			   in_valid ? in.value : 0,
			   a->event_count, a->ready_rise_count, a->ready_fall_count,
			   a->saw_ready_low, a->ready_confirmed, a->fatal_count, a->watchdog_event,
			   a->handover_count, a->stop_ack_count);
	n += sysfs_emit_at(buf, n,
			   "remote_audio_channel=%u remote_audio_bound=%u apm_responding=%u ready_edge=%u glink_rebound=%u audio_verify_error=%d audio_checks=%u\n",
			   a->rpmsg_audio_announced, a->rpmsg_audio_bound,
			   a->apm_responsive, a->ready_edge_observed,
			   a->glink_rebound, a->audio_verify_error, a->audio_check_count);
	n += sysfs_emit_at(buf, n,
			   "icc_lpass_ebi=%u icc_lpass_clk_ctl=%u oem_votes_equivalent=%u native_icc_active=%u\n",
			   a->icc_memory_found, a->icc_config_found,
			   a->icc_votes_equivalent, native_icc_active);
	n += sysfs_emit_at(buf, n,
			   "icc_memory_voted=%u icc_config_voted=%u icc_last_error=%d icc_ebi_error=%d icc_clk_error=%d\n",
			   a->icc_memory_voted, a->icc_config_voted,
			   a->icc_last_error, a->icc_ebi_lookup_error,
			   a->icc_clk_lookup_error);
	n += sysfs_emit_at(buf, n, "failed_step=%d first_error=%d glink_detached=%u\n",
			   a->failed_step, a->first_error, a->glink_detached);
	n += sysfs_emit_at(buf, n,
		"resources_pinned=%u qmp_attempted=%u qmp_acknowledged=%u qmp_error=%d\n",
		a->resources_pinned, a->qmp_attempted, a->qmp_voted, a->qmp_error);
	n += sysfs_emit_at(buf, n,
		"icc_attempted=%u icc_committed=%u icc_faulted=%u icc_ebi_vote_error=%d icc_clk_vote_error=%d transport_reset_verified=%u\n",
		a->icc_attempted, a->icc_committed, a->icc_faulted,
		a->icc_ebi_vote_error, a->icc_clk_vote_error,
		a->transport_reset_verified);
	n += sysfs_emit_at(buf, n,
		"smp2p_in_valid=%u smp2p_out_valid=%u invalid_samples=%u rebinds=%u\n",
		in_valid, out_valid, READ_ONCE(a->smp2p_invalid_samples),
		READ_ONCE(a->smp2p_rebinds));
	if (in_valid)
		n += sysfs_emit_at(buf, n,
			"smp2p_in_version=%u in_features=%#x in_flags=%#x slave_index=%d\n",
			in.version, in.features, in.flags, in.index);
	if (out_valid)
		n += sysfs_emit_at(buf, n,
			"smp2p_out_version=%u out_features=%#x out_flags=%#x master_index=%d\n",
			out.version, out.features, out.flags, out.index);
	n += sysfs_emit_at(buf, n, "ssr_ack_count=%u ssr_ack_kick_error=%d\n",
		READ_ONCE(a->ssr_ack_count), READ_ONCE(a->ssr_ack_kick_error));
	n += sysfs_emit_at(buf, n,
		"proxy_ack_valid=%u proxy_ready_seen=%u proxy_handover_seen=%u proxy_release_attempted=%u proxy_released=%u proxy_release_error=%d proxy_recovery_error=%d\n",
		READ_ONCE(a->proxy_gate.ack_valid), READ_ONCE(a->proxy_gate.ready_seen),
		READ_ONCE(a->proxy_gate.handover_seen), a->proxy_release_attempted,
		a->proxy_released, a->proxy_release_error, a->proxy_recovery_error);
	n += sysfs_emit_at(buf, n,
		"proxy_apm_pre_ack_checked=%u proxy_apm_pre_ack_error=%d proxy_apm_post_ack_checked=%u proxy_apm_post_ack_error=%d proxy_apm_post_release_checked=%u proxy_apm_post_release_error=%d\n",
		a->proxy_apm_pre_ack_checked, a->proxy_apm_pre_ack_error,
		a->proxy_apm_post_ack_checked, a->proxy_apm_post_ack_error,
		a->proxy_apm_post_release_checked, a->proxy_apm_post_release_error);
	n += sysfs_emit_at(buf, n,
		"icc_mem_release_attempted=%u icc_mem_released=%u icc_mem_release_error=%d icc_mem_recovery_error=%d\n",
		a->icc_mem_release_attempted, a->icc_mem_released,
		a->icc_mem_release_error, a->icc_mem_recovery_error);
	if (in_valid && out_valid)
		n += sysfs_emit_at(buf, n, "smp2p_restart_pending=%u\n",
			a14_smp2p_restart_pending(&in, &out));
	n += sysfs_emit_at(buf, n, "pas_available=%u lite=%u lite_dtb=%u full=%u full_dtb=%u\n",
			   qcom_pas_is_available(),
			   qcom_pas_supported(A14_PAS_LIGHT),
			   qcom_pas_supported(A14_PAS_LIGHT_DTB),
			   qcom_pas_supported(A14_PAS_FULL),
			   qcom_pas_supported(A14_PAS_FULL_DTB));
	n += sysfs_emit_at(buf, n, "system_ram_disjoint=%u\n",
			   a14_no_system_ram(a));
	if (a->in) {
		memcpy(&h, &a->in->header, sizeof(h));
		n += sysfs_emit_at(buf, n, "in_smp2p_entries=%u\n", h.valid_entries);
	}
	if (a->out) {
		memcpy(&h, &a->out->header, sizeof(h));
		n += sysfs_emit_at(buf, n, "out_smp2p_entries=%u\n", h.valid_entries);
	}
	if (a->prepared) {
		n += sysfs_emit_at(buf, n, "wdog_irq=%d firmware_dtb_bytes=%zu firmware_main_bytes=%zu\n",
				   a->watchdog_irq, a->dtb_fw->size, a->main_fw->size);
		n += sysfs_emit_at(buf, n, "glink_driver=%s\n",
				   dev_driver_string(a->glink_dev));
	}
	mutex_unlock(&a->lock);
	return n;
}
static DEVICE_ATTR_RO(status);

static ssize_t prepare_store(struct device *dev,
			     struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "prepare"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_prepare(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(prepare);

static int a14_handshake(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;
	int ret;

    if (!a->prepared || a->entered || a->complete ||
        !a->in || !a->out || a->slave_index < 0 ||
        !a->watchdog_registered || !a->smp2p_registered) {
        ret = -EBUSY;
        return ret;
    }
    if (a->established) {
        ret = -EALREADY;
        return ret;
    }
    if (strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi")) {
        ret = -ENOTCONN;
        return ret;
    }
    ret = a14_validate_smem(a);
    if (ret)
        return ret;

    ret = a14_register_master(a);
    if (!ret) {
        a14_sample_q6v5(a);
        dev_info(dev, "SMP2P master registered; ADSP firmware remains owned by the existing runtime\n");
    }
	return ret;
}

static ssize_t handshake_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "register"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = a14_handshake(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(handshake);

/* Consolidated r72 sequence. The lock is held across all transitions.
 * A partially attempted startup is retained, never silently retried.
 */
static int x1e_adsp_start(struct a14_audio *a)
{
	int ret;

	if (a->startup_attempted || a->prepare_attempted || a->entered ||
	    a->complete)
		return -EBUSY;
	if (!native_icc_active || !qcom_icc_native_lpass_scoped())
		return -EPERM;
	if (!device_is_bound(a->ipcc_dev) ||
	    strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi"))
		return -EPROBE_DEFER;

	/* A missing route is not a firmware handoff failure. */
	ret = a14_discover_icc_topology(a);
	a14_put_icc_paths(a);
	if (ret)
		return ret;

	a->startup_attempted = true;
	a->startup_stage = "prepare";
	ret = a14_prepare(a);
	if (ret)
		goto failed;
	a->startup_stage = "handshake";
	if (!a->established) {
		ret = a14_handshake(a);
		if (ret)
			goto failed;
	}
	a->startup_stage = "power";
	ret = a14_power_acquire(a);
	if (ret)
		goto failed;
	a->startup_stage = "icc";
	ret = a14_vote_startup_icc(a);
	if (ret)
		goto failed;

	a->startup_stage = "guard";
	if (!a->prepared || a->prepare_error || !a->established ||
	    a->entered || a->complete || !a->power_enabled[0] ||
	    !a->power_enabled[1] || !a->clock_enabled || !a->qmp_voted ||
	    a->qmp_error || !a->resources_pinned || !a->icc_committed ||
	    a->icc_faulted || a->icc_ebi_vote_error || a->icc_clk_vote_error ||
	    READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event) ||
	    a->glink_detached ||
	    strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi")) {
		ret = -EIO;
		goto failed;
	}

	a->startup_stage = "enter";
	ret = a14_enter(a);
	if (ret)
		goto failed;
	if (!a->entered || !a->complete || a->first_error ||
	    !a->transport_reset_verified || !a->glink_rebound ||
	    !a->rpmsg_audio_announced || !a->rpmsg_audio_bound ||
	    !a->apm_responsive) {
		ret = -EIO;
		goto failed;
	}
	a->startup_stage = "verified";
	return 0;
failed:
	a->startup_error = ret;
	dev_err(&a->pdev->dev, "ADSP startup stopped at %s: %d\n",
		a->startup_stage, ret);
	return ret;
}

static ssize_t start_store(struct device *dev,
			   struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct a14_audio *a = dev_get_drvdata(dev);
	int ret;

	if (!sysfs_streq(buf, "start-full-adsp"))
		return -EINVAL;
	mutex_lock(&a->lock);
	ret = x1e_adsp_start(a);
	mutex_unlock(&a->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(start);


#include "x1e-acpi-adsp-lifecycle.inc"

static ssize_t lifecycle_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct a14_audio *a = dev_get_drvdata(dev);

	return sysfs_emit(buf, "automatic=%u stage=%s phase=%u error=%d\n",
		autostart, READ_ONCE(a->boot_stage) ?: "manual",
		READ_ONCE(a->boot_phase), READ_ONCE(a->boot_error));
}
static DEVICE_ATTR_RO(lifecycle);

static umode_t a14_attr_visible(struct kobject *kobj, struct attribute *attr, int n)
{
	if (autostart && attr != &dev_attr_status.attr &&
	    attr != &dev_attr_lifecycle.attr)
		return 0;
	return attr->mode;
}

static struct attribute *a14_attributes[] = {
	&dev_attr_status.attr,
	&dev_attr_lifecycle.attr,
	&dev_attr_start.attr,
	&dev_attr_prepare.attr,
	&dev_attr_handshake.attr,
	&dev_attr_power.attr,
	&dev_attr_icc.attr,
	&dev_attr_enter.attr,
	&dev_attr_proxy.attr,
	&dev_attr_memory_vote.attr,
	NULL,
};

static const struct attribute_group a14_group = {
	.name = "a14-full-adsp",
	.attrs = a14_attributes,
	.is_visible = a14_attr_visible,
};

static int a14_adsp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a14_audio *a;
	const struct x1e_adsp_board_data *board;
	int ret;

	board = x1e_adsp_get_board_data();
	if (!board || acpi_disabled || !qcom_a14_acpi_ipc_enabled() ||
	    dev->of_node || !ACPI_COMPANION(dev) ||
	    strcmp(acpi_device_hid(ACPI_COMPANION(dev)), "QCOM0C1B"))
		return -ENODEV;

	a = devm_kzalloc(dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	a->pdev = pdev;
	a->board = board;
	a->watchdog_irq = -1;
	a->smp2p_irq = -1;
	a->slave_index = -1;
	mutex_init(&a->lock);
	mutex_init(&a->smp2p_lock);
	spin_lock_init(&a->q6_lock);
	init_completion(&a->ready);

	ret = a14_acpi_platform(&a->ipcc_dev, "QCOM06C2");
	if (ret)
		return ret;
	ret = a14_acpi_platform(&a->glink_dev, "QCOM0C84");
	if (ret) {
		put_device(a->ipcc_dev);
		return ret;
	}
	if (strcmp(dev_driver_string(a->glink_dev),
		   "qcom-glink-smem-acpi")) {
		ret = -EPROBE_DEFER;
		goto put_platforms;
	}
	dev_set_drvdata(dev, a);
	ret = sysfs_create_group(&dev->kobj, &a14_group);
	if (ret)
		goto put_platforms;

	INIT_DELAYED_WORK(&a->boot_work, a14_boot_worker);
	if (autostart) {
		WRITE_ONCE(a->boot_stage, "suppliers");
		a->boot_deadline = jiffies + msecs_to_jiffies(180000);
		queue_delayed_work(system_freezable_wq, &a->boot_work, msecs_to_jiffies(1000));
	} else {
		dev_info(dev, "full ADSP guarded driver available; manual mode\n");
	}
	return 0;

put_platforms:
	put_device(a->glink_dev);
	put_device(a->ipcc_dev);
	return ret;
}

static void a14_adsp_remove(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a14_audio *a = dev_get_drvdata(dev);

	if (!a)
		return;
    sysfs_remove_group(&dev->kobj, &a14_group);
    WRITE_ONCE(a->auto_stopping, true);
    cancel_delayed_work_sync(&a->boot_work);

    mutex_lock(&a->lock);
    a14_power_release(a);
	/*
	 * After PAS entry, try_module_get() prevents normal module removal.
	 * This path is for an unentered device during clean test teardown.
	 */
	if (a->smp2p_registered)
		free_irq(a->smp2p_irq, a);
	if (a->watchdog_registered)
		free_irq(a->watchdog_irq, a);
	if (a->dtb_resource)
		release_mem_region(a->board->dtb_phys, a->board->dtb_size);
	if (a->main_resource)
		release_mem_region(a->board->main_phys, a->board->main_size);
	if (!a->metadata_released) {
		if (a->main_ctx && !IS_ERR(a->main_ctx))
			qcom_pas_metadata_release(a->main_ctx);
		if (a->dtb_ctx && !IS_ERR(a->dtb_ctx))
			qcom_pas_metadata_release(a->dtb_ctx);
	}
	a14_put_icc_paths(a);
	a14_release_firmware(a);

	if (a->aoss_dev)
		put_device(a->aoss_dev);
	put_device(a->glink_dev);
	put_device(a->ipcc_dev);
	mutex_unlock(&a->lock);
}

static const struct acpi_device_id a14_adsp_acpi_match[] = {
	{ "QCOM0C1B", 0 },
	{ },
};
MODULE_DEVICE_TABLE(acpi, a14_adsp_acpi_match);

static struct platform_driver a14_adsp_driver = {
	.probe = a14_adsp_probe,
	.remove = a14_adsp_remove,
	.driver = {
		.name = "a14-v53-full-adsp",
		.acpi_match_table = a14_adsp_acpi_match,
		.suppress_bind_attrs = true,
	},
};

module_platform_driver(a14_adsp_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Qualcomm X1E native ACPI full ADSP lifecycle with remote GPR/APM verification");
MODULE_AUTHOR("A14 Native ACPI");
