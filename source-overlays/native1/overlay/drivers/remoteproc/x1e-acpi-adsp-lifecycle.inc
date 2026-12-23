/* SPDX-License-Identifier: GPL-2.0-only */
/* Native board dependency and handover policy. */
enum a14_boot_phase {
	A14_BOOT_SUPPLIERS,
	A14_BOOT_FIRMWARE,
	A14_BOOT_AUDIO_SUPPLIERS,
	A14_BOOT_CARD,
	A14_BOOT_HANDOVER,
	A14_BOOT_CPU,
	A14_BOOT_DONE,
	A14_BOOT_FAILED,
};

static bool a14_boot_waitable(int ret)
{
	return ret == -EPROBE_DEFER || ret == -EAGAIN ||
	       ret == -ENOENT || ret == -ENOTCONN;
}

static bool a14_bound_device(const struct bus_type *bus, const char *name,
			     const char *driver)
{
	struct device *dev = bus_find_device_by_name(bus, NULL, name);
	bool ready = false;

	if (dev) {
		device_lock(dev);
		ready = device_is_bound(dev) && dev->driver &&
			(!driver || !strcmp(dev->driver->name, driver));
		device_unlock(dev);
		put_device(dev);
	}
	return ready;
}

/* Request by module name, not modalias: generic competing drivers remain
 * blacklisted. Never call modprobe while holding the ADSP/device locks.
 */
static int a14_boot_modules(const char * const *names, unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = request_module("%s", names[i]);
		if (ret)
			return ret < 0 ? ret : -EAGAIN;
	}
	return 0;
}

static int a14_boot_prefetch(struct a14_audio *a)
{
	struct device *dev = &a->pdev->dev;
	const struct firmware *tplg;
	int ret;

	if (!native_icc_active || !qcom_icc_native_lpass_scoped())
		return -EPERM;
	if (!device_is_bound(a->ipcc_dev) ||
	    strcmp(dev_driver_string(a->glink_dev), "qcom-glink-smem-acpi") ||
	    !a14_bound_device(&platform_bus_type, "bcm_voter.3407", NULL) ||
	    !a14_bound_device(&platform_bus_type, "x1e-lpass-lpicx-noc.3407", "qnoc-x1e80100") ||
	    !a14_bound_device(&platform_bus_type, "x1e-lpass-lpiaon-noc.3407", "qnoc-x1e80100") ||
	    !a14_bound_device(&platform_bus_type, "x1e-lpass-ag-noc.3407", "qnoc-x1e80100") ||
	    !a14_bound_device(&platform_bus_type, "qcom_aoss_qmp", NULL))
		return -EPROBE_DEFER;

	/* Verify the exact topology before the irreversible firmware handoff.
	 * Direct lookup avoids a userspace firmware fallback during early boot.
	 */
	ret = request_firmware_direct(&tplg,
		"qcom/x1e80100/X1E80100-A14-ACPI-EQ14-tplg.bin", dev);
	if (ret)
		return ret;
	ret = a14_check_firmware(tplg,
		"384b5e1ca9b63c311916e99c95d61a740467bf3832d938ce6f65ecefc60c6d2c");
	release_firmware(tplg);
	if (ret)
		return ret;
	ret = request_firmware_direct(&a->dtb_fw, a->board->dtb_fw, dev);
	if (!ret)
		ret = a14_check_firmware(a->dtb_fw, a->board->dtb_hash);
	if (!ret)
		ret = request_firmware_direct(&a->main_fw, a->board->main_fw, dev);
	if (!ret)
		ret = a14_check_firmware(a->main_fw, a->board->main_hash);
	if (ret)
		goto release;
	ret = a14_discover_icc_topology(a);
	a14_put_icc_paths(a);
	if (ret)
		goto release;
	ret = a14_validate_smem(a);
	if (ret)
		goto release;
	if (!qcom_pas_is_available()) {
		ret = -EPROBE_DEFER;
		goto release;
	}
	if (!a14_no_system_ram(a)) {
		ret = -EBUSY;
		goto release;
	}
	if (!devres_open_group(dev, a, GFP_KERNEL)) {
		ret = -ENOMEM;
		goto release;
	}
	ret = a14_acquire_power(a);
	if (ret) {
		devres_release_group(dev, a);
		if (a->aoss_dev)
			put_device(a->aoss_dev);
		a->aoss_dev = NULL;
		a->lcx_dev = NULL;
		a->lmx_dev = NULL;
		a->xo = NULL;
		a->qmp = NULL;
		goto release;
	}
	devres_close_group(dev, a);
	a->auto_power_ready = true;
	return 0;
release:
	a14_release_firmware(a);
	return ret;
}

static void a14_boot_unprepare(struct a14_audio *a)
{
	if (a->auto_power_ready) {
		devres_release_group(&a->pdev->dev, a);
		if (a->aoss_dev)
			put_device(a->aoss_dev);
		a->aoss_dev = NULL;
		a->lcx_dev = NULL;
		a->lmx_dev = NULL;
		a->xo = NULL;
		a->qmp = NULL;
		a->auto_power_ready = false;
	}
	a14_release_firmware(a);
}

static bool a14_boot_prm_ready(struct a14_audio *a)
{
	struct rpmsg_channel_info chinfo = {
		.src = RPMSG_ADDR_ANY, .dst = RPMSG_ADDR_ANY,
	};
	struct device *edge, *rpmsg, *prm;
	char edge_name[128];
	bool ready = false;

	strscpy(chinfo.name, "adsp_apps", sizeof(chinfo.name));
	snprintf(edge_name, sizeof(edge_name), "%s:glink-edge",
		 dev_name(a->glink_dev));
	edge = device_find_child_by_name(a->glink_dev, edge_name);
	if (!edge)
		return false;
	rpmsg = rpmsg_find_device(edge, &chinfo);
	put_device(edge);
	if (!rpmsg)
		return false;
	prm = device_find_child_by_name(rpmsg, "gprsvc:q6prm:2:2");
	put_device(rpmsg);
	if (prm) {
		device_lock(prm);
		ready = device_is_bound(prm) && prm->driver &&
			!strcmp(prm->driver->name, "qcom-prm");
		device_unlock(prm);
		put_device(prm);
	}
	return ready;
}

static bool a14_boot_audio_suppliers(struct a14_audio *a)
{
	struct device *fe;
	bool ready = false;

	if (!a14_boot_prm_ready(a) ||
	    !a14_bound_device(&platform_bus_type, "q6apm-lpass-dais", "q6apm-lpass-dais") ||
	    !a14_bound_device(&platform_bus_type, "qcom-rpmh-native-regulators", "qcom-rpmh-native-regulators"))
		return false;
	fe = bus_find_device_by_name(&platform_bus_type, NULL, "q6apm-dai");
	if (!fe)
		return false;
	device_lock(fe);
	spin_lock(&fe->driver_override.lock);
	ready = fe->driver_override.name &&
		!strcmp(fe->driver_override.name, "a14-q6apm-dai") &&
		(!fe->driver || !strcmp(fe->driver->name, "a14-q6apm-dai"));
	spin_unlock(&fe->driver_override.lock);
	device_unlock(fe);
	put_device(fe);
	return ready;
}

static bool a14_boot_card_ready(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL,
						    "a14-snd-x1e80100");
	struct snd_soc_card *card;
	bool ready = false;

	if (!dev)
		return false;
	device_lock(dev);
	if (device_is_bound(dev) && dev->driver &&
	    !strcmp(dev->driver->name, "a14-snd-x1e80100")) {
		card = dev_get_drvdata(dev);
		ready = card && card->instantiated && card->snd_card &&
			card->snd_card->registered && !card->snd_card->shutdown &&
			!strcmp(card->name, "X1E80100-A14-ACPI");
	}
	device_unlock(dev);
	put_device(dev);
	return ready;
}

static bool a14_boot_cpu_ready(void)
{
	unsigned int cluster, cpu;
	struct cpufreq_policy *policy;
	bool valid;

	for (cluster = 0; cluster < 12; cluster += 4) {
		policy = cpufreq_cpu_get(cluster);
		if (!policy)
			return false;
		valid = cpumask_weight(policy->related_cpus) == 4 &&
			policy->cpuinfo.min_freq &&
			policy->cpuinfo.max_freq > policy->cpuinfo.min_freq;
		for (cpu = cluster; valid && cpu < cluster + 4; cpu++)
			valid = cpumask_test_cpu(cpu, policy->related_cpus);
		cpufreq_cpu_put(policy);
		if (!valid)
			return false;
	}
	return true;
}

static void a14_boot_worker(struct work_struct *work)
{
	struct a14_audio *a = container_of(to_delayed_work(work), struct a14_audio, boot_work);
	struct device *dev = &a->pdev->dev;
	static const char * const first[] = {
		"qnoc_x1e80100", "x1e_acpi_lpass_icc",
		"qcom_glink", "qcom_glink_smem", "apr",
		"snd_q6apm", "q6apm_lpass_dais"
	};
	static const char * const audio[] = { "q6prm", "soundwire_bus" };
	static const char * const native[] = { "a14_native_audio" };
	static const char * const cpufreq[] = { "a14_scmi_cpufreq" };
	static const char * const cpucp[] = { "a14_scmi_cpucp" };
	int ret = 0;

	if (READ_ONCE(a->auto_stopping))
		return;
	if (time_after_eq(jiffies, a->boot_deadline)) {
		ret = -ETIMEDOUT;
		goto fail;
	}
	switch (a->boot_phase) {
	case A14_BOOT_SUPPLIERS:
		WRITE_ONCE(a->boot_stage, "suppliers");
		ret = a14_boot_modules(first, ARRAY_SIZE(first));
		if (ret)
			goto wait;
		WRITE_ONCE(a->boot_phase, A14_BOOT_FIRMWARE);
		break;
	case A14_BOOT_FIRMWARE:
		WRITE_ONCE(a->boot_stage, "firmware");
		mutex_lock(&a->lock);
		ret = a14_boot_prefetch(a);
		if (!ret) {
			ret = x1e_adsp_start(a);
			if (ret && !a->startup_attempted)
				a14_boot_unprepare(a);
		}
		mutex_unlock(&a->lock);
		if (ret) {
			if (a->startup_attempted || a->prepare_attempted)
				goto fail;
			goto wait;
		}
		WRITE_ONCE(a->boot_phase, A14_BOOT_AUDIO_SUPPLIERS);
		break;
	case A14_BOOT_AUDIO_SUPPLIERS:
		WRITE_ONCE(a->boot_stage, "audio-suppliers");
		ret = a14_boot_modules(audio, ARRAY_SIZE(audio));
		if (ret)
			goto wait;
		if (!a14_boot_audio_suppliers(a)) {
			ret = -EPROBE_DEFER;
			goto wait;
		}
		if (!a->auto_native_attempted) {
			/* The board registration may acquire rails. Never repeat it
			 * after an insertion failure in the same boot.
			 */
			a->auto_native_attempted = true;
			ret = a14_boot_modules(native, ARRAY_SIZE(native));
			if (ret)
				goto fail;
		}
		WRITE_ONCE(a->boot_phase, A14_BOOT_CARD);
		break;
	case A14_BOOT_CARD:
		WRITE_ONCE(a->boot_stage, "card");
		if (!a14_boot_card_ready()) {
			ret = -EPROBE_DEFER;
			goto wait;
		}
		WRITE_ONCE(a->boot_phase, A14_BOOT_HANDOVER);
		break;
	case A14_BOOT_HANDOVER:
		WRITE_ONCE(a->boot_stage, "handover");
		mutex_lock(&a->lock);
		if (!a->complete || !a->apm_responsive || !a->glink_rebound ||
		    a->first_error || a->startup_error || a->icc_faulted ||
		    READ_ONCE(a->fatal_event) || READ_ONCE(a->watchdog_event)) {
			ret = -EIO;
			goto unlock_fail;
		}
		if (!a->proxy_released && !a->proxy_release_attempted)
			a14_release_proxy(a);
		if (a->proxy_recovery_error) {
			ret = a->proxy_recovery_error;
			goto unlock_fail;
		}
		if (a->proxy_released && !a->icc_mem_released &&
		    !a->icc_mem_release_attempted)
			a14_release_memory_vote(a);
		if (a->icc_mem_recovery_error) {
			ret = a->icc_mem_recovery_error;
			goto unlock_fail;
		}
		/* A failed optional release may retain known-good references;
		 * never proceed with uncertain power or transport state.
		 */
		if (!a->proxy_released &&
		    (!a->power_enabled[0] || !a->power_enabled[1] ||
		     !a->clock_enabled || !a->icc_memory_voted)) {
			ret = -EIO;
			goto unlock_fail;
		}
		if (!a->icc_config_voted || !a->qmp_voted ||
		    (!a->icc_mem_released && !a->icc_memory_voted) ||
		    (a->icc_mem_released && a->icc_memory_voted)) {
			ret = -EIO;
			goto unlock_fail;
		}
		ret = a14_find_audio_service(a);
		mutex_unlock(&a->lock);
		if (ret)
			goto fail;
		WRITE_ONCE(a->boot_phase, A14_BOOT_CPU);
		break;
	case A14_BOOT_CPU:
		WRITE_ONCE(a->boot_stage, "cpufreq");
		if (!a14_boot_card_ready() || READ_ONCE(a->fatal_event) ||
		    READ_ONCE(a->watchdog_event)) {
			ret = -EIO;
			goto fail;
		}
		if (!a->auto_cpucp_attempted) {
			ret = a14_boot_modules(cpufreq, ARRAY_SIZE(cpufreq));
			if (ret)
				goto wait;
			a->auto_cpucp_attempted = true;
			ret = a14_boot_modules(cpucp, ARRAY_SIZE(cpucp));
			if (ret)
				goto fail;
		}
		if (!cpufreq_get_current_driver()) {
			ret = -EPROBE_DEFER;
			goto wait;
		}
		if (strcmp(cpufreq_get_current_driver(), "a14-scmi")) {
			ret = -EBUSY;
			goto fail;
		}
		if (!a14_boot_cpu_ready()) {
			ret = -EPROBE_DEFER;
			goto wait;
		}
		WRITE_ONCE(a->boot_phase, A14_BOOT_DONE);
		WRITE_ONCE(a->boot_stage, a->proxy_released && a->icc_mem_released ?
			"ready" : "ready-retained-votes");
		WRITE_ONCE(a->boot_error, 0);
		dev_info(dev, "native audio and CPUFreq boot lifecycle complete\n");
		return;
	default:
		return;
	}
	WRITE_ONCE(a->boot_error, 0);
	queue_delayed_work(system_freezable_wq, &a->boot_work, 1);
	return;
unlock_fail:
	mutex_unlock(&a->lock);
	goto fail;
wait:
	if (a14_boot_waitable(ret)) {
		WRITE_ONCE(a->boot_error, ret);
		queue_delayed_work(system_freezable_wq, &a->boot_work, msecs_to_jiffies(1000));
		return;
	}
fail:
	WRITE_ONCE(a->boot_error, ret);
	WRITE_ONCE(a->boot_phase, A14_BOOT_FAILED);
	dev_err(dev, "native boot lifecycle stopped at %s: %d; no unsafe retry\n",
		a->boot_stage, ret);
}

