// SPDX-License-Identifier: GPL-2.0-only
#include <linux/auxiliary_bus.h>
#include <linux/completion.h>
#include <linux/dmi.h>
#include <linux/module.h>
#include <linux/pm_wakeup.h>
#include <linux/rtc.h>
#include <linux/slab.h>
#include <linux/soc/qcom/pdr.h>
#include <linux/soc/qcom/pmic_glink.h>
#include <linux/workqueue.h>
#include <linux/timekeeping.h>

#define TAD_OWNER 0x8010
#define TAD_GWS 0x60
#define TAD_CWS 0x61
#define TAD_STV 0x63
#define TAD_TIP 0x64
#define TAD_TIV 0x65
#define TAD_DISABLED U32_MAX

struct tad_packet {
	struct pmic_glink_hdr hdr;
	__le32 id, value;
};

struct tad_state {
	u32 remaining[2], status[2], policy[2];
};

struct a14_tad {
	struct device *dev;
	struct rtc_device *rtc, *primary;
	struct pmic_glink_client *client;
	struct completion ack;
	spinlock_t lock;
	bool up, pending, online, owned, expired;
	bool timed_out;
	u32 opcode, value, generation, armed_generation;
	int error;
	time64_t deadline;
	struct delayed_work poll;
};

static void tad_receive(const void *data, size_t len, void *priv)
{
	struct a14_tad *t = priv;
	const struct tad_packet *p = data;
	unsigned long flags;

	if (len < sizeof(p->hdr) || le32_to_cpu(p->hdr.owner) != TAD_OWNER ||
	    le32_to_cpu(p->hdr.type) != PMIC_GLINK_REQ_RESP)
		return;
	spin_lock_irqsave(&t->lock, flags);
	if (t->pending && t->opcode == le32_to_cpu(p->hdr.opcode)) {
		if (len != offsetof(struct tad_packet, value))
			t->error = -EPROTO;
		else {
			t->value = le32_to_cpu(p->id);
			t->error = 0;
		}
		t->pending = false;
		complete(&t->ack);
	} else if (t->timed_out && t->opcode == le32_to_cpu(p->hdr.opcode)) {
		t->timed_out = false;
	}
	spin_unlock_irqrestore(&t->lock, flags);
}

static void tad_service(void *priv, int state)
{
	struct a14_tad *t = priv;
	unsigned long flags;

	spin_lock_irqsave(&t->lock, flags);
	t->up = state == SERVREG_SERVICE_STATE_UP;
	if (!t->up) {
		t->generation++;
		t->timed_out = false;
		if (t->pending) {
			t->error = -ECONNRESET;
			t->pending = false;
			complete(&t->ack);
		}
	}
	spin_unlock_irqrestore(&t->lock, flags);
}

/* RTC core ops_lock serializes all requests after registration. */
static int tad_xfer(struct a14_tad *t, u32 op, u32 id, u32 arg, u32 *out)
{
	struct tad_packet p = {
		.hdr.owner = cpu_to_le32(TAD_OWNER),
		.hdr.type = cpu_to_le32(PMIC_GLINK_REQ_RESP),
		.hdr.opcode = cpu_to_le32(op),
		.id = cpu_to_le32(id), .value = cpu_to_le32(arg),
	};
	unsigned long flags;
	int ret;
	bool completed;

	if (id > 1 || (op != TAD_GWS && op != TAD_CWS && op != TAD_STV &&
	    op != TAD_TIP && op != TAD_TIV))
		return -EINVAL;
	spin_lock_irqsave(&t->lock, flags);
	if (!t->up || t->timed_out || t->pending) {
		ret = !t->up ? -ECONNRESET : -EAGAIN;
		spin_unlock_irqrestore(&t->lock, flags);
		return ret;
	}
	reinit_completion(&t->ack);
	t->pending = true;
	t->opcode = op;
	t->value = U32_MAX;
	t->error = 0;
	spin_unlock_irqrestore(&t->lock, flags);
	ret = pmic_glink_send(t->client, &p, op == TAD_STV ? sizeof(p) : offsetof(struct tad_packet, value));
	if (ret) {
		spin_lock_irqsave(&t->lock, flags);
		t->pending = false;
		spin_unlock_irqrestore(&t->lock, flags);
		return ret;
	}
	completed = wait_for_completion_timeout(&t->ack, HZ);
	spin_lock_irqsave(&t->lock, flags);
	if (!completed && t->pending) {
		t->error = -ETIMEDOUT;
		t->timed_out = true;
	}
	t->pending = false;
	ret = t->error;
	if (!ret)
		*out = t->value;
	spin_unlock_irqrestore(&t->lock, flags);
	if (ret)
		return ret;
	dev_dbg(t->dev, "TAD op=%#x id=%u arg=%#x response=%#x\n", op, id, arg, *out);
	return 0;
}

static int tad_get_state(struct a14_tad *t, struct tad_state *s)
{
	int i, ret;

	for (i = 0; i < 2; i++) {
		ret = tad_xfer(t, TAD_TIV, i, 0, &s->remaining[i]);
		if (ret)
			return ret;
		ret = tad_xfer(t, TAD_GWS, i, 0, &s->status[i]);
		if (ret)
			return ret;
		if (s->status[i] & ~3U)
			return -EPROTO;
		ret = tad_xfer(t, TAD_TIP, i, 0, &s->policy[i]);
		if (ret)
			return ret;
	}
	return 0;
}

static bool tad_idle(const struct tad_state *s)
{
	return s->remaining[0] == TAD_DISABLED && s->remaining[1] == TAD_DISABLED &&
	       !s->status[0] && !s->status[1];
}

static int tad_write(struct a14_tad *t, u32 op, u32 id, u32 value)
{
	u32 result;
	int ret = tad_xfer(t, op, id, value, &result);

	if (ret)
		return ret;
	if (result) {
		dev_err(t->dev, "TAD write %#x timer %u rejected: %#x\n", op, id, result);
		return -EIO;
	}
	return 0;
}

static int tad_cancel(struct a14_tad *t)
{
	struct tad_state s;
	int ret = 0, err, i;

	if (!t->owned)
		return 0;
	if (READ_ONCE(t->generation) != t->armed_generation) {
		dev_err(t->dev, "A14 TAD: firmware restarted; previous alarm ownership uncertain\n");
		return -ESTALE;
	}
	for (i = 0; i < 2; i++) {
		err = tad_write(t, TAD_STV, i, TAD_DISABLED);
		if (err && !ret)
			ret = err;
		if (!err) {
			err = tad_write(t, TAD_CWS, i, 0);
			if (err && !ret)
				ret = err;
		}
	}
	err = tad_get_state(t, &s);
	if (!ret && err)
		ret = err;
	if (!ret && !tad_idle(&s))
		ret = -EIO;
	if (!ret) {
		t->owned = false;
		dev_info(t->dev, "A14 TAD: both timers disabled and cleared\n");
	} else {
		dev_err(t->dev, "A14 TAD: alarm cleanup unverified: %d\n", ret);
	}
	return ret;
}

static struct rtc_device *primary_rtc(void)
{
	struct rtc_device *r = rtc_class_open("rtc0");

	if (r && (!r->dev.parent || !r->dev.parent->driver ||
	    strcmp(r->dev.parent->driver->name, "rtc-pm8xxx") ||
	    strncmp(dev_name(r->dev.parent), "a14-pmk8550-rtc.", 16))) {
		rtc_class_close(r);
		r = NULL;
	}
	return r;
}

static int tad_read_time(struct device *dev, struct rtc_time *tm)
{
	struct a14_tad *t = dev_get_drvdata(dev);

	return t->primary ? rtc_read_time(t->primary, tm) : -ENODEV;
}

static int tad_set_time(struct device *dev, struct rtc_time *tm)
{
	struct a14_tad *t = dev_get_drvdata(dev);
	
	if (!t->online || t->owned)
		return -EBUSY;
	return t->primary ? rtc_set_time(t->primary, tm) : -ENODEV;
}

static int tad_program(struct a14_tad *t, time64_t deadline)
{
	struct tad_state s;
	struct rtc_time tm;
	time64_t delay;
	int ret, i;

	if (!t->online)
		return -ENODEV;
	ret = tad_cancel(t);
	if (ret)
		return ret;
	ret = tad_get_state(t, &s);
	if (ret)
		return ret;
	if (!tad_idle(&s))
		return -EBUSY;
	/* TIP is independent of whether the timer is running. */
	ret = tad_read_time(t->dev, &tm);
	if (ret)
		return ret;
	delay = deadline - rtc_tm_to_time64(&tm);
	if (delay <= 0 || delay > S32_MAX)
		return -ETIME;
	t->deadline = deadline;
	t->armed_generation = READ_ONCE(t->generation);
	t->owned = true;
	t->expired = false;
	for (i = 0; i < 2; i++) {
		ret = tad_write(t, TAD_STV, i, (u32)delay);
		if (ret)
			goto fail;
	}
	ret = tad_get_state(t, &s);
	if (ret)
		goto fail;
	for (i = 0; i < 2; i++) {
		if (s.remaining[i] == TAD_DISABLED ||
		    s.remaining[i] > (u32)delay || s.remaining[i] + 2ULL < (u32)delay ||
		    s.status[i]) {
			ret = -EIO;
			goto fail;
		}
	}
	dev_info(t->dev, "A14 TAD: alarm programmed %lld seconds; AC=%u DC=%u\n",
		 (long long)delay, s.remaining[0], s.remaining[1]);
	mod_delayed_work(system_freezable_wq, &t->poll, HZ);
	return 0;
fail:
	if (tad_cancel(t))
		dev_err(t->dev, "A14 TAD: failed to verify rollback\n");
	return ret;
}

static int tad_read_alarm(struct device *dev, struct rtc_wkalrm *alarm)
{
	struct a14_tad *t = dev_get_drvdata(dev);
	struct tad_state s;
	struct rtc_time tm;
	time64_t when;
	u32 remain;
	int ret;

	if (!t->online)
		return -ENODEV;
	ret = tad_get_state(t, &s);
	if (ret)
		return ret;
	ret = tad_read_time(dev, &tm);
	if (ret)
		return ret;
	when = rtc_tm_to_time64(&tm);
	remain = min(s.remaining[0], s.remaining[1]);
	alarm->enabled = remain != TAD_DISABLED;
	alarm->pending = !!(s.status[0] | s.status[1]) || t->expired;
	if (t->deadline && (t->owned || !alarm->enabled))
		when = t->deadline;
	else if (alarm->enabled)
		when += remain;
	if (when < 0 || when > U32_MAX)
		return -ERANGE;
	rtc_time64_to_tm(when, &alarm->time);
	return 0;
}

static int tad_set_alarm(struct device *dev, struct rtc_wkalrm *alarm)
{
	struct a14_tad *t = dev_get_drvdata(dev);

	if (!t->online)
		return -ENODEV;
	if (!alarm->enabled)
		return tad_cancel(t);
	return tad_program(t, rtc_tm_to_time64(&alarm->time));
}

static int tad_irq_enable(struct device *dev, unsigned int enabled)
{
	struct a14_tad *t = dev_get_drvdata(dev);

	if (!t->online)
		return -ENODEV;
	if (!enabled)
		return tad_cancel(t);
	if (t->owned)
		return 0;
	if (!t->deadline)
		return -EINVAL;
	return tad_program(t, t->deadline);
}

static const struct rtc_class_ops tad_ops = {
	.read_time = tad_read_time, .set_time = tad_set_time,
	.read_alarm = tad_read_alarm, .set_alarm = tad_set_alarm,
	.alarm_irq_enable = tad_irq_enable,
};

static void tad_poll(struct work_struct *work)
{
	struct a14_tad *t = container_of(to_delayed_work(work), struct a14_tad, poll);
	struct tad_state s;
	struct rtc_time tm;
	bool fire = false;
	int ret;

	rtc_lock(t->rtc);
	if (!t->online || !t->owned)
		goto out;
	if (READ_ONCE(t->generation) != t->armed_generation) {
		dev_err(t->dev, "A14 TAD: firmware restart interrupted alarm; expiry unverified\n");
		goto out;
	}
	ret = tad_get_state(t, &s);
	if (!ret && !tad_read_time(t->dev, &tm) && rtc_tm_to_time64(&tm) >= t->deadline &&
	    ((s.status[0] | s.status[1]) & 1 ||
	     ((s.remaining[0] == 0 || s.remaining[0] == TAD_DISABLED) &&
	      (s.remaining[1] == 0 || s.remaining[1] == TAD_DISABLED)))) {
		dev_info(t->dev, "A14 TAD: %s AC=%#x DC=%#x remaining=%#x/%#x\n",
			 ((s.status[0] | s.status[1]) & 1) ? "firmware expiry status" : "countdown ended (inferred expiry)",
			 s.status[0], s.status[1], s.remaining[0], s.remaining[1]);
		t->expired = true;
		fire = true;
		/* RTC core will disable or reprogram the timer after IRQ delivery. */
	} else if (ktime_get_real_seconds() <= t->deadline + 30) {
		mod_delayed_work(system_freezable_wq, &t->poll, HZ);
	} else {
		dev_err(t->dev, "A14 TAD: deadline passed without confirmed timer completion (%d)\n", ret);
	}
out:
	rtc_unlock(t->rtc);
	if (fire)
		rtc_update_irq(t->rtc, 1, RTC_IRQF | RTC_AF);
}

static void tad_release_primary(void *data)
{
	struct a14_tad *t = data;

	rtc_class_close(t->primary);
}

static int tad_probe(struct auxiliary_device *adev, const struct auxiliary_device_id *id)
{
	struct device *dev = &adev->dev;
	struct a14_tad *t;
	struct rtc_device *r;
	struct tad_state s;
	int ret;

	if (!dmi_match(DMI_BOARD_NAME, "UX3407RA"))
		return -ENODEV;
	r = primary_rtc();
	if (!r)
		return -EPROBE_DEFER;
	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t) {
		rtc_class_close(r);
		return -ENOMEM;
	}
	t->primary = r;
	ret = devm_add_action_or_reset(dev, tad_release_primary, t);
	if (ret)
		return ret;
	t->dev = dev;
	spin_lock_init(&t->lock);
	init_completion(&t->ack);
	INIT_DELAYED_WORK(&t->poll, tad_poll);
	dev_set_drvdata(dev, t);
	t->client = devm_pmic_glink_client_alloc(dev, TAD_OWNER, tad_receive, tad_service, t);
	if (IS_ERR(t->client)) {
		return PTR_ERR(t->client);
	}
	pmic_glink_client_register(t->client);
	ret = tad_get_state(t, &s);
	if (ret)
		goto fail;
	dev_info(dev, "A14 TAD: AC remaining=%#x status=%#x policy=%#x; DC remaining=%#x status=%#x policy=%#x\n",
		 s.remaining[0], s.status[0], s.policy[0], s.remaining[1], s.status[1], s.policy[1]);
	if (!tad_idle(&s)) {
		ret = -EBUSY;
		goto fail;
	}
	t->rtc = devm_rtc_allocate_device(dev);
	if (IS_ERR(t->rtc)) {
		ret = PTR_ERR(t->rtc);
		goto fail;
	}
	t->rtc->ops = &tad_ops;
	t->rtc->range_min = 0;
	t->rtc->range_max = U32_MAX;
	clear_bit(RTC_FEATURE_UPDATE_INTERRUPT, t->rtc->features);
	ret = devm_device_init_wakeup(dev);
	if (ret)
		goto fail;
	t->online = true;
	ret = devm_rtc_register_device(t->rtc);
	if (ret)
		goto fail;
	dev_info(dev, "A14 TAD: native RTC alarm device %s registered\n", dev_name(&t->rtc->dev));
	return 0;
fail:
	t->online = false;
	pmic_glink_client_unregister(t->client);
	return dev_err_probe(dev, ret == -ECONNRESET ? -EPROBE_DEFER : ret,
			     "A14 TAD: qualification failed\n");
}

static void tad_remove(struct auxiliary_device *adev)
{
	struct a14_tad *t = dev_get_drvdata(&adev->dev);

	rtc_lock(t->rtc);
	t->online = false;
	tad_cancel(t);
	rtc_unlock(t->rtc);
	cancel_delayed_work_sync(&t->poll);
	pmic_glink_client_unregister(t->client);
}

static const struct auxiliary_device_id tad_ids[] = {
	{ .name = "pmic_glink.rtc-glink" }, {}
};
MODULE_DEVICE_TABLE(auxiliary, tad_ids);
static struct auxiliary_driver tad_driver = {
	.name = "a14_tad_alarm", .id_table = tad_ids,
	.probe = tad_probe, .remove = tad_remove,
};
module_auxiliary_driver(tad_driver);
MODULE_LICENSE("GPL");
MODULE_VERSION("a14-tad-v2");
MODULE_DESCRIPTION("ASUS A14 ACPI TAD firmware RTC alarm transport");
