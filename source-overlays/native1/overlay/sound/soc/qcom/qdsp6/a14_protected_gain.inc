/* SPDX-License-Identifier: GPL-2.0-only */
#define A14_GAIN_STEPS 96
#define A14_GAIN_LEASE_MS 5000

static int a14_gain_applied;
static bool a14_gain_fault, a14_gain_verified, a14_gain_stopping;
static unsigned long a14_gain_deadline;
static void a14_gain_expire(struct work_struct *work);
static DECLARE_DELAYED_WORK(a14_gain_work, a14_gain_expire);
static const u32 a14_gain_q27[A14_GAIN_STEPS + 1] = {
	0x08000000, 0x080eca29, 0x081dafaa, 0x082cb0b5, 0x083bcd7c, 0x084b0634,
	0x085a5b10, 0x0869cc44, 0x08795a04, 0x08890486, 0x0898cbfd, 0x08a8b0a1,
	0x08b8b2a6, 0x08c8d243, 0x08d90faf, 0x08e96b21, 0x08f9e4d0, 0x090a7cf4,
	0x091b33c6, 0x092c097f, 0x093cfe56, 0x094e1287, 0x095f464b, 0x097099dc,
	0x09820d75, 0x0993a151, 0x09a555ac, 0x09b72ac3, 0x09c920d0, 0x09db3813,
	0x09ed70c7, 0x09ffcb2b, 0x0a12477c, 0x0a24e5fb, 0x0a37a6e5, 0x0a4a8a7b,
	0x0a5d90fd, 0x0a70baaa, 0x0a8407c5, 0x0a97788f, 0x0aab0d49, 0x0abec636,
	0x0ad2a399, 0x0ae6a5b6, 0x0afaccd0, 0x0b0f192c, 0x0b238b0e, 0x0b3822bc,
	0x0b4ce07c, 0x0b61c494, 0x0b76cf4b, 0x0b8c00e9, 0x0ba159b5, 0x0bb6d9f8,
	0x0bcc81fb, 0x0be25207, 0x0bf84a66, 0x0c0e6b63, 0x0c24b54a, 0x0c3b2864,
	0x0c51c500, 0x0c688b68, 0x0c7f7bec, 0x0c9696d8, 0x0caddc7b, 0x0cc54d25,
	0x0cdce923, 0x0cf4b0c7, 0x0d0ca462, 0x0d24c444, 0x0d3d10bf, 0x0d558a27,
	0x0d6e30cd, 0x0d870506, 0x0da00726, 0x0db93781, 0x0dd2966d, 0x0dec2441,
	0x0e05e153, 0x0e1fcdfa, 0x0e39ea8e, 0x0e543768, 0x0e6eb4e1, 0x0e896354,
	0x0ea44319, 0x0ebf548e, 0x0eda980d, 0x0ef60df3, 0x0f11b69d, 0x0f2d926a,
	0x0f49a1b7, 0x0f65e4e4, 0x0f825c50, 0x0f9f085d, 0x0fbbe96c, 0x0fd8ffde,
	0x0ff64c17,
};

static bool a14_gain_ready(void)
{
	struct audioreach_graph *g = a14_speaker_eq_graph;

	return !a14_gain_stopping && !a14_gain_fault &&
		g && g->id == 105 && READ_ONCE(g->start_count) > 0 &&
		g == a14_speaker_sal_graph && a14_speaker_boost_applied_db == 0 &&
		audioreach_a14_eq_kind(a14_speaker_eq_cfg,
				      sizeof(a14_speaker_eq_cfg)) == 0 &&
		(a14_speaker_sal_mode_applied == 1 ||
		 a14_speaker_sal_mode_applied == 2) &&
		audioreach_a14_speaker_calibrated();
}

static int a14_gain_write_checked(struct audioreach_graph *g, int step)
{
	u32 want = a14_gain_q27[step], got = want;
	int ret;

	ret = q6apm_a14_pregain_cmd(g->apm, true, &got);
	if (ret)
		return ret;
	ret = q6apm_a14_pregain_cmd(g->apm, false, &got);
	return ret ?: (got == want ? 0 : -EIO);
}

static int a14_gain_zero_locked(void)
{
	int ret;

	a14_gain_deadline = 0;
	cancel_delayed_work(&a14_gain_work);
	if (!a14_gain_applied)
		return 0;
	if (!a14_speaker_eq_graph || a14_gain_stopping)
		return -ENODEV;
	ret = a14_gain_write_checked(a14_speaker_eq_graph, 0);
	if (ret) {
		a14_gain_applied = -1;
		a14_gain_fault = true;
		a14_gain_verified = false;
		dev_err(a14_speaker_eq_graph->apm->dev,
			"A14 DSP gain unity restore unconfirmed: %d\n", ret);
		return ret;
	}
	a14_gain_applied = 0;
	a14_gain_verified = true;
	return 0;
}

static void a14_gain_expire(struct work_struct *work)
{
	guard(mutex)(&a14_speaker_eq_lock);
	if (!a14_gain_deadline || a14_gain_stopping)
		return;
	if (time_before(jiffies, a14_gain_deadline)) {
		mod_delayed_work(system_wq, &a14_gain_work,
				 a14_gain_deadline - jiffies);
		return;
	}
	a14_gain_zero_locked();
}

int audioreach_a14_gain_set(long q4)
{
	u32 got;
	int ret, old;

	if (q4 < 0 || q4 > A14_GAIN_STEPS)
		return -ERANGE;
	guard(mutex)(&a14_speaker_eq_lock);
	old = a14_gain_applied;
	if (!q4) {
		ret = a14_gain_zero_locked();
		return ret ?: (old != 0);
	}
	if (!a14_gain_ready())
		return -EBUSY;
	if (!a14_gain_verified) {
		ret = q6apm_a14_pregain_cmd(a14_speaker_eq_graph->apm,
					    false, &got);
		if (ret) {
			a14_gain_fault = true;
			return ret;
		}
		if (got != a14_gain_q27[0]) {
			a14_gain_applied = -1;
			a14_gain_fault = true;
			a14_gain_zero_locked();
			return -EIO;
		}
		a14_gain_verified = true;
	}
	if (old != q4) {
		ret = a14_gain_write_checked(a14_speaker_eq_graph, q4);
		if (ret) {
			a14_gain_applied = -1;
			a14_gain_fault = true;
			a14_gain_zero_locked();
			return ret;
		}
		a14_gain_applied = q4;
	}
	a14_gain_deadline = jiffies + msecs_to_jiffies(A14_GAIN_LEASE_MS);
	mod_delayed_work(system_wq, &a14_gain_work,
			 msecs_to_jiffies(A14_GAIN_LEASE_MS));
	return old != q4;
}

void audioreach_a14_gain_status(long *values)
{
	guard(mutex)(&a14_speaker_eq_lock);
	values[0] = a14_gain_applied;
	values[1] = a14_gain_ready();
	values[2] = a14_gain_fault;
}

int audioreach_a14_gain_before_start(struct audioreach_graph *graph)
{
	guard(mutex)(&a14_speaker_eq_lock);
	return graph == a14_speaker_eq_graph ? a14_gain_zero_locked() : 0;
}

void audioreach_a14_gain_before_stop(struct audioreach_graph *graph)
{
	guard(mutex)(&a14_speaker_eq_lock);
	if (graph == a14_speaker_eq_graph)
		a14_gain_zero_locked();
}

void audioreach_a14_gain_shutdown(struct q6apm *apm)
{
	scoped_guard(mutex, &a14_speaker_eq_lock) {
		if (a14_speaker_eq_graph && a14_speaker_eq_graph->apm != apm)
			return;
		a14_gain_stopping = true;
		a14_gain_deadline = 0;
	}
	cancel_delayed_work_sync(&a14_gain_work);
}
