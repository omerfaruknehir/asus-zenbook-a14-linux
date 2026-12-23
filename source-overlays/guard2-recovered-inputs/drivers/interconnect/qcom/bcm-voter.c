// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2020-2021, The Linux Foundation. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/interconnect-provider.h>
#include <linux/list_sort.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/slab.h>

#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

#include "bcm-voter.h"
#include "a14-ddr-scope.h"
#include "icc-common.h"
#include "icc-rpmh.h"

static LIST_HEAD(bcm_voters);
static DEFINE_MUTEX(bcm_voter_lock);

/**
 * struct bcm_voter - Bus Clock Manager voter
 * @dev: reference to the device that communicates with the BCM
 * @np: reference to the device node to match bcm voters
 * @lock: mutex to protect commit and wake/sleep lists in the voter
 * @commit_list: list containing bcms to be committed to hardware
 * @ws_list: list containing bcms that have different wake/sleep votes
 * @voter_node: list of bcm voters
 * @tcs_wait: mask for which buckets require TCS completion
 * @native_vote_fault: checked native vote failed; never resubmit uncertain state
 */
struct bcm_voter {
	struct device *dev;
	struct device_node *np;
	struct mutex lock;
	struct list_head commit_list;
	struct list_head ws_list;
	struct list_head voter_node;
	u32 tcs_wait;
	/* A failed/ambiguous native checked vote must never be resent. */
	bool native_vote_fault;
	struct qcom_icc_bcm *acv_checked;
	u32 acv_data;
	u32 acv_sleep;
	u32 acv_wake;
	int acv_epoch;
};

/* Native board contracts have machine lifetime. Store floors outside the
 * shared BCM descriptors so existing providers keep their ABI and layout.
 */
struct bcm_native_floor {
	struct list_head list;
	struct qcom_icc_bcm *bcm;
	struct device *voter;
	u64 x;
	u64 y;
	u64 sleep_x, sleep_y, wake_x, wake_y;
	int sleep_status, wake_status;
};
static LIST_HEAD(bcm_native_floors);
static atomic_t acv_epoch = ATOMIC_INIT(0);

void qcom_icc_a14_acv_invalidate(void)
{
	atomic_inc(&acv_epoch);
}

/* The two native ACV endpoints share an address, not an enable mask. */
static void a14_acv_aggregate(struct qcom_icc_bcm *bcm)
{
	unsigned int i, bucket;

	for (bucket = 0; bucket < QCOM_ICC_NUM_BUCKETS; bucket++) {
		u64 bits = 0;

		for (i = 0; i < bcm->num_nodes; i++) {
			struct qcom_icc_node *node = bcm->nodes[i];

			if (node->sum_avg[bucket] || node->max_peak[bucket])
				bits |= !strcmp(node->name, "ebi") ? BIT(3) : BIT(1);
		}
		bcm->vote_x[bucket] = 0;
		bcm->vote_y[bucket] = bits;
	}
}

static bool a14_acv_reusable(struct bcm_voter *voter, struct qcom_icc_bcm *bcm,
			     const struct tcs_cmd *cmd, int epoch)
{
	return bcm && voter->acv_checked == bcm && voter->acv_epoch == epoch &&
	       cmd->addr == 0x50068 && cmd->data == voter->acv_data &&
	       !voter->native_vote_fault;
}

static bool __maybe_unused bcm_native_floor_resource(struct qcom_icc_bcm *bcm)
{
	return (!strcmp(bcm->name, "MC0") && bcm->addr == 0x50000) ||
	       (!strcmp(bcm->name, "SH0") && bcm->addr == 0x50004) ||
	       (!strcmp(bcm->name, "PC0") && bcm->addr == 0x5000c) ||
	       (!strcmp(bcm->name, "MM0") && bcm->addr == 0x50024) ||
	       (!strcmp(bcm->name, "ACV") && bcm->addr == 0x50068);
}

static int __maybe_unused bcm_native_floor_decode(u32 data, u64 *x, u64 *y)
{
	u32 mask = BCM_TCS_CMD_VOTE_X_MASK | BCM_TCS_CMD_VOTE_Y_MASK;

	if (data & ~(mask | BCM_TCS_CMD_VALID_MASK | BCM_TCS_CMD_COMMIT_MASK))
		return -EINVAL;
	if (!!(data & mask) != !!(data & BCM_TCS_CMD_VALID_MASK))
		return -EINVAL;
	*x = FIELD_GET(BCM_TCS_CMD_VOTE_X_MASK, data);
	*y = FIELD_GET(BCM_TCS_CMD_VOTE_Y_MASK, data);
	return 0;
}

static int bcm_native_record_floor(struct bcm_voter *voter,
				   struct qcom_icc_bcm *bcm, u64 x, u64 y)
{
	struct bcm_native_floor *floor;

	guard(mutex)
		(&bcm_voter_lock);
	list_for_each_entry(floor, &bcm_native_floors, list)
		if (floor->bcm == bcm && floor->voter == voter->dev)
			return 0;
	floor = kzalloc_obj(*floor);
	if (!floor)
		return -ENOMEM;
	floor->bcm = bcm;
	floor->voter = voter->dev;
	floor->x = x;
	floor->y = y;
	floor->sleep_status = floor->wake_status = -ENODATA;
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
	if (qcom_icc_a14_usb_handoff_board() && bcm_native_floor_resource(bcm)) {
		u32 data = 0;

		floor->sleep_status = rpmh_native_inherited_state(voter->dev,
			bcm->addr, RPMH_SLEEP_STATE, &data);
		if (!floor->sleep_status)
			floor->sleep_status = bcm_native_floor_decode(data,
				&floor->sleep_x, &floor->sleep_y);
		data = 0;
		floor->wake_status = rpmh_native_inherited_state(voter->dev,
			bcm->addr, RPMH_WAKE_ONLY_STATE, &data);
		if (!floor->wake_status)
			floor->wake_status = bcm_native_floor_decode(data,
				&floor->wake_x, &floor->wake_y);
	}
#endif
	list_add_tail(&floor->list, &bcm_native_floors);
	return 0;
}

static void bcm_native_apply_floor(struct bcm_voter *voter,
				   struct qcom_icc_bcm *bcm, bool shared_sleep)
{
	struct bcm_native_floor *floor;
	unsigned int i;

	guard(mutex)
		(&bcm_voter_lock);
	list_for_each_entry(floor, &bcm_native_floors, list)
		if (floor->bcm == bcm && floor->voter == voter->dev) {
			/* Keep the observed SN4 floor until all USB owners
			 * have completed a scoped hardware transaction.
			 */
			if (!strcmp(bcm->name, "SN4") &&
			    qcom_icc_a14_usb_handoff_board() &&
			    qcom_icc_a14_usb_owners_complete())
				return;
			for (i = 0; i < QCOM_ICC_NUM_BUCKETS; i++) {
				u64 x = floor->x, y = floor->y;

				/* A real inherited sleep vote is not the active floor. */
				if (i == QCOM_ICC_BUCKET_SLEEP && !floor->sleep_status) {
					x = floor->sleep_x;
					y = floor->sleep_y;
				}
				if (i == QCOM_ICC_BUCKET_WAKE && !floor->wake_status) {
					if (bcm->enable_mask == BIT(3) && !strcmp(bcm->name, "ACV")) {
						x |= floor->wake_x;
						y |= floor->wake_y;
					} else {
						x = max(x, floor->wake_x);
						y = max(y, floor->wake_y);
					}
				}
				if (i == QCOM_ICC_BUCKET_SLEEP && floor->sleep_status == -ENOENT &&
				    qcom_icc_a14_usb_handoff_board() &&
				    qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DPU_MEMORY &&
				    bcm->addr == 0x50024 && !strcmp(bcm->name, "MM0") &&
				    bcm->num_nodes == 1 && !bcm->enable_mask && !bcm->keepalive &&
				    bcm->nodes[0] && !strcmp(bcm->nodes[0]->name, "qns_mem_noc_hf") &&
				    icc_a14_mm0_sleep_owned(bcm->nodes[0]->node))
					continue;
				if (i == QCOM_ICC_BUCKET_SLEEP && floor->sleep_status == -ENOENT &&
				    qcom_icc_a14_usb_handoff_board() &&
				    qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_PCIE_MEMORY &&
				    bcm->addr == 0x5000c && !strcmp(bcm->name, "PC0") &&
				    bcm->num_nodes == 1 && !bcm->enable_mask && !bcm->keepalive &&
				    bcm->nodes[0] && !strcmp(bcm->nodes[0]->name, "qns_pcie_mem_noc") &&
				    icc_a14_pc0_sleep_owned(bcm->nodes[0]->node))
					continue;
				/* Withdraw only a synthetic APSS sleep floor, never an
				 * inherited sleep command or a live active/wake vote.
				 */
				if (i == QCOM_ICC_BUCKET_SLEEP && shared_sleep &&
				    floor->sleep_status == -ENOENT &&
				    (bcm->addr == 0x50000 || bcm->addr == 0x50004 ||
				     bcm->addr == 0x50068))
					continue;
				/* ACV contains independent performance-mode bits. */
				if (bcm->enable_mask == BIT(3) &&
				    !strcmp(bcm->name, "ACV")) {
					bcm->vote_x[i] |= x;
					bcm->vote_y[i] |= y;
				} else {
					bcm->vote_x[i] = max(bcm->vote_x[i], x);
					bcm->vote_y[i] = max(bcm->vote_y[i], y);
				}
			}
			return;
		}
}

static int cmp_vcd(void *priv, const struct list_head *a,
		   const struct list_head *b)
{
	const struct qcom_icc_bcm *bcm_a = list_entry(a, struct qcom_icc_bcm, list);
	const struct qcom_icc_bcm *bcm_b = list_entry(b, struct qcom_icc_bcm, list);

	return bcm_a->aux_data.vcd - bcm_b->aux_data.vcd;
}

/* BCMs with enable_mask use one-hot-encoding for on/off signaling */
static void bcm_aggregate_mask(struct qcom_icc_bcm *bcm)
{
	struct qcom_icc_node *node;
	int bucket, i;

	for (bucket = 0; bucket < QCOM_ICC_NUM_BUCKETS; bucket++) {
		bcm->vote_x[bucket] = 0;
		bcm->vote_y[bucket] = 0;

		for (i = 0; i < bcm->num_nodes; i++) {
			node = bcm->nodes[i];

			/* If any vote in this bucket exists, keep the BCM enabled */
			if (node->sum_avg[bucket] || node->max_peak[bucket]) {
				bcm->vote_x[bucket] = 0;
				bcm->vote_y[bucket] = bcm->enable_mask;
				break;
			}
		}
	}

	if (bcm->keepalive) {
		bcm->vote_x[QCOM_ICC_BUCKET_AMC] = bcm->enable_mask;
		bcm->vote_x[QCOM_ICC_BUCKET_WAKE] = bcm->enable_mask;
		bcm->vote_y[QCOM_ICC_BUCKET_AMC] = bcm->enable_mask;
		bcm->vote_y[QCOM_ICC_BUCKET_WAKE] = bcm->enable_mask;
	}
}

static void bcm_aggregate(struct qcom_icc_bcm *bcm)
{
	struct qcom_icc_node *node;
	size_t i, bucket;
	u64 agg_avg[QCOM_ICC_NUM_BUCKETS] = {0};
	u64 agg_peak[QCOM_ICC_NUM_BUCKETS] = {0};
	u64 temp;

	for (bucket = 0; bucket < QCOM_ICC_NUM_BUCKETS; bucket++) {
		for (i = 0; i < bcm->num_nodes; i++) {
			node = bcm->nodes[i];
			temp = qcom_bw_div(node->sum_avg[bucket] * le16_to_cpu(bcm->aux_data.width),
					   node->buswidth * node->channels);
			agg_avg[bucket] = max(agg_avg[bucket], temp);

			temp = qcom_bw_div(node->max_peak[bucket] * le16_to_cpu(bcm->aux_data.width),
					   node->buswidth);
			agg_peak[bucket] = max(agg_peak[bucket], temp);
		}

		temp = agg_avg[bucket] * bcm->vote_scale;
		bcm->vote_x[bucket] = qcom_bw_div(temp, le32_to_cpu(bcm->aux_data.unit));

		temp = agg_peak[bucket] * bcm->vote_scale;
		bcm->vote_y[bucket] = qcom_bw_div(temp, le32_to_cpu(bcm->aux_data.unit));
	}

	if (bcm->keepalive && bcm->vote_x[QCOM_ICC_BUCKET_AMC] == 0 &&
	    bcm->vote_y[QCOM_ICC_BUCKET_AMC] == 0) {
		bcm->vote_x[QCOM_ICC_BUCKET_AMC] = 1;
		bcm->vote_x[QCOM_ICC_BUCKET_WAKE] = 1;
		bcm->vote_y[QCOM_ICC_BUCKET_AMC] = 1;
		bcm->vote_y[QCOM_ICC_BUCKET_WAKE] = 1;
	}
}

static inline void tcs_cmd_gen(struct tcs_cmd *cmd, u64 vote_x, u64 vote_y,
			       u32 addr, bool commit, bool wait)
{
	bool valid = true;

	if (!cmd)
		return;

	memset(cmd, 0, sizeof(*cmd));

	if (vote_x == 0 && vote_y == 0)
		valid = false;

	if (vote_x > BCM_TCS_CMD_VOTE_MASK)
		vote_x = BCM_TCS_CMD_VOTE_MASK;

	if (vote_y > BCM_TCS_CMD_VOTE_MASK)
		vote_y = BCM_TCS_CMD_VOTE_MASK;

	cmd->addr = addr;
	cmd->data = BCM_TCS_CMD(commit, valid, vote_x, vote_y);

	/*
	 * Set the wait for completion flag on command that need to be completed
	 * before the next command.
	 */
	cmd->wait = wait;
}

static void tcs_list_gen(struct bcm_voter *voter, int bucket,
			 struct tcs_cmd tcs_list[MAX_VCD],
			 int n[MAX_VCD + 1])
{
	struct list_head *bcm_list = &voter->commit_list;
	struct qcom_icc_bcm *bcm;
	bool commit, wait;
	size_t idx = 0, batch = 0, cur_vcd_size = 0;

	memset(n, 0, sizeof(int) * (MAX_VCD + 1));

	list_for_each_entry(bcm, bcm_list, list) {
		commit = false;
		cur_vcd_size++;
		if ((list_is_last(&bcm->list, bcm_list)) ||
		    bcm->aux_data.vcd != list_next_entry(bcm, list)->aux_data.vcd) {
			commit = true;
			cur_vcd_size = 0;
		}

		wait = commit && (voter->tcs_wait & BIT(bucket));

		tcs_cmd_gen(&tcs_list[idx], bcm->vote_x[bucket],
			    bcm->vote_y[bucket], bcm->addr, commit, wait);
		idx++;
		n[batch]++;
		/*
		 * Batch the BCMs in such a way that we do not split them in
		 * multiple payloads when they are under the same VCD. This is
		 * to ensure that every BCM is committed since we only set the
		 * commit bit on the last BCM request of every VCD.
		 */
		if (n[batch] >= MAX_RPMH_PAYLOAD) {
			if (!commit) {
				n[batch] -= cur_vcd_size;
				n[batch + 1] = cur_vcd_size;
			}
			batch++;
		}
	}
}

/**
 * of_bcm_voter_get - gets a bcm voter handle from DT node
 * @dev: device pointer for the consumer device
 * @name: name for the bcm voter device
 *
 * This function will match a device_node pointer for the phandle
 * specified in the device DT and return a bcm_voter handle on success.
 *
 * Returns bcm_voter pointer or ERR_PTR() on error. EPROBE_DEFER is returned
 * when matching bcm voter is yet to be found.
 */
struct bcm_voter *of_bcm_voter_get(struct device *dev, const char *name)
{
	struct bcm_voter *voter = ERR_PTR(-EPROBE_DEFER);
	struct bcm_voter *temp;
	struct device_node *np, *node;
	int idx = 0;

	if (!dev)
		return ERR_PTR(-ENODEV);
	if (!dev->of_node) {
		if (name ||
		    !device_property_read_bool(dev, "qcom,a14-native-icc"))
			return ERR_PTR(-ENODEV);
		mutex_lock(&bcm_voter_lock);
		list_for_each_entry(temp, &bcm_voters, voter_node)
			if (!temp->np && temp->dev->parent == dev->parent &&
			    device_property_read_bool(temp->dev,
						      "qcom,a14-native-icc")) {
				voter = temp;
				break;
			}
		mutex_unlock(&bcm_voter_lock);
		return voter;
	}

	np = dev->of_node;

	if (name) {
		idx = of_property_match_string(np, "qcom,bcm-voter-names", name);
		if (idx < 0)
			return ERR_PTR(idx);
	}

	node = of_parse_phandle(np, "qcom,bcm-voters", idx);

	mutex_lock(&bcm_voter_lock);
	list_for_each_entry(temp, &bcm_voters, voter_node) {
		if (temp->np == node) {
			voter = temp;
			break;
		}
	}
	mutex_unlock(&bcm_voter_lock);

	of_node_put(node);
	return voter;
}
EXPORT_SYMBOL_GPL(of_bcm_voter_get);

/**
 * qcom_icc_bcm_voter_add - queues up the bcm nodes that require updates
 * @voter: voter that the bcms are being added to
 * @bcm: bcm to add to the commit and wake sleep list
 */
void qcom_icc_bcm_voter_add(struct bcm_voter *voter, struct qcom_icc_bcm *bcm)
{
	if (!voter)
		return;

	mutex_lock(&voter->lock);
	if (list_empty(&bcm->list))
		list_add_tail(&bcm->list, &voter->commit_list);

	if (list_empty(&bcm->ws_list))
		list_add_tail(&bcm->ws_list, &voter->ws_list);

	mutex_unlock(&voter->lock);
}
EXPORT_SYMBOL_GPL(qcom_icc_bcm_voter_add);

/*
 * Checked A14 RPMh returns -EBUSY only before a TCS is claimed. Keep
 * the current USB4 batch intact and give a racing completion time to
 * free its slot. A published request must never be replayed.
 */
static int bcm_amc_xfer(struct bcm_voter *voter, struct tcs_cmd *cmd,
			unsigned int count, bool read)
{
	unsigned int retry = 0;
	int ret;

	for (;;) {
		if (read)
			ret = rpmh_read(voter->dev, cmd);
		else
			ret = rpmh_write_active_checked(voter->dev, cmd, count, 1000);
		if (ret != -EBUSY || retry == 10 ||
		    qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_NONE ||
		    !device_property_read_bool(voter->dev, "qcom,a14-native-icc"))
			return ret;
		retry++;
		usleep_range(1000, 2000);
	}
}

/**
 * qcom_icc_bcm_read_bw - get current bcm vote with transport status
 * @voter: voter used to query bcm
 * @bcm: bcm to get current vote from
 */
static int bcm_read_bw_locked(struct bcm_voter *voter,
			      struct qcom_icc_bcm *bcm)
{
	struct tcs_cmd cmd = { .addr = bcm->addr };
	int ret, i;
	u64 x, y;

	ret = bcm_amc_xfer(voter, &cmd, 1, true);
	if (ret) {
		pr_err("Error sending AMC RPMH requests (%d)\n", ret);
		goto out;
	}

	x = FIELD_GET(BCM_TCS_CMD_VOTE_X_MASK, cmd.data);
	y = FIELD_GET(BCM_TCS_CMD_VOTE_Y_MASK, cmd.data);

	/* Firmware-owned display/PCIe consumers have not handed their shared
	 * bandwidth contracts to ICC. Retain the observed floor, not INT_MAX.
	 * SN4 belongs only to USB; its native handoff requires all owners.
	 */
	if (device_property_read_bool(voter->dev, "qcom,a14-native-icc") &&
	    (strcmp(bcm->name, "SN4") || qcom_icc_a14_usb_handoff_board())) {
		ret = bcm_native_record_floor(voter, bcm, x, y);
		if (ret)
			goto out;
	}

	/* For boot-up, fill the AMC vote in all buckets */
	for (i = 0; i < QCOM_ICC_NUM_BUCKETS; i++) {
		bcm->vote_x[i] = x;
		bcm->vote_y[i] = y;
	}

out:
	return ret;
}

int qcom_icc_bcm_read_bw(struct bcm_voter *voter, struct qcom_icc_bcm *bcm)
{
	int ret;

	mutex_lock(&voter->lock);
	ret = bcm_read_bw_locked(voter, bcm);
	mutex_unlock(&voter->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_icc_bcm_read_bw);

void qcom_icc_bcm_get_bw(struct bcm_voter *voter, struct qcom_icc_bcm *bcm)
{
	qcom_icc_bcm_read_bw(voter, bcm);
}
EXPORT_SYMBOL_GPL(qcom_icc_bcm_get_bw);

void qcom_icc_bcm_voter_discard(struct bcm_voter *voter)
{
	struct qcom_icc_bcm *bcm, *tmp;

	if (!voter)
		return;
	mutex_lock(&voter->lock);
	list_for_each_entry_safe(bcm, tmp, &voter->commit_list, list)
		list_del_init(&bcm->list);
	list_for_each_entry_safe(bcm, tmp, &voter->ws_list, ws_list)
		list_del_init(&bcm->ws_list);
	mutex_unlock(&voter->lock);
}

static bool bcm_native_has_floor(struct bcm_voter *voter,
				 struct qcom_icc_bcm *bcm)
{
	struct bcm_native_floor *floor;

	guard(mutex)(&bcm_voter_lock);
	list_for_each_entry(floor, &bcm_native_floors, list)
		if (floor->bcm == bcm && floor->voter == voter->dev)
			return true;
	return false;
}

static bool a14_sn4_resource(struct qcom_icc_bcm *bcm)
{
	return !strcmp(bcm->name, "SN4") && bcm->addr == 0x50020 &&
		bcm->num_nodes == 1 && !bcm->enable_mask;
}

static bool a14_acv_resource(struct qcom_icc_bcm *bcm)
{
	unsigned int i;
	bool ebi = false, perf = false;

	if (strcmp(bcm->name, "ACV") || bcm->addr != 0x50068 ||
	    bcm->enable_mask != BIT(3) || bcm->num_nodes != 2 ||
	    bcm->keepalive)
		return false;
	for (i = 0; i < bcm->num_nodes; i++) {
		if (!bcm->nodes[i] || !bcm->nodes[i]->name)
			return false;
		ebi |= !strcmp(bcm->nodes[i]->name, "ebi");
		perf |= !strcmp(bcm->nodes[i]->name, "a14_ddr_perf_mode_slave");
	}
	return ebi && perf;
}

/* MC0 is a numeric shared-memory vote, not the ACV enable mask. */
static bool a14_mc0_resource(struct qcom_icc_bcm *bcm)
{
	return !strcmp(bcm->name, "MC0") && bcm->addr == 0x50000 &&
	       bcm->num_nodes == 1 && !bcm->enable_mask && bcm->nodes[0] &&
	       bcm->nodes[0]->name && !strcmp(bcm->nodes[0]->name, "ebi") &&
	       bcm->nodes[0]->channels == 8 && bcm->nodes[0]->buswidth == 4;
}

static bool a14_sh0_resource(struct qcom_icc_bcm *bcm)
{
	return !strcmp(bcm->name, "SH0") && bcm->addr == 0x50004 &&
	       bcm->num_nodes == 1 && !bcm->enable_mask && bcm->nodes[0] &&
	       bcm->nodes[0]->name && !strcmp(bcm->nodes[0]->name, "qns_llcc");
}

static bool a14_pc0_resource(struct qcom_icc_bcm *bcm)
{
	return !strcmp(bcm->name, "PC0") && bcm->addr == 0x5000c &&
	       bcm->num_nodes == 1 && !bcm->enable_mask && bcm->nodes[0] &&
	       bcm->nodes[0]->name && !strcmp(bcm->nodes[0]->name, "qns_pcie_mem_noc") &&
	       bcm->nodes[0]->channels == 1 && bcm->nodes[0]->buswidth == 64;
}

static bool a14_pcie_resource(struct qcom_icc_bcm *bcm)
{
	return a14_pc0_resource(bcm) || a14_sh0_resource(bcm) ||
	       a14_acv_resource(bcm) || a14_mc0_resource(bcm);
}

static bool a14_dwc3_resource(struct qcom_icc_bcm *bcm)
{
	return a14_sn4_resource(bcm) ||
	       (qcom_icc_a14_ddr_scope_available() &&
	        (a14_acv_resource(bcm) || a14_mc0_resource(bcm) ||
		 a14_sh0_resource(bcm)));
}

/* Match the OEM DPU route's two fabric nodes and the shared EBI resources. */
static bool a14_dpu_fabric_resource(struct qcom_icc_bcm *bcm)
{
	if (bcm->num_nodes != 1 || bcm->enable_mask || !bcm->nodes[0] ||
	    !bcm->nodes[0]->name)
		return false;
	return (!strcmp(bcm->name, "MM0") && bcm->addr == 0x50024 &&
		!strcmp(bcm->nodes[0]->name, "qns_mem_noc_hf")) ||
	       (!strcmp(bcm->name, "SH0") && bcm->addr == 0x50004 &&
		!strcmp(bcm->nodes[0]->name, "qns_llcc"));
}

static bool a14_dpu_resource(struct qcom_icc_bcm *bcm)
{
	return qcom_icc_a14_ddr_scope_available() &&
	       (a14_dpu_fabric_resource(bcm) || a14_acv_resource(bcm) || a14_mc0_resource(bcm));
}

static bool bcm_native_scoped_allowed(struct qcom_icc_bcm *bcm)
{
	static const char * const names[] = {
		"ACV", "CN0", "LP0", "MC0", "SH0", "SH1",
	};
	enum a14_usb4_vote_scope usb4 = qcom_icc_native_usb4_vote_scope();
	unsigned int i;

	/* The two USB4 path scopes have distinct BCM resource sets. */
	if (usb4 == A14_USB4_VOTE_DDR_PERF)
		return a14_acv_resource(bcm);
	if (usb4 == A14_USB4_VOTE_DWC3_MEMORY)
		return a14_dwc3_resource(bcm);
	if (usb4 == A14_USB4_VOTE_DPU_MEMORY)
		return a14_dpu_resource(bcm);
	if (usb4 == A14_USB4_VOTE_PCIE_MEMORY)
		return a14_pcie_resource(bcm);
	if (qcom_icc_a14_usb_handoff_board() && !strcmp(bcm->name, "SN4"))
		return usb4 == A14_USB4_VOTE_MEMORY && a14_sn4_resource(bcm);
	if (usb4 == A14_USB4_VOTE_MEMORY)
		return !strcmp(bcm->name, "ACV") || !strcmp(bcm->name, "MC0") ||
		       !strcmp(bcm->name, "SH0") || !strcmp(bcm->name, "SN0") ||
		       !strcmp(bcm->name, "SN4");
	if (usb4 == A14_USB4_VOTE_CONFIG)
		return !strcmp(bcm->name, "CN0") || !strcmp(bcm->name, "SH1");

	for (i = 0; i < ARRAY_SIZE(names); i++)
		if (!strcmp(bcm->name, names[i]))
			return true;
	return qcom_icc_native_camss_vote_active() &&
	       (!strcmp(bcm->name, "MM0") || !strcmp(bcm->name, "MM1"));
}

static int bcm_native_prepare_scoped(struct bcm_voter *voter)
{
	struct qcom_icc_bcm *bcm, *tmp;
	int ret;

	/* A verified DWC3 route ends at EBI. Keep the exact three resources,
	 * without authorizing unrelated fabric writes or releasing their floors.
	 */
	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DWC3_MEMORY) {
		unsigned int sn4 = 0, acv = 0, mc0 = 0, sh0 = 0;

		if (list_empty(&voter->commit_list))
			return 0;
		list_for_each_entry_safe(bcm, tmp, &voter->commit_list, list) {
			if (!a14_dwc3_resource(bcm)) {
				list_del_init(&bcm->list);
				continue;
			}
			sn4 += a14_sn4_resource(bcm);
			acv += a14_acv_resource(bcm);
			mc0 += a14_mc0_resource(bcm);
			sh0 += a14_sh0_resource(bcm);
		}
		if (sn4 != 1 || (qcom_icc_a14_ddr_scope_available() &&
		    (acv != 1 || mc0 != 1 || sh0 != 1)))
			return -ENODATA;
	}

	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_PCIE_MEMORY) {
		unsigned int pc0 = 0, sh0 = 0, mc0 = 0, acv = 0;

		if (list_empty(&voter->commit_list))
			return 0;
		if (!qcom_icc_a14_ddr_scope_available())
			return -EOPNOTSUPP;
		list_for_each_entry_safe(bcm, tmp, &voter->commit_list, list) {
			if (!a14_pcie_resource(bcm)) {
				list_del_init(&bcm->list);
				continue;
			}
			pc0 += a14_pc0_resource(bcm);
			sh0 += a14_sh0_resource(bcm);
			mc0 += a14_mc0_resource(bcm);
			acv += a14_acv_resource(bcm);
		}
		if (pc0 != 1 || sh0 != 1 || mc0 != 1 || acv != 1)
			return -ENODATA;
	}

	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DPU_MEMORY) {
		unsigned int mm0 = 0, sh0 = 0, mc0 = 0, acv = 0;

		if (list_empty(&voter->commit_list))
			return 0;
		list_for_each_entry_safe(bcm, tmp, &voter->commit_list, list) {
			if (!a14_dpu_resource(bcm)) {
				list_del_init(&bcm->list);
				continue;
			}
			mm0 += a14_dpu_fabric_resource(bcm) && bcm->addr == 0x50024;
			sh0 += a14_dpu_fabric_resource(bcm) && bcm->addr == 0x50004;
			mc0 += a14_mc0_resource(bcm);
			acv += a14_acv_resource(bcm);
		}
		if (mm0 != 1 || sh0 != 1 || mc0 != 1 || acv != 1)
			return -ENODATA;
	}

	list_for_each_entry(bcm, &voter->commit_list, list) {
		if (!bcm_native_scoped_allowed(bcm) || !bcm->addr ||
		    (!bcm->enable_mask &&
		     (!le32_to_cpu(bcm->aux_data.unit) ||
		      !le16_to_cpu(bcm->aux_data.width)))) {
			dev_err_ratelimited(voter->dev,
					    "invalid native ICC resource %s\n",
					    bcm->name);
			return -EINVAL;
		}
	}
	list_for_each_entry(bcm, &voter->commit_list, list) {
		if (bcm_native_has_floor(voter, bcm))
			continue;
		ret = bcm_read_bw_locked(voter, bcm);
		if (ret)
			return ret;
	}
	return 0;
}

/**
 * qcom_icc_bcm_voter_commit - generates and commits tcs cmds based on bcms
 * @voter: voter that needs flushing
 *
 * This function generates a set of AMC commands and flushes to the BCM device
 * associated with the voter. It conditionally generate WAKE and SLEEP commands
 * based on deltas between WAKE/SLEEP requirements. The ws_list persists
 * through multiple commit requests and bcm nodes are removed only when the
 * requirements for WAKE matches SLEEP.
 *
 * Returns 0 on success, or an appropriate error code otherwise.
 */
/* The PCIe late transaction includes all three shared BCMs and PC0.
 * Admit the group only with both independently verified PCI endpoints and
 * the same complete native path ledger at EBI and LLCC. Unknown entries
 * retain the existing conservative sleep program.
 */
static bool bcm_native_shared_sleep_owned(struct bcm_voter *voter)
{
	struct qcom_icc_bcm *bcm, *mc = NULL, *sh = NULL, *acv = NULL, *pc = NULL;
	struct icc_node *perf = NULL;
	unsigned int i;
	bool owned;

	if (!qcom_icc_a14_usb_handoff_board() ||
	    qcom_icc_native_usb4_vote_scope() != A14_USB4_VOTE_PCIE_MEMORY ||
	    !qcom_icc_a14_usb_owners_complete())
		return false;
	list_for_each_entry(bcm, &voter->commit_list, list) {
		if (a14_mc0_resource(bcm))
			mc = bcm;
		else if (a14_sh0_resource(bcm))
			sh = bcm;
		else if (a14_acv_resource(bcm))
			acv = bcm;
		else if (a14_pc0_resource(bcm))
			pc = bcm;
		else
			return false;
	}
	if (!mc || !sh || !acv || !pc || !mc->nodes[0]->node ||
	    !sh->nodes[0]->node || !pc->nodes[0]->node ||
	    !icc_a14_pc0_sleep_owned(pc->nodes[0]->node))
		return false;
	for (i = 0; i < acv->num_nodes; i++)
		if (!strcmp(acv->nodes[i]->name, "a14_ddr_perf_mode_slave"))
			perf = acv->nodes[i]->node;
		else if (acv->nodes[i]->node != mc->nodes[0]->node)
			return false;
	owned = icc_a14_shared_sleep_owned(mc->nodes[0]->node, sh->nodes[0]->node,
					  perf, pc->nodes[0]->node);
	dev_info(voter->dev, "A14 shared sleep ledger proof: %u\n", owned);
	return owned;
}

int qcom_icc_bcm_voter_commit(struct bcm_voter *voter)
{
	struct qcom_icc_bcm *bcm;
	struct qcom_icc_bcm *bcm_tmp;
	struct qcom_icc_bcm *acv = NULL;
	int commit_idx[MAX_VCD + 1];
	struct tcs_cmd cmds[MAX_BCMS];
	bool shared_sleep = false;
	int ret = 0;

	if (!voter)
		return 0;

	mutex_lock(&voter->lock);
	if (device_property_read_bool(voter->dev, "qcom,a14-native-icc") &&
	    !qcom_icc_native_rpmh_writes_enabled()) {
		ret = -EPERM;
		goto out;
	}
	if (device_property_read_bool(voter->dev, "qcom,a14-native-icc") &&
	    voter->native_vote_fault) {
		ret = -EIO;
		goto out;
	}
	if (device_property_read_bool(voter->dev, "qcom,a14-native-icc") &&
	    qcom_icc_native_lpass_scoped()) {
		ret = bcm_native_prepare_scoped(voter);
		if (ret) {
			voter->native_vote_fault = true;
			goto out;
		}
	}
	shared_sleep = bcm_native_shared_sleep_owned(voter);
	list_for_each_entry(bcm, &voter->commit_list, list) {
		if (bcm->addr == 0x50068)
			acv = bcm;
		if (bcm == acv && a14_acv_resource(bcm) &&
		    qcom_icc_a14_ddr_scope_available() &&
		    device_property_read_bool(voter->dev, "qcom,a14-native-icc"))
			a14_acv_aggregate(bcm);
		else if (bcm->enable_mask)
			bcm_aggregate_mask(bcm);
		else
			bcm_aggregate(bcm);
		bcm_native_apply_floor(voter, bcm, shared_sleep);
	}

	/*
	 * Pre sort the BCMs based on VCD for ease of generating a command list
	 * that groups the BCMs with the same VCD together. VCDs are numbered
	 * with lowest being the most expensive time wise, ensuring that
	 * those commands are being sent the earliest in the queue. This needs
	 * to be sorted every commit since we can't guarantee the order in which
	 * the BCMs are added to the list.
	 */
	list_sort(NULL, &voter->commit_list, cmp_vcd);

	/*
	 * Construct the command list based on a pre ordered list of BCMs
	 * based on VCD.
	 */
	tcs_list_gen(voter, QCOM_ICC_BUCKET_AMC, cmds, commit_idx);
	if (!commit_idx[0])
		goto out;

	/* The native ACPI path does not own the complete RSC sleep/wake
	 * program. Do not invalidate or replace it using a partial DT graph.
	 * Use request-owned checked storage for acknowledged active votes.
	 */
	if (device_property_read_bool(voter->dev, "qcom,a14-native-icc")) {
		unsigned int offset = 0, batch;

		int epoch = atomic_read(&acv_epoch);
		bool pair = false;
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
		struct rpmh_native_bcm_state states[RPMH_NATIVE_BCM_STATES_MAX];
		u32 nr_states = 0;
#endif
		struct tcs_cmd sleep = {}, wake = {};
		bool single = acv && a14_acv_resource(acv) &&
			qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DDR_PERF &&
			commit_idx[0] == 1 && !commit_idx[1] &&
			list_is_singular(&voter->commit_list);

#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
		if (qcom_icc_a14_ddr_scope_available()) {
			unsigned int count = 0, i, found;

			for (batch = 0; commit_idx[batch]; batch++)
				count += commit_idx[batch];
			list_for_each_entry(bcm, &voter->commit_list, list) {
				struct rpmh_native_bcm_state *state;
				struct tcs_cmd sl, wk;

				if (!a14_acv_resource(bcm) && !a14_mc0_resource(bcm) &&
				    !a14_dpu_fabric_resource(bcm) && !a14_pc0_resource(bcm))
					continue;
				if (nr_states == ARRAY_SIZE(states)) {
					ret = -E2BIG;
					goto out;
				}
				state = &states[nr_states];
				found = 0;
				for (i = 0; i < count; i++)
					if (cmds[i].addr == bcm->addr) {
						state->active = cmds[i].data;
						found++;
					}
				if (found != 1) {
					ret = -EINVAL;
					goto out;
				}
				tcs_cmd_gen(&sl, bcm->vote_x[QCOM_ICC_BUCKET_SLEEP],
					bcm->vote_y[QCOM_ICC_BUCKET_SLEEP], bcm->addr, true, false);
				tcs_cmd_gen(&wk, bcm->vote_x[QCOM_ICC_BUCKET_WAKE],
					bcm->vote_y[QCOM_ICC_BUCKET_WAKE], bcm->addr, true, true);
				state->addr = bcm->addr;
				state->sleep = sl.data;
				state->wake = wk.data;
				nr_states++;
				if (bcm == acv) {
					sleep = sl;
					wake = wk;
				}
			}
		}
		pair = nr_states != 0;
#endif
		if (single && a14_acv_reusable(voter, acv, &cmds[0], epoch) &&
		    (!pair || (voter->acv_sleep == sleep.data && voter->acv_wake == wake.data))) {
			qcom_icc_a14_acv_reuse();
			goto consumed;
		}
		if (acv)
			voter->acv_checked = NULL;
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
		if (pair) {
			ret = rpmh_native_bcm_prepare(voter->dev, states, nr_states);
			if (ret)
				goto out;
		}
#endif
		for (batch = 0; commit_idx[batch]; batch++) {
			ret = bcm_amc_xfer(voter, cmds + offset,
					   commit_idx[batch], false);
			if (ret) {
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
				if (pair)
					rpmh_native_bcm_complete(voter->dev, ret);
#endif
				/* A timed-out checked request may still complete. */
				voter->native_vote_fault = true;
				dev_err(voter->dev,
					"native ICC active vote failed (%d); refusing further votes\n",
					ret);
				goto out;
			}
			offset += commit_idx[batch];
		}
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
		if (pair) {
			ret = rpmh_native_bcm_complete(voter->dev, 0);
			if (ret) {
				voter->native_vote_fault = true;
				goto out;
			}
		}
#endif
		if (single) {
			voter->acv_data = cmds[0].data;
			voter->acv_sleep = sleep.data;
			voter->acv_wake = wake.data;
			voter->acv_epoch = epoch;
			voter->acv_checked = acv;
		}
		/* Only an acknowledged checked transfer proves resource ownership. */
		list_for_each_entry(bcm, &voter->commit_list, list) {
			if (a14_sn4_resource(bcm))
				qcom_icc_a14_sn4_ack();
			if (a14_acv_resource(bcm))
				qcom_icc_a14_acv_ack();
			if (a14_mc0_resource(bcm))
				qcom_icc_a14_mc0_ack();
			if (a14_dpu_fabric_resource(bcm) || a14_pc0_resource(bcm))
				qcom_icc_a14_dpu_fabric_ack(bcm->addr);
		}
consumed:
		/* A successful transaction consumes this worklist, as DT does.
		 * Otherwise unrelated future consumers replay stale BCMs.
		 */
		list_for_each_entry_safe(bcm, bcm_tmp, &voter->commit_list, list)
			list_del_init(&bcm->list);
		list_for_each_entry_safe(bcm, bcm_tmp, &voter->ws_list, ws_list)
			list_del_init(&bcm->ws_list);
		goto out;
	}

	rpmh_invalidate(voter->dev);

	ret = rpmh_write_batch(voter->dev, RPMH_ACTIVE_ONLY_STATE,
			       cmds, commit_idx);
	if (ret) {
		pr_err("Error sending AMC RPMH requests (%d)\n", ret);
		goto out;
	}

	list_for_each_entry_safe(bcm, bcm_tmp, &voter->commit_list, list)
		list_del_init(&bcm->list);

	list_for_each_entry_safe(bcm, bcm_tmp, &voter->ws_list, ws_list) {
		/*
		 * Only generate WAKE and SLEEP commands if a resource's
		 * requirements change as the execution environment transitions
		 * between different power states.
		 */
		if (bcm->vote_x[QCOM_ICC_BUCKET_WAKE] !=
		    bcm->vote_x[QCOM_ICC_BUCKET_SLEEP] ||
		    bcm->vote_y[QCOM_ICC_BUCKET_WAKE] !=
		    bcm->vote_y[QCOM_ICC_BUCKET_SLEEP])
			list_add_tail(&bcm->list, &voter->commit_list);
		else
			list_del_init(&bcm->ws_list);
	}

	if (list_empty(&voter->commit_list))
		goto out;

	list_sort(NULL, &voter->commit_list, cmp_vcd);

	tcs_list_gen(voter, QCOM_ICC_BUCKET_WAKE, cmds, commit_idx);

	ret = rpmh_write_batch(voter->dev, RPMH_WAKE_ONLY_STATE, cmds, commit_idx);
	if (ret) {
		pr_err("Error sending WAKE RPMH requests (%d)\n", ret);
		goto out;
	}

	tcs_list_gen(voter, QCOM_ICC_BUCKET_SLEEP, cmds, commit_idx);

	ret = rpmh_write_batch(voter->dev, RPMH_SLEEP_STATE, cmds, commit_idx);
	if (ret) {
		pr_err("Error sending SLEEP RPMH requests (%d)\n", ret);
		goto out;
	}

out:
	list_for_each_entry_safe(bcm, bcm_tmp, &voter->commit_list, list)
		list_del_init(&bcm->list);

	mutex_unlock(&voter->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_icc_bcm_voter_commit);

static int qcom_icc_bcm_voter_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct bcm_voter *voter;

	voter = devm_kzalloc(&pdev->dev, sizeof(*voter), GFP_KERNEL);
	if (!voter)
		return -ENOMEM;

	if (!np &&
	    (!device_property_read_bool(&pdev->dev, "qcom,a14-native-icc") ||
	     !pdev->dev.parent || !dev_get_drvdata(pdev->dev.parent)))
		return -EPROBE_DEFER;
	voter->dev = &pdev->dev;
	voter->np = np;

	if (device_property_read_u32(&pdev->dev, "qcom,tcs-wait",
				     &voter->tcs_wait))
		voter->tcs_wait = QCOM_ICC_TAG_ACTIVE_ONLY;

	mutex_init(&voter->lock);
	INIT_LIST_HEAD(&voter->commit_list);
	INIT_LIST_HEAD(&voter->ws_list);

	mutex_lock(&bcm_voter_lock);
	list_add_tail(&voter->voter_node, &bcm_voters);
	mutex_unlock(&bcm_voter_lock);

	return 0;
}

static const struct of_device_id bcm_voter_of_match[] = {
	{ .compatible = "qcom,bcm-voter" },
	{ }
};
MODULE_DEVICE_TABLE(of, bcm_voter_of_match);

static struct platform_driver qcom_icc_bcm_voter_driver = {
	.probe = qcom_icc_bcm_voter_probe,
	.driver = {
		.name		= "bcm_voter",
		.of_match_table = bcm_voter_of_match,
	},
};
module_platform_driver(qcom_icc_bcm_voter_driver);

MODULE_AUTHOR("David Dai <daidavid1@codeaurora.org>");
MODULE_DESCRIPTION("Qualcomm BCM Voter interconnect driver");
MODULE_LICENSE("GPL v2");
