#line 1 "rpmh-native.c"
// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 */

#include <linux/atomic.h>
#include <linux/bug.h>
#include <linux/delay.h>
#include <linux/dmi.h>
#include <linux/string.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/lockdep.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/refcount.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>

#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <dt-bindings/soc/qcom,rpmh-rsc.h>

#include "rpmh-internal.h"

#define RPMH_TIMEOUT_MS			msecs_to_jiffies(10000)

#define DEFINE_RPMH_MSG_ONSTACK(device, s, q, name)	\
	struct rpmh_request name = {			\
		.msg = {				\
			.state = s,			\
			.cmds = name.cmd,		\
			.num_cmds = 0,			\
			.wait_for_compl = true,		\
		},					\
		.cmd = { { 0 } },			\
		.completion = q,			\
		.dev = device,				\
		.needs_free = false,				\
	}

#define ctrlr_to_drv(ctrlr) container_of(ctrlr, struct rsc_drv, client)

/**
 * struct cache_req - the request object for caching
 *
 * @addr: the address of the resource
 * @sleep_val: the sleep vote
 * @wake_val: the wake vote
 * @active_val: last active request (not measured voltage)
 * @native_state_owner: state-specific native resource owner
 * @active_accepted: active request submitted successfully by its owner
 * @list: linked list obj
 */
enum native_state_owner {
	NATIVE_STATE_NONE,
	NATIVE_STATE_ARC,
	NATIVE_STATE_ACV,
	NATIVE_STATE_NUMERIC_BCM,
};

struct cache_req {
	u32 addr;
	u32 sleep_val;
	u32 wake_val;
	u32 active_val;
	u8 native_state_owner;
	bool active_accepted;
	bool native_state_inflight;
	bool bcm_transfer_acked;
	const struct device *bcm_device;
	struct task_struct *bcm_sender;
	struct list_head list;
};

/**
 * struct batch_cache_req - An entry in our batch cache
 *
 * @list: linked list obj
 * @count: number of messages
 * @rpm_msgs: the messages
 */

struct batch_cache_req {
	struct list_head list;
	int count;
	struct rpmh_request rpm_msgs[];
};

/* The caller and controller each own a reference after publication. */
struct rpmh_checked_request {
	struct rpmh_request req;
	struct completion done;
	refcount_t refs;
	int result;
};

static void rpmh_checked_put(struct rpmh_checked_request *checked)
{
	if (refcount_dec_and_test(&checked->refs))
		kfree(checked);
}

void rpmh_checked_tx_done(const struct tcs_request *msg, int result, bool release)
{
	struct rpmh_request *req = container_of(msg, struct rpmh_request, msg);
	struct rpmh_checked_request *checked = req->checked;

	WRITE_ONCE(checked->result, result);
	complete(&checked->done);
	if (release)
		rpmh_checked_put(checked);
}

static struct rpmh_ctrlr *get_rpmh_ctrlr(const struct device *dev)
{
	struct rsc_drv *drv = dev_get_drvdata(dev->parent);

	return &drv->client;
}

/**
 * rpmh_tx_done() - Signal the completion of a RPMH transfer.
 * @msg: The request that was previously sent.
 *
 * Called by the RSC driver when an active-only transfer is complete.
 * Signals any blocking waiter and frees the message if it was dynamically
 * allocated.
 */
void rpmh_tx_done(const struct tcs_request *msg)
{
	struct rpmh_request *rpm_msg = container_of(msg, struct rpmh_request,
						    msg);
	struct completion *compl = rpm_msg->completion;
	bool free = rpm_msg->needs_free;

	if (!compl)
		goto exit;

	/* Signal the blocking thread we are done */
	complete(compl);

exit:
	if (free)
		kfree(rpm_msg);
}

static struct cache_req *__find_req(struct rpmh_ctrlr *ctrlr, u32 addr)
{
	struct cache_req *p, *req = NULL;

	list_for_each_entry(p, &ctrlr->cache, list) {
		if (p->addr == addr) {
			req = p;
			break;
		}
	}

	return req;
}

static struct cache_req *cache_rpm_request(struct rpmh_ctrlr *ctrlr,
					   enum rpmh_state state,
					   struct tcs_cmd *cmd)
{
	struct cache_req *req;
	unsigned long flags;
	u32 old_sleep_val, old_wake_val;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	req = __find_req(ctrlr, cmd->addr);
	if (req)
		goto existing;

	req = kzalloc_obj(*req, GFP_ATOMIC);
	if (!req) {
		req = ERR_PTR(-ENOMEM);
		goto unlock;
	}

	req->addr = cmd->addr;
	req->active_val = req->sleep_val = req->wake_val = UINT_MAX;
	list_add_tail(&req->list, &ctrlr->cache);

existing:
	old_sleep_val = req->sleep_val;
	old_wake_val = req->wake_val;

	/* Native ARC uses an atomic explicit pair. Do not let a separate
	 * generic state writer replace one half of its owned contract.
	 */
	if (req->native_state_owner) {
		req = ERR_PTR(-EBUSY);
		goto unlock;
	}

	switch (state) {
	case RPMH_ACTIVE_ONLY_STATE:
		req->active_val = cmd->data;
		req->active_accepted = false;
		fallthrough;
	case RPMH_WAKE_ONLY_STATE:
		req->wake_val = cmd->data;
		break;
	case RPMH_SLEEP_STATE:
		req->sleep_val = cmd->data;
		break;
	}

	ctrlr->dirty |= (req->sleep_val != old_sleep_val ||
			 req->wake_val != old_wake_val) &&
			 req->sleep_val != UINT_MAX &&
			 req->wake_val != UINT_MAX;

unlock:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);

	return req;
}

/*
 * Only the native ARC provider may publish an explicit state pair after
 * a checked active acknowledgement. The existing RSC noirq admission
 * drains active requests and verifies the programmed sleep/wake slots.
 */
#if IS_BUILTIN(CONFIG_QCOM_RPMH)
int rpmh_native_arc_commit_states(const struct device *dev, u32 addr,
				  u32 active, u32 sleep, u32 wake)
{
	struct rpmh_ctrlr *ctrlr;
	struct cache_req *req;
	struct rsc_drv *drv;
	struct tcs_cmd cmd = { .addr = addr, .data = active };
	unsigned long flags;
	int ret;

	if (!dev || !dev->parent || dev->of_node ||
	    !device_property_read_bool(dev, "qcom,a14-acpi-x1e80100-passive") ||
	    !dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") ||
	    !dmi_match(DMI_BOARD_NAME, "UX3407RA"))
		return -EPERM;
	drv = dev_get_drvdata(dev->parent);
	if (!drv || !drv->inherited || drv->id != 2 ||
	    strcmp(drv->name, "apps_rsc"))
		return -ENODEV;
	if (!addr ||
	    (addr != cmd_db_read_addr("cx.lvl") &&
	     addr != cmd_db_read_addr("mmcx.lvl")) ||
	    active == UINT_MAX || sleep == UINT_MAX || wake == UINT_MAX ||
	    sleep > active || active > wake)
		return -EINVAL;

	ctrlr = &drv->client;
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	req = __find_req(ctrlr, addr);
	if (!req) {
		req = kzalloc_obj(*req, GFP_ATOMIC);
		if (!req) {
			spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
			return -ENOMEM;
		}
		req->addr = addr;
		req->active_val = req->sleep_val = req->wake_val = UINT_MAX;
		list_add_tail(&req->list, &ctrlr->cache);
	}
	if (req->native_state_inflight ||
	    (req->native_state_owner && req->native_state_owner != NATIVE_STATE_ARC)) {
		spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
		return -EBUSY;
	}
	req->native_state_owner = NATIVE_STATE_ARC;
	req->native_state_inflight = true;
	req->active_accepted = false;
	req->active_val = active;
	ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);

	/* Do not publish a new sleep/wake pair on submission alone. */
	ret = rpmh_write_active_checked(dev, &cmd, 1, 1000);

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	req->native_state_inflight = false;
	if (!ret) {
		req->active_accepted = true;
		req->sleep_val = sleep;
		req->wake_val = wake;
	}
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
	return ret;
}

#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
/* Numeric bandwidth fields must be compared numerically, not as bit masks. */
static bool native_bcm_owner(const struct cache_req *req)
{
	return req->native_state_owner == NATIVE_STATE_ACV ||
	       req->native_state_owner == NATIVE_STATE_NUMERIC_BCM;
}

static int native_bcm_type(u32 addr)
{
	const char *name;

	switch (addr) {
	case 0x50068: name = "ACV"; break;
	case 0x50000: name = "MC0"; break;
	case 0x50004: name = "SH0"; break;
	case 0x5000c: name = "PC0"; break;
	case 0x50024: name = "MM0"; break;
	default: return -EINVAL;
	}
	if (cmd_db_read_addr(name) != addr)
		return -ENODEV;
	return addr == 0x50068 ? NATIVE_STATE_ACV : NATIVE_STATE_NUMERIC_BCM;
}

static bool native_bcm_payload_valid(u32 data, bool commit)
{
	u32 mask = BCM_TCS_CMD_VOTE_X_MASK | BCM_TCS_CMD_VOTE_Y_MASK;
	u32 allowed = mask | BCM_TCS_CMD_COMMIT_MASK | BCM_TCS_CMD_VALID_MASK;

	return !(data & ~allowed) && (!commit || (data & BCM_TCS_CMD_COMMIT_MASK)) &&
	       (!!(data & mask) == !!(data & BCM_TCS_CMD_VALID_MASK));
}

static int native_bcm_validate_pair(int type, u32 sleep, u32 wake,
				    u32 inherited_sleep, u32 inherited_wake)
{
	u32 mask = BCM_TCS_CMD_VOTE_X_MASK | BCM_TCS_CMD_VOTE_Y_MASK;
	u32 allowed = mask | BCM_TCS_CMD_COMMIT_MASK | BCM_TCS_CMD_VALID_MASK;

	if (!native_bcm_payload_valid(sleep, true) ||
	    !native_bcm_payload_valid(wake, true) ||
	    ((inherited_sleep | inherited_wake) & ~allowed))
		return -EINVAL;
	if (type == NATIVE_STATE_ACV) {
		if ((inherited_sleep & mask & ~sleep) ||
		    (inherited_wake & mask & ~wake))
			return -EOPNOTSUPP;
	} else if (type == NATIVE_STATE_NUMERIC_BCM) {
		if ((sleep & BCM_TCS_CMD_VOTE_X_MASK) < (inherited_sleep & BCM_TCS_CMD_VOTE_X_MASK) ||
		    (sleep & BCM_TCS_CMD_VOTE_Y_MASK) < (inherited_sleep & BCM_TCS_CMD_VOTE_Y_MASK) ||
		    (wake & BCM_TCS_CMD_VOTE_X_MASK) < (inherited_wake & BCM_TCS_CMD_VOTE_X_MASK) ||
		    (wake & BCM_TCS_CMD_VOTE_Y_MASK) < (inherited_wake & BCM_TCS_CMD_VOTE_Y_MASK))
			return -EOPNOTSUPP;
	} else {
		return -EINVAL;
	}
	return 0;
}

static struct rsc_drv *native_bcm_controller(const struct device *dev)
{
	struct rsc_drv *drv;

	if (!dev || !dev->parent || dev->of_node ||
	    !device_property_read_bool(dev, "qcom,a14-native-icc") ||
	    !dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") ||
	    !dmi_match(DMI_BOARD_NAME, "UX3407RA"))
		return ERR_PTR(-EPERM);
	drv = dev_get_drvdata(dev->parent);
	if (!drv || !drv->inherited || drv->id != 2 || strcmp(drv->name, "apps_rsc"))
		return ERR_PTR(-ENODEV);
	return drv;
}

/* Reserve every member before publishing any new state. */
int rpmh_native_bcm_prepare(const struct device *dev,
			    const struct rpmh_native_bcm_state *states, u32 n)
{
	struct rsc_drv *drv = native_bcm_controller(dev);
	struct rpmh_ctrlr *ctrlr;
	struct cache_req *req, *reqs[RPMH_NATIVE_BCM_STATES_MAX] = {};
	bool allocated[RPMH_NATIVE_BCM_STATES_MAX] = {};
	int types[RPMH_NATIVE_BCM_STATES_MAX];
	unsigned long flags;
	u32 i, j;
	int ret;

	if (IS_ERR(drv))
		return PTR_ERR(drv);
	if (!states || !n || n > RPMH_NATIVE_BCM_STATES_MAX)
		return -EINVAL;
	for (i = 0; i < n; i++) {
		unsigned int slot;
		u32 inherited_sleep = 0, inherited_wake = 0;

		types[i] = native_bcm_type(states[i].addr);
		if (types[i] < 0)
			return types[i];
		for (j = 0; j < i; j++)
			if (states[j].addr == states[i].addr)
				return -EINVAL;
		if (!native_bcm_payload_valid(states[i].active, false))
			return -EINVAL;
		ret = rpmh_rsc_inherited_lookup(drv, SLEEP_TCS, states[i].addr,
						&slot, &inherited_sleep);
		if (ret && ret != -ENOENT)
			return ret;
		ret = rpmh_rsc_inherited_lookup(drv, WAKE_TCS, states[i].addr,
						&slot, &inherited_wake);
		if (ret && ret != -ENOENT)
			return ret;
		ret = native_bcm_validate_pair(types[i], states[i].sleep, states[i].wake,
					       inherited_sleep, inherited_wake);
		if (ret)
			return ret;
	}
	ctrlr = &drv->client;
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_for_each_entry(req, &ctrlr->cache, list) {
		if (native_bcm_owner(req) && req->bcm_device == dev && req->native_state_inflight) {
			ret = -EBUSY;
			goto out;
		}
	}
	for (i = 0; i < n; i++) {
		req = __find_req(ctrlr, states[i].addr);
		if (req) {
			if (req->native_state_owner != types[i] || req->bcm_device != dev ||
			    req->native_state_inflight) {
				ret = -EBUSY;
				goto out;
			}
		} else {
			req = kzalloc_obj(*req, GFP_ATOMIC);
			if (!req) {
				ret = -ENOMEM;
				goto out;
			}
			req->addr = states[i].addr;
			allocated[i] = true;
		}
		reqs[i] = req;
	}
	for (i = 0; i < n; i++) {
		req = reqs[i];
		if (allocated[i]) {
			list_add_tail(&req->list, &ctrlr->cache);
			allocated[i] = false;
		}
		req->native_state_owner = types[i];
		req->bcm_device = dev;
		req->bcm_sender = current;
		req->bcm_transfer_acked = false;
		req->native_state_inflight = true;
		req->active_accepted = false;
		req->active_val = states[i].active;
		req->sleep_val = states[i].sleep;
		req->wake_val = states[i].wake;
	}
	ctrlr->dirty = true;
	ret = 0;
out:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
	for (i = 0; i < n; i++)
		if (allocated[i])
			kfree(reqs[i]);
	return ret;
}

/* Publish the entire group only after every active command completed. */
int rpmh_native_bcm_complete(const struct device *dev, int result)
{
	struct rsc_drv *drv = native_bcm_controller(dev);
	struct rpmh_ctrlr *ctrlr;
	struct cache_req *req;
	unsigned long flags;
	unsigned int count = 0;
	int ret = result;

	if (IS_ERR(drv))
		return PTR_ERR(drv);
	ctrlr = &drv->client;
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_for_each_entry(req, &ctrlr->cache, list) {
		if (!native_bcm_owner(req) || req->bcm_device != dev || !req->native_state_inflight)
			continue;
		if (req->bcm_sender != current) {
			ret = -EPERM;
			goto out;
		}
		count++;
		if (!req->bcm_transfer_acked && !ret)
			ret = -ENODATA;
	}
	if (!count) {
		ret = -EINVAL;
		goto out;
	}
	list_for_each_entry(req, &ctrlr->cache, list) {
		if (!native_bcm_owner(req) || req->bcm_device != dev || !req->native_state_inflight)
			continue;
		req->native_state_inflight = false;
		req->bcm_sender = NULL;
		req->active_accepted = !ret;
	}
out:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
	return ret;
}

static int native_bcm_checked_begin(const struct device *dev,
				    const struct tcs_cmd *cmd, u32 n)
{
	struct rpmh_ctrlr *ctrlr;
	struct cache_req *req;
	unsigned long flags;
	u32 i, j;
	int ret = 0;

	if (!dev || !dev->parent || !dev_get_drvdata(dev->parent))
		return 0;
	ctrlr = get_rpmh_ctrlr(dev);
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	for (i = 0; i < n; i++) {
		req = __find_req(ctrlr, cmd[i].addr);
		if (!req || !native_bcm_owner(req))
			continue;
		if (!req->native_state_inflight || req->bcm_device != dev ||
		    req->bcm_sender != current || req->active_val != cmd[i].data ||
		    req->bcm_transfer_acked) {
			ret = -EBUSY;
			break;
		}
		for (j = 0; j < i; j++)
			if (cmd[j].addr == cmd[i].addr) {
				ret = -EINVAL;
				goto out;
			}
		ret++;
	}
out:
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
	return ret;
}

static void native_bcm_checked_end(const struct device *dev,
				   const struct tcs_cmd *cmd, u32 n, int result)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	struct cache_req *req;
	unsigned long flags;
	u32 i;

	if (result)
		return;
	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	for (i = 0; i < n; i++) {
		req = __find_req(ctrlr, cmd[i].addr);
		if (req && native_bcm_owner(req) && req->native_state_inflight &&
		    req->bcm_device == dev && req->bcm_sender == current &&
		    req->active_val == cmd[i].data)
			req->bcm_transfer_acked = true;
	}
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}

#endif

#endif

/**
 * __rpmh_write() - Cache and send the RPMH request.
 *
 * @dev: The device making the request
 * @state: Active/Sleep request type
 * @rpm_msg: The data that needs to be sent (cmds).
 *
 * Cache the RPMH request and send if the state is ACTIVE_ONLY.
 * SLEEP/WAKE_ONLY requests are not sent to the controller at
 * this time. Use rpmh_flush() to send them to the controller.
 *
 * Return: 0 on success, negative error code on failure.
 */
static int __rpmh_write(const struct device *dev, enum rpmh_state state,
			struct rpmh_request *rpm_msg)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	int ret = -EINVAL;
	struct cache_req *req;
	int i;

	if (rpm_msg->msg.is_read)
		goto send_data;

	/* Cache the request in our store and link the payload */
	for (i = 0; i < rpm_msg->msg.num_cmds; i++) {
		req = cache_rpm_request(ctrlr, state, &rpm_msg->msg.cmds[i]);
		if (IS_ERR(req))
			return PTR_ERR(req);
	}

send_data:
	if (state == RPMH_ACTIVE_ONLY_STATE) {
		ret = rpmh_rsc_send_data(ctrlr_to_drv(ctrlr), &rpm_msg->msg);
	} else {
		/* Clean up our call by spoofing tx_done */
		ret = 0;
		rpmh_tx_done(&rpm_msg->msg);
	}

	return ret;
}

static int __fill_rpmh_msg(struct rpmh_request *req, enum rpmh_state state,
		const struct tcs_cmd *cmd, u32 n, bool is_read)
{
	if (!cmd || !n || n > MAX_RPMH_PAYLOAD)
		return -EINVAL;

	memcpy(req->cmd, cmd, n * sizeof(*cmd));

	req->msg.state = state;
	req->msg.cmds = req->cmd;
	req->msg.num_cmds = n;
	req->msg.is_read = is_read;

	return 0;
}

/**
 * rpmh_read: Read a resource value
 *
 * @dev: The device making the request
 * @cmd: The payload having address of resource to read
 *
 * Reads the value for the resource address given in tcs_cmd->addr
 * and returns the tcs_cmd->data filled with same.
 *
 * Context: May sleep. Do not call from atomic contexts.
 *
 * Return: 0 on success, negative errno on failure
 */
static int rpmh_xfer_active_checked(const struct device *dev,
				    struct tcs_cmd *cmd, u32 n,
				    unsigned int timeout_ms, bool is_read);

int rpmh_read(const struct device *dev, struct tcs_cmd *cmd)
{
	DECLARE_COMPLETION_ONSTACK(compl);
	DEFINE_RPMH_MSG_ONSTACK(dev, RPMH_ACTIVE_ONLY_STATE, &compl, rpm_msg);
	int ret;

	if (dev && (device_property_read_bool(dev, "qcom,rpmh-checked-read") ||
		    device_property_read_bool(dev, "qcom,a14-native-icc")))
		return rpmh_xfer_active_checked(dev, cmd, 1, 1000, true);

	ret = __fill_rpmh_msg(&rpm_msg, RPMH_ACTIVE_ONLY_STATE, cmd, 1, true);
	if (ret)
		return ret;

	ret = __rpmh_write(dev, RPMH_ACTIVE_ONLY_STATE, &rpm_msg);
	if (ret)
		return ret;

	ret = wait_for_completion_timeout(&compl, RPMH_TIMEOUT_MS);
	cmd[0].data = rpm_msg.cmd[0].data;

	return (ret > 0) ? 0 : -ETIMEDOUT;
}
EXPORT_SYMBOL_GPL(rpmh_read);

/*
 * These audio rails are accessed in process context through the
 * Zenbook regulator bridge. Only retry an unsubmitted request.
 */
static bool rpmh_checked_retry_resource(const struct device *dev, u32 addr)
{
	const char *resources[MAX_RPMH_PAYLOAD];
	int i, count;
	u32 base;

	count = device_property_string_array_count(dev, "qcom,rpmh-checked-retry-resources");
	if (count <= 0 || count > ARRAY_SIZE(resources))
		return false;
	if (device_property_read_string_array(dev,
			"qcom,rpmh-checked-retry-resources", resources, count) != count)
		return false;
	for (i = 0; i < count; i++) {
		base = cmd_db_read_addr(resources[i]);
		if (base && (addr == base || (base <= U32_MAX - 4 && addr == base + 4)))
			return true;
	}
	return false;
}

static bool a14_audio_rail_access(const struct device *dev, u32 addr)
{
	static const char * const resources[] = { "smpj5", "smpc4", "ldob15", "ldob12", "bobb1" };
	unsigned int i;
	u32 base;

	if (strcmp(dev_name(dev), "qcom-rpmh-native-regulators") &&
	    strcmp(dev_name(dev), "qcom-rpmh-native-regulators.54") &&
	    strcmp(dev_name(dev), "qcom-rpmh-native-regulators.55"))
		return false;
	for (i = 0; i < ARRAY_SIZE(resources); i++) {
		base = cmd_db_read_addr(resources[i]);
		if (base && (addr == base || addr == base + 4))
			return true;
	}
	return false;
}

/**
 * rpmh_write_active_checked() - acknowledged active-only vote with try admission
 * @dev: registered client whose immediate parent is the bound RSC
 * @cmd: commands copied into request-owned storage
 * @n: number of commands
 * @timeout_ms: completion wait, 1 through 10000 milliseconds
 *
 * Does not update sleep/wake caches. The caller must retain the RSC binding.
 * A busy TCS returns -EBUSY without writes; no wake TCS is borrowed. Once
 * published, failed register programming or a timeout retains request memory
 * and the TCS until checked IRQ cleanup succeeds or reboot. Failure is not cancellation and
 * never authorizes another vote or a rollback. Success establishes controller
 * acknowledgment, not measured rail voltage or device readiness.
 */
static int rpmh_xfer_active_checked(const struct device *dev,
				    struct tcs_cmd *cmd, u32 n,
				    unsigned int timeout_ms, bool is_read)
{
	struct rpmh_checked_request *checked;
	struct rpmh_ctrlr *ctrlr;
	bool retained = false;
	unsigned long completed;
	int ret;

	if (!dev || !dev->parent || !dev_get_drvdata(dev->parent) ||
	    !cmd || !n || n > MAX_RPMH_PAYLOAD || !timeout_ms ||
	    timeout_ms > 10000 || (is_read && n != 1))
		return -EINVAL;
	might_sleep();
	checked = kzalloc_obj(*checked, GFP_KERNEL);
	if (!checked)
		return -ENOMEM;
	init_completion(&checked->done);
	refcount_set(&checked->refs, 2);
	checked->req.completion = &checked->done;
	checked->req.checked = checked;
	checked->req.msg.wait_for_compl = true;
	ret = __fill_rpmh_msg(&checked->req, RPMH_ACTIVE_ONLY_STATE, cmd, n, is_read);
	if (ret)
		goto unpublished;
	ctrlr = get_rpmh_ctrlr(dev);
	ret = rpmh_rsc_try_send_data_checked(ctrlr_to_drv(ctrlr),
					     &checked->req.msg, &retained);
	if (ret == -EBUSY && !retained && n == 1 &&
	    (device_property_present(dev, "qcom,rpmh-checked-retry-resources") ?
	     rpmh_checked_retry_resource(dev, cmd[0].addr) :
	     a14_audio_rail_access(dev, cmd[0].addr))) {
		unsigned long deadline = jiffies + msecs_to_jiffies(2000);

		do {
			msleep(20);
			ret = rpmh_rsc_try_send_data_checked(ctrlr_to_drv(ctrlr),
							    &checked->req.msg,
							    &retained);
		} while (ret == -EBUSY && !retained && time_before(jiffies, deadline));
		if (!ret)
			dev_info(dev, "A14 audio rail RPMh admission recovered: %#x\n",
				 cmd[0].addr);
		else if (ret == -EBUSY && !retained)
			dev_err(dev, "A14 audio rail RPMh admission stayed busy: %#x\n",
				cmd[0].addr);
	}
	if (!ret) {
		completed = wait_for_completion_timeout(&checked->done,
							msecs_to_jiffies(timeout_ms));
		ret = completed ? READ_ONCE(checked->result) : -ETIMEDOUT;
	}
	if (!ret && is_read)
		cmd->data = checked->req.cmd[0].data;
	if (!retained)
		rpmh_checked_put(checked);
	rpmh_checked_put(checked);
	return ret;

unpublished:
	rpmh_checked_put(checked);
	rpmh_checked_put(checked);
	return ret;
}
extern bool qcom_icc_native_camss_vote_active(void);

static bool a14_camera_voter(const struct device *dev)
{
	return dev && !strcmp(dev_name(dev), "bcm_voter.3407") &&
	       qcom_icc_native_camss_vote_active();
}

static bool a14_usb_repeater_voltage(const struct device *dev,
                                      const struct tcs_cmd *cmd, u32 n)
{
	u32 addr;

	if (!dev || n != 1 ||
	    strcmp(dev_name(dev), "qcom-rpmh-native-regulators"))
		return false;

	addr = cmd_db_read_addr("ldob14");
	return addr && cmd->addr == addr;
}

int rpmh_write_active_checked(const struct device *dev,
					   const struct tcs_cmd *cmd,
					   u32 n, unsigned int timeout_ms)
{
	struct tcs_cmd payload[MAX_RPMH_PAYLOAD];
	unsigned long deadline;
	bool usb;
	unsigned int retries = 0;
	int ret;
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
	int bcm;
#endif

	if (!cmd || !n || n > MAX_RPMH_PAYLOAD)
		return -EINVAL;
	memcpy(payload, cmd, n * sizeof(*cmd));
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
	bcm = native_bcm_checked_begin(dev, payload, n);
	if (bcm < 0)
		return bcm;
#endif

	ret = rpmh_xfer_active_checked(dev, payload, n, timeout_ms, false);
	if (ret != -EBUSY || !dmi_match(DMI_BOARD_NAME, "UX3407RA"))
		goto done;
	usb = a14_usb_repeater_voltage(dev, cmd, n);
	if (!usb && !a14_camera_voter(dev))
		goto done;

	/* Admission busy leaves the exact request unsubmitted. */
	deadline = jiffies + msecs_to_jiffies(usb ? 500 : 120);
	while (ret == -EBUSY && time_before(jiffies, deadline)) {
		msleep(usb ? 20 : 8);
		++retries;
		ret = rpmh_xfer_active_checked(dev, payload, n, timeout_ms, false);
	}
	if (!ret)
		dev_info(dev, "A14 %s RPMh admission recovered after %u retries\n",
			 usb ? "USB L14B" : "camera", retries);

done:
#if IS_BUILTIN(CONFIG_QCOM_RPMH) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
	if (bcm > 0)
		native_bcm_checked_end(dev, payload, n, ret);
#endif
	return ret;
}

EXPORT_SYMBOL_GPL(rpmh_write_active_checked);

/**
 * rpmh_write_async: Write a set of RPMH commands
 *
 * @dev: The device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The number of elements in payload
 *
 * Write a set of RPMH commands, the order of commands is maintained
 * and will be sent as a single shot.
 *
 * Return: 0 on success, negative error code on failure.
 */
int rpmh_write_async(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 n)
{
	struct rpmh_request *rpm_msg;
	int ret;

	rpm_msg = kzalloc_obj(*rpm_msg, GFP_ATOMIC);
	if (!rpm_msg)
		return -ENOMEM;
	rpm_msg->needs_free = true;

	ret = __fill_rpmh_msg(rpm_msg, state, cmd, n, false);
	if (ret) {
		kfree(rpm_msg);
		return ret;
	}

	ret = __rpmh_write(dev, state, rpm_msg);
	if (ret)
		kfree(rpm_msg);
	return ret;
}
EXPORT_SYMBOL_GPL(rpmh_write_async);

/**
 * rpmh_write() - Write a set of RPMH commands and block until response
 *
 * @dev: The device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The number of elements in @cmd
 *
 * May sleep. Do not call from atomic contexts.
 *
 * Return: 0 on success, negative error code on failure.
 */
int rpmh_write(const struct device *dev, enum rpmh_state state,
	       const struct tcs_cmd *cmd, u32 n)
{
	DECLARE_COMPLETION_ONSTACK(compl);
	DEFINE_RPMH_MSG_ONSTACK(dev, state, &compl, rpm_msg);
	int ret;

	ret = __fill_rpmh_msg(&rpm_msg, state, cmd, n, false);
	if (ret)
		return ret;

	ret = __rpmh_write(dev, state, &rpm_msg);
	if (ret)
		return ret;

	ret = wait_for_completion_timeout(&compl, RPMH_TIMEOUT_MS);
	WARN_ON(!ret);
	return (ret > 0) ? 0 : -ETIMEDOUT;
}
EXPORT_SYMBOL_GPL(rpmh_write);

static void cache_batch(struct rpmh_ctrlr *ctrlr, struct batch_cache_req *req)
{
	unsigned long flags;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_add_tail(&req->list, &ctrlr->batch_cache);
	ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}

static int flush_batch(struct rpmh_ctrlr *ctrlr)
{
	struct batch_cache_req *req;
	const struct rpmh_request *rpm_msg;
	int ret = 0;
	int i;

	/* Send Sleep/Wake requests to the controller, expect no response */
	list_for_each_entry(req, &ctrlr->batch_cache, list) {
		for (i = 0; i < req->count; i++) {
			rpm_msg = req->rpm_msgs + i;
			ret = rpmh_rsc_write_ctrl_data(ctrlr_to_drv(ctrlr),
						       &rpm_msg->msg);
			if (ret)
				return ret;
		}
	}

	return 0;
}

/**
 * rpmh_write_batch() - Write multiple sets of RPMH commands and wait for the
 * batch to finish.
 *
 * @dev: the device making the request
 * @state: Active/sleep set
 * @cmd: The payload data
 * @n: The array of count of elements in each batch, 0 terminated.
 *
 * If the request state is ACTIVE_ONLY, the requests are sent to the
 * controller immediately and the function waits until all commands are
 * complete. If the state is SLEEP or WAKE_ONLY, the requests are cached
 * and the function returns immediately; they are sent to the controller
 * later by rpmh_flush().
 *
 * May sleep. Do not call from atomic contexts for ACTIVE_ONLY requests.
 *
 * Return: 0 on success, negative error code on failure.
 */
int rpmh_write_batch(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 *n)
{
	struct batch_cache_req *req;
	struct rpmh_request *rpm_msgs;
	struct completion *compls;
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	unsigned long time_left;
	int count = 0;
	int ret, i;
	void *ptr;

	if (!cmd || !n)
		return -EINVAL;

	while (n[count] > 0)
		count++;
	if (!count)
		return -EINVAL;

	ptr = kzalloc(sizeof(*req) +
		      count * (sizeof(req->rpm_msgs[0]) + sizeof(*compls)),
		      GFP_ATOMIC);
	if (!ptr)
		return -ENOMEM;

	req = ptr;
	compls = ptr + sizeof(*req) + count * sizeof(*rpm_msgs);

	req->count = count;
	rpm_msgs = req->rpm_msgs;

	for (i = 0; i < count; i++) {
		ret = __fill_rpmh_msg(rpm_msgs + i, state, cmd, n[i], false);
		if (ret)
			goto exit;
		cmd += n[i];
	}

	if (state != RPMH_ACTIVE_ONLY_STATE) {
		cache_batch(ctrlr, req);
		return 0;
	}

	for (i = 0; i < count; i++) {
		struct completion *compl = &compls[i];

		init_completion(compl);
		rpm_msgs[i].completion = compl;
		ret = rpmh_rsc_send_data(ctrlr_to_drv(ctrlr), &rpm_msgs[i].msg);
		if (ret) {
			pr_err("Error(%d) sending RPMH message addr=%#x\n",
			       ret, rpm_msgs[i].msg.cmds[0].addr);
			break;
		}
	}

	time_left = RPMH_TIMEOUT_MS;
	while (i--) {
		time_left = wait_for_completion_timeout(&compls[i], time_left);
		if (!time_left) {
			/*
			 * Better hope they never finish because they'll signal
			 * the completion that we're going to free once
			 * we've returned from this function.
			 */
			WARN_ON(1);
			ret = -ETIMEDOUT;
			goto exit;
		}
	}

exit:
	kfree(ptr);

	return ret;
}
EXPORT_SYMBOL_GPL(rpmh_write_batch);

static bool is_req_valid(struct rpmh_ctrlr *ctrlr, struct cache_req *req)
{
	struct rsc_drv *drv = ctrlr_to_drv(ctrlr);
	unsigned int slot;
	u32 data;

	if (req->sleep_val == UINT_MAX || req->wake_val == UINT_MAX)
		return false;
	/* Explicit native pairs are independent state requests, even
	 * when all three values coincide.
	 */
	if (req->native_state_owner)
		return req->active_accepted && !req->native_state_inflight;
	if (req->sleep_val != req->wake_val)
		return true;
	/* Equal explicit votes still replace an inherited command for this address. */
	return rpmh_rsc_inherited_lookup(drv, SLEEP_TCS, req->addr, &slot, &data) != -ENOENT ||
	       rpmh_rsc_inherited_lookup(drv, WAKE_TCS, req->addr, &slot, &data) != -ENOENT;
}

#if IS_BUILTIN(CONFIG_QCOM_RPMH)
int rpmh_native_inherited_state(const struct device *dev, u32 addr,
				enum rpmh_state state, u32 *data)
{
	struct rsc_drv *drv;
	unsigned int slot;
	int type;

	if (!dev || !dev->parent || !data || !addr || dev->of_node ||
	    !dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") ||
	    !dmi_match(DMI_BOARD_NAME, "UX3407RA") ||
	    (!device_property_read_bool(dev, "qcom,a14-native-icc") &&
	     !device_property_read_bool(dev, "qcom,a14-acpi-x1e80100-passive")))
		return -EINVAL;
	if (state == RPMH_SLEEP_STATE)
		type = SLEEP_TCS;
	else if (state == RPMH_WAKE_ONLY_STATE)
		type = WAKE_TCS;
	else
		return -EINVAL;
	drv = dev_get_drvdata(dev->parent);
	if (!drv || !drv->inherited || drv->id != 2 || strcmp(drv->name, "apps_rsc"))
		return -ENODATA;
	return rpmh_rsc_inherited_lookup(drv, type, addr, &slot, data);
}
#endif

int rpmh_get_inherited_votes(const struct device *dev, u32 addr,
			     u32 *sleep, u32 *wake)
{
	struct rsc_drv *drv;
	unsigned int slot;
	int ret;

	if (!dev || !dev->parent || !sleep || !wake)
		return -EINVAL;
	drv = dev_get_drvdata(dev->parent);
	if (!drv)
		return -ENODEV;
	ret = rpmh_rsc_inherited_lookup(drv, SLEEP_TCS, addr, &slot, sleep);
	if (ret)
		return ret;
	return rpmh_rsc_inherited_lookup(drv, WAKE_TCS, addr, &slot, wake);
}
EXPORT_SYMBOL_GPL(rpmh_get_inherited_votes);

static int send_single(struct rpmh_ctrlr *ctrlr, enum rpmh_state state,
		       u32 addr, u32 data)
{
	DEFINE_RPMH_MSG_ONSTACK(NULL, state, NULL, rpm_msg);

	/* Wake sets are always complete and sleep sets are not */
	rpm_msg.msg.wait_for_compl = (state == RPMH_WAKE_ONLY_STATE);
	rpm_msg.cmd[0].addr = addr;
	rpm_msg.cmd[0].data = data;
	rpm_msg.msg.num_cmds = 1;

	return rpmh_rsc_write_ctrl_data(ctrlr_to_drv(ctrlr), &rpm_msg.msg);
}

/**
 * rpmh_flush() - Flushes the buffered sleep and wake sets to TCSes
 *
 * @ctrlr: Controller making request to flush cached data
 *
 * Return:
 * * 0          - Success
 * * Error code - Otherwise
 */
int rpmh_flush(struct rpmh_ctrlr *ctrlr)
{
	struct cache_req *p;
	int ret = 0;

	lockdep_assert_irqs_disabled();

	/*
	 * Currently rpmh_flush() is only called when we think we're running
	 * on the last processor.  If the lock is busy it means another
	 * processor is up and it's better to abort than spin.
	 */
	if (!spin_trylock(&ctrlr->cache_lock))
		return -EBUSY;

	/* Never arm sleep using an unacknowledged native ARC request. */
	list_for_each_entry(p, &ctrlr->cache, list)
		if (p->native_state_owner &&
		    (!p->active_accepted || p->native_state_inflight)) {
			ret = -EBUSY;
			goto exit;
		}

	if (!ctrlr->dirty) {
		pr_debug("Skipping flush, TCS has latest data.\n");
		goto write_next_wakeup;
	}

	/* Invalidate the TCSes first to avoid stale data */
	ret = rpmh_rsc_invalidate(ctrlr_to_drv(ctrlr));
	if (ret)
		goto exit;

	/* First flush the cached batch requests */
	ret = flush_batch(ctrlr);
	if (ret)
		goto exit;

	list_for_each_entry(p, &ctrlr->cache, list) {
		if (!is_req_valid(ctrlr, p)) {
			pr_debug("%s: skipping RPMH req: a:%#x s:%#x w:%#x",
				 __func__, p->addr, p->sleep_val, p->wake_val);
			continue;
		}
		ret = send_single(ctrlr, RPMH_SLEEP_STATE, p->addr,
				  p->sleep_val);
		if (ret)
			goto exit;
		ret = send_single(ctrlr, RPMH_WAKE_ONLY_STATE, p->addr,
				  p->wake_val);
		if (ret)
			goto exit;
	}

	ctrlr->dirty = false;

write_next_wakeup:
	rpmh_rsc_write_next_wakeup(ctrlr_to_drv(ctrlr));
exit:
	spin_unlock(&ctrlr->cache_lock);
	return ret;
}

/**
 * rpmh_invalidate() - Invalidate sleep and wake sets in batch_cache
 *
 * @dev: The device making the request
 *
 * Invalidate the sleep and wake values in batch_cache.
 */
void rpmh_invalidate(const struct device *dev)
{
	struct rpmh_ctrlr *ctrlr = get_rpmh_ctrlr(dev);
	struct batch_cache_req *req, *tmp;
	unsigned long flags;

	spin_lock_irqsave(&ctrlr->cache_lock, flags);
	list_for_each_entry_safe(req, tmp, &ctrlr->batch_cache, list)
		kfree(req);
	INIT_LIST_HEAD(&ctrlr->batch_cache);
	ctrlr->dirty = true;
	spin_unlock_irqrestore(&ctrlr->cache_lock, flags);
}
EXPORT_SYMBOL_GPL(rpmh_invalidate);
