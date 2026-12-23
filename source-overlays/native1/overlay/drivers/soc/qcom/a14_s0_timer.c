// SPDX-License-Identifier: GPL-2.0-only
#include <linux/acpi.h>
#include <linux/atomic.h>
#include <linux/completion.h>
#include <linux/cpu.h>
#include <linux/cpu_pm.h>
#include <linux/dmi.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/rtc.h>
#include <linux/smp.h>
#include <linux/suspend.h>
#include <linux/timekeeping.h>
#include <asm/arch_timer.h>
#include <asm/sysreg.h>

#define A14_PHYS_PPI 30
#define A14_VIRT_PPI 27
#define A14_RATE 19200000U
#define A14_COUNTER_LIMIT ((1ULL << 55) - 1)
#define CTL_EN ARCH_TIMER_CTRL_ENABLE
#define CTL_MASK ARCH_TIMER_CTRL_IT_MASK
#define CTL_STATUS ARCH_TIMER_CTRL_IT_STAT

struct timer_slot {
	u64 saved_cval;
	u32 saved_ctl;
	bool owned;
};

static DEFINE_PER_CPU(struct timer_slot, slots);
static DEFINE_MUTEX(timer_lock);
static DECLARE_COMPLETION(irq_done);
static atomic_t refused = ATOMIC_INIT(0);
static atomic_t fired = ATOMIC_INIT(0);
static unsigned int phys_irq;
static bool armed, sleep_arm, hotplug_held;
static u64 deadline, fired_counter;
static int fired_cpu, fired_source;
static struct platform_device *wake_pdev;

static u64 counter_read(void)
{
	isb();
	return read_sysreg(cntpct_el0);
}

static int compute_target(u64 base, s64 ns, u64 *target)
{
	u64 sec, rem, ticks;

	if (ns <= 0)
		return -ETIME;
	sec = div64_u64_rem((u64)ns, NSEC_PER_SEC, &rem);
	if (sec > S32_MAX || base > A14_COUNTER_LIMIT)
		return -ERANGE;
	ticks = sec * A14_RATE + div_u64(rem * A14_RATE + NSEC_PER_SEC - 1, NSEC_PER_SEC);
	if (!ticks || ticks > A14_COUNTER_LIMIT - base)
		return -ERANGE;
	*target = base + ticks;
	return 0;
}

static void program_local(u64 when)
{
	write_sysreg(0, cntp_ctl_el0);
	isb();
	write_sysreg(when, cntp_cval_el0);
	write_sysreg(CTL_EN, cntp_ctl_el0);
	isb();
}

static void stop_local(void)
{
	write_sysreg(0, cntp_ctl_el0);
	isb();
}

static void signal_deadline(int source)
{
	u64 now = counter_read();

	if (!smp_load_acquire(&armed) || now < READ_ONCE(deadline))
		return;
	if (atomic_cmpxchg(&fired, 0, 1))
		return;
	WRITE_ONCE(fired_counter, now);
	WRITE_ONCE(fired_cpu, raw_smp_processor_id());
	WRITE_ONCE(fired_source, source);
	if (READ_ONCE(sleep_arm))
		pm_system_wakeup();
	complete(&irq_done);
}

static irqreturn_t physical_irq(int irq, void *data)
{
	struct timer_slot *slot = data;
	u32 ctl = read_sysreg(cntp_ctl_el0);

	if (!slot->owned || !(ctl & CTL_STATUS))
		return IRQ_NONE;
	if (counter_read() < READ_ONCE(deadline) && smp_load_acquire(&armed)) {
		program_local(READ_ONCE(deadline));
		return IRQ_HANDLED;
	}
	stop_local();
	signal_deadline(1);
	return IRQ_HANDLED;
}

static bool available_local(void)
{
	u32 ctl;

	if (read_sysreg(CurrentEL) != CurrentEL_EL1 ||
	    read_sysreg(cntfrq_el0) != A14_RATE)
		return false;
	ctl = read_sysreg(cntp_ctl_el0);
	return !(ctl & CTL_EN) || (ctl & CTL_MASK);
}

static void check_local(void *unused)
{
	if (!available_local())
		atomic_set(&refused, 1);
}

static void arm_local(void *unused)
{
	struct timer_slot *slot = this_cpu_ptr(&slots);

	if (slot->owned || !available_local()) {
		atomic_set(&refused, 1);
		return;
	}
	slot->saved_ctl = read_sysreg(cntp_ctl_el0) & (CTL_EN | CTL_MASK);
	slot->saved_cval = read_sysreg(cntp_cval_el0);
	stop_local();
	slot->owned = true;
	enable_percpu_irq(phys_irq, IRQ_TYPE_NONE);
	program_local(READ_ONCE(deadline));
	if (read_sysreg(cntp_cval_el0) != READ_ONCE(deadline) ||
	    !(read_sysreg(cntp_ctl_el0) & CTL_EN))
		atomic_set(&refused, 1);
}

static void restore_local(void *unused)
{
	struct timer_slot *slot = this_cpu_ptr(&slots);

	if (!slot->owned)
		return;
	stop_local();
	disable_percpu_irq(phys_irq);
	write_sysreg(slot->saved_cval, cntp_cval_el0);
	write_sysreg(slot->saved_ctl, cntp_ctl_el0);
	isb();
	if (read_sysreg(cntp_cval_el0) != slot->saved_cval ||
	    (read_sysreg(cntp_ctl_el0) & (CTL_EN | CTL_MASK)) != slot->saved_ctl)
		atomic_set(&refused, 1);
	slot->owned = false;
}

static void stop_timer(void)
{
	if (!hotplug_held)
		return;
	smp_store_release(&armed, false);
	atomic_set(&refused, 0);
	on_each_cpu(restore_local, NULL, 1);
	if (atomic_read(&refused))
		pr_err("A14 S0 timer: original comparator readback mismatch\n");
	cpu_hotplug_enable();
	hotplug_held = false;
}

static int start_timer(s64 ns, bool for_sleep)
{
	u64 target;
	int ret;

	if (hotplug_held)
		return -EBUSY;
	ret = compute_target(counter_read(), ns, &target);
	if (ret)
		return ret;
	cpu_hotplug_disable();
	hotplug_held = true;
	atomic_set(&refused, 0);
	on_each_cpu(check_local, NULL, 1);
	if (atomic_read(&refused)) {
		ret = -EBUSY;
		goto fail;
	}
	if (counter_read() >= target) {
		ret = -ETIME;
		goto fail;
	}
	reinit_completion(&irq_done);
	atomic_set(&fired, 0);
	WRITE_ONCE(fired_counter, 0);
	WRITE_ONCE(fired_cpu, -1);
	WRITE_ONCE(fired_source, 0);
	WRITE_ONCE(deadline, target);
	WRITE_ONCE(sleep_arm, for_sleep);
	smp_store_release(&armed, true);
	on_each_cpu(arm_local, NULL, 1);
	if (atomic_read(&refused)) {
		ret = -EIO;
		goto fail;
	}
	return 0;
fail:
	stop_timer();
	return ret;
}

static int timer_cpu_pm(struct notifier_block *nb, unsigned long action, void *unused)
{
	struct timer_slot *slot = this_cpu_ptr(&slots);
	u64 target;

	if (!slot->owned)
		return NOTIFY_OK;
	if (action != CPU_PM_ENTER && action != CPU_PM_EXIT && action != CPU_PM_ENTER_FAILED)
		return NOTIFY_OK;
	if (!smp_load_acquire(&armed) || atomic_read(&fired)) {
		stop_local();
		return NOTIFY_OK;
	}
	target = READ_ONCE(deadline);
	if (action != CPU_PM_ENTER && READ_ONCE(sleep_arm) && counter_read() >= target) {
		stop_local();
		signal_deadline(2);
	} else if (read_sysreg(cntp_cval_el0) != target ||
		   (read_sysreg(cntp_ctl_el0) & (CTL_EN | CTL_MASK)) != CTL_EN) {
		program_local(target);
	}
	return NOTIFY_OK;
}

static struct notifier_block cpu_pm_nb = {
	.notifier_call = timer_cpu_pm,
};

static int qualify_gtdt(void)
{
	struct acpi_table_header *hdr;
	struct acpi_table_gtdt *gtdt;
	struct irq_data *data;
	unsigned int virt_irq;
	int ret = -ENODEV;

	if (!dmi_match(DMI_BOARD_NAME, "UX3407RA") || read_sysreg(CurrentEL) != CurrentEL_EL1)
		return -ENODEV;
	if (ACPI_FAILURE(acpi_get_table(ACPI_SIG_GTDT, 0, &hdr)))
		return -ENODEV;
	if (hdr->length < sizeof(*gtdt))
		goto out;
	gtdt = (struct acpi_table_gtdt *)hdr;
	pr_info("A14 S0 timer: GTDT physical=%u flags=%#x virtual=%u flags=%#x\n",
		gtdt->non_secure_el1_interrupt, gtdt->non_secure_el1_flags,
		gtdt->virtual_timer_interrupt, gtdt->virtual_timer_flags);
	if (gtdt->non_secure_el1_interrupt != A14_PHYS_PPI ||
	    gtdt->virtual_timer_interrupt != A14_VIRT_PPI ||
	    gtdt->non_secure_el1_flags & ~7U)
		goto out;
	if (acpi_gsi_to_irq(A14_PHYS_PPI, &phys_irq) ||
	    acpi_gsi_to_irq(A14_VIRT_PPI, &virt_irq))
		goto out;
	data = irq_get_irq_data(phys_irq);
	if (!data || data->hwirq != A14_PHYS_PPI || !irq_has_action(virt_irq) || irq_has_action(phys_irq)) {
		ret = -EBUSY;
		goto out;
	}
	data = irq_get_irq_data(virt_irq);
	if (!data || data->hwirq != A14_VIRT_PPI)
		goto out;
	if (!(gtdt->non_secure_el1_flags & ACPI_GTDT_ALWAYS_ON))
		pr_info("A14 S0 timer: GTDT does not declare physical timer always-on; suspend retention requires hardware verification\n");
	ret = 0;
	pr_info("A14 S0 timer: candidate physical IRQ %u (virtual clockevent IRQ %u remains untouched)\n", phys_irq, virt_irq);
out:
	acpi_put_table(hdr);
	return ret;
}

static struct rtc_device *tad_rtc(void)
{
	struct rtc_device *r = rtc_class_open("rtc1");

	if (r && (!r->dev.parent || !r->dev.parent->driver ||
	    strcmp(r->dev.parent->driver->name, "rtc_a14_tad.a14_tad_alarm") ||
	    strcmp(dev_name(r->dev.parent), "pmic_glink.rtc-glink.0") ||
	    !test_bit(RTC_FEATURE_ALARM, r->features))) {
		rtc_class_close(r);
		r = NULL;
	}
	return r;
}

static int a14_suspend_late(struct device *dev)
{
	struct rtc_device *r;
	struct timerqueue_node *next;
	s64 alarm_ns = 0, now_ns, remaining;
	struct timespec64 now;
	int ret;

	if (pm_suspend_target_state != PM_SUSPEND_TO_IDLE)
		return 0;
	r = tad_rtc();
	if (!r)
		return 0;
	if (!device_may_wakeup(r->dev.parent)) {
		rtc_class_close(r);
		return 0;
	}
	/* All regular suspend callbacks, including alarmtimer, have completed. */
	mutex_lock(&r->ops_lock);
	next = r->ops ? timerqueue_getnext(&r->timerqueue) : NULL;
	if (next)
		alarm_ns = ktime_to_ns(next->expires);
	mutex_unlock(&r->ops_lock);
	rtc_class_close(r);
	if (!alarm_ns)
		return 0;
	ktime_get_real_ts64(&now);
	now_ns = timespec64_to_ns(&now);
	remaining = alarm_ns - now_ns;
	mutex_lock(&timer_lock);
	ret = start_timer(remaining, true);
	if (!ret)
		dev_info(dev, "A14 S0 timer: armed for RTC deadline %lld, remaining_ms=%lld, comparator=%llu\n",
			 div_s64(alarm_ns, NSEC_PER_SEC), div_s64(remaining, NSEC_PER_MSEC), deadline);
	else
		dev_err(dev, "A14 S0 timer: refusing suspend with unprotected RTC deadline: %d\n", ret);
	mutex_unlock(&timer_lock);
	return ret;
}

static int a14_resume_early(struct device *dev)
{
	mutex_lock(&timer_lock);
	if (hotplug_held) {
		stop_timer();
		dev_info(dev, "A14 S0 timer: resume fired=%d source=%s cpu=%d counter=%llu deadline=%llu\n",
			 atomic_read(&fired), fired_source == 1 ? "physical-irq" : fired_source == 2 ? "cpu-pm-exit" : "other", fired_cpu, fired_counter, deadline);
	}
	mutex_unlock(&timer_lock);
	return 0;
}

static const struct dev_pm_ops a14_pm_ops = {
	.suspend_late = a14_suspend_late,
	.resume_early = a14_resume_early,
};

static int a14_probe(struct platform_device *pdev)
{
	return 0;
}

static struct platform_driver wake_driver = {
	.probe = a14_probe,
	.driver = { .name = "a14-s0-timer", .pm = &a14_pm_ops },
};

static int __init a14_timer_init(void)
{
	struct rtc_device *r;
	unsigned long done;
	int ret;

	r = tad_rtc();
	if (!r)
		return -ENODEV;
	rtc_class_close(r);
	ret = qualify_gtdt();
	if (ret)
		return ret;
	ret = request_percpu_irq(phys_irq, physical_irq, "a14-s0-physical-timer", &slots);
	if (ret)
		return ret;
	ret = cpu_pm_register_notifier(&cpu_pm_nb);
	if (ret)
		goto free_irq;
	mutex_lock(&timer_lock);
	ret = start_timer(3LL * NSEC_PER_SEC, false);
	if (!ret) {
		done = wait_for_completion_timeout(&irq_done, 6 * HZ);
		stop_timer();
		if (!done || fired_source != 1 || fired_counter < deadline ||
		    fired_counter - deadline > A14_RATE || atomic_read(&refused))
			ret = -EIO;
	}
	mutex_unlock(&timer_lock);
	if (ret) {
		pr_err("A14 S0 timer: awake physical IRQ qualification failed: %d\n", ret);
		goto unregister_cpu_pm;
	}
	pr_info("A14 S0 timer: awake physical IRQ PASS cpu=%d late_ticks=%llu; original registers restored\n",
		fired_cpu, fired_counter - deadline);
	ret = platform_driver_register(&wake_driver);
	if (ret)
		goto unregister_cpu_pm;
	wake_pdev = platform_device_register_simple("a14-s0-timer", PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(wake_pdev)) {
		ret = PTR_ERR(wake_pdev);
		goto unregister_driver;
	}
	if (wake_pdev->dev.driver != &wake_driver.driver) {
		ret = -ENODEV;
		platform_device_unregister(wake_pdev);
		goto unregister_driver;
	}
	pr_info("A14 S0 timer: native RTC late-suspend wake backend ready\n");
	return 0;
unregister_driver:
	platform_driver_unregister(&wake_driver);
unregister_cpu_pm:
	cpu_pm_unregister_notifier(&cpu_pm_nb);
free_irq:
	free_percpu_irq(phys_irq, &slots);
	return ret;
}

static void __exit a14_timer_exit(void)
{
	platform_device_unregister(wake_pdev);
	platform_driver_unregister(&wake_driver);
	mutex_lock(&timer_lock);
	stop_timer();
	mutex_unlock(&timer_lock);
	cpu_pm_unregister_notifier(&cpu_pm_nb);
	free_percpu_irq(phys_irq, &slots);
}
module_init(a14_timer_init);
module_exit(a14_timer_exit);
MODULE_LICENSE("GPL");
MODULE_VERSION("a14-s0-timer-v1");
MODULE_DESCRIPTION("ASUS UX3407RA independent EL1 physical timer RTC s2idle wake backend");
