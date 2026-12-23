/* SPDX-License-Identifier: GPL-2.0-or-later */
static int asus_a14_mic_cap_reply(const u8 *buf, int size)
{
	static const u8 prefix[] = { 0x5a, 0x05, 0x20, 0x31, 0x00 };

	if (size != FEATURE_KBD_REPORT_SIZE ||
	    memcmp(buf, prefix, sizeof(prefix)) || buf[5] < 8)
		return -EPROTO;
	return buf[7] & BIT(5) ? 0 : -EOPNOTSUPP;
}

static int asus_a14_mic_cap_query(struct asus_drvdata *drvdata)
{
	struct hid_device *hdev = drvdata->hdev;
	static const u8 query[] = { 0x5a, 0x05, 0x20, 0x31, 0x00, 0x08 };
	struct hid_report *report;
	int ret = -EPROTO, attempt;

	report = hdev->report_enum[HID_FEATURE_REPORT].report_id_hash[FEATURE_KBD_REPORT_ID];
	if (!report || hid_report_len(report) != FEATURE_KBD_REPORT_SIZE)
		return -EPROTO;

	u8 *buf __free(kfree) = kzalloc(FEATURE_KBD_REPORT_SIZE, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	for (attempt = 0; attempt < 4; attempt++) {
		scoped_guard(mutex, &drvdata->a14_io_lock) {
			memset(buf, 0, FEATURE_KBD_REPORT_SIZE);
			memcpy(buf, query, sizeof(query));
			ret = hid_hw_raw_request(hdev, FEATURE_KBD_REPORT_ID, buf,
				FEATURE_KBD_REPORT_SIZE, HID_FEATURE_REPORT, HID_REQ_SET_REPORT);
			if (ret == FEATURE_KBD_REPORT_SIZE) {
				memset(buf, 0, FEATURE_KBD_REPORT_SIZE);
				buf[0] = FEATURE_KBD_REPORT_ID;
				ret = hid_hw_raw_request(hdev, FEATURE_KBD_REPORT_ID, buf,
					FEATURE_KBD_REPORT_SIZE, HID_FEATURE_REPORT, HID_REQ_GET_REPORT);
				if (ret >= 0)
					ret = asus_a14_mic_cap_reply(buf, ret);
			} else if (ret >= 0) {
				ret = -EIO;
			}
		}
		if (!ret || ret == -EOPNOTSUPP)
			return ret;
		if (attempt < 3)
			msleep(150);
	}
	return ret;
}

static int asus_a14_mic_led_set(struct led_classdev *cdev,
			       enum led_brightness brightness)
{
	struct asus_drvdata *drvdata = container_of(cdev, struct asus_drvdata,
						   a14_mic_led);
	const u8 report[] = { 0x5a, 0xd0, 0x7c, !!brightness };
	int ret;

	ret = asus_kbd_set_report(drvdata->hdev, report, sizeof(report));
	return ret < 0 ? ret : 0;
}

static void asus_a14_mic_led_init(struct asus_drvdata *drvdata)
{
	struct hid_device *hdev = drvdata->hdev;
	struct led_classdev *led = &drvdata->a14_mic_led;
	int ret;

	if (!dmi_match(DMI_BOARD_NAME, "UX3407RA") ||
	    hdev->bus != BUS_I2C || hdev->vendor != USB_VENDOR_ID_ASUSTEK ||
	    hdev->product != USB_DEVICE_ID_ASUSTEK_A14_KEYBOARD)
		return;
	ret = asus_a14_mic_cap_query(drvdata);
	if (ret) {
		hid_warn(hdev, "A14 microphone LED capability unavailable: %d\n", ret);
		return;
	}

	led->name = "asus::micmute";
	led->max_brightness = 1;
	led->brightness = LED_OFF;
	led->default_trigger = "audio-micmute";
	led->brightness_set_blocking = asus_a14_mic_led_set;
	led->flags = LED_CORE_SUSPENDRESUME;

	ret = asus_a14_mic_led_set(led, LED_OFF);
	if (ret)
		goto fail;
	ret = led_classdev_register(&hdev->dev, led);
	if (ret)
		goto fail;
	drvdata->a14_mic_led_registered = true;
	hid_info(hdev, "A14 microphone mute LED registered\n");
	return;
fail:
	hid_warn(hdev, "A14 microphone LED registration failed: %d\n", ret);
}

static void asus_a14_mic_led_stop(struct asus_drvdata *drvdata)
{
	if (!drvdata->a14_mic_led_registered)
		return;
	led_classdev_unregister(&drvdata->a14_mic_led);
	drvdata->a14_mic_led_registered = false;
}
