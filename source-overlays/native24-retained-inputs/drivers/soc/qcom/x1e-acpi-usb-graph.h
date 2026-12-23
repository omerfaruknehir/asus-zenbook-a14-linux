/* SPDX-License-Identifier: GPL-2.0-only */
/* Native software graph mirrors the board wiring; no OF nodes. */
static const struct software_node a14_usb_nodes[66];
static const u32 a14_hs_volts_0[] = { 880000, 1200000 };
static const u32 a14_hs_volts_1[] = { 880000, 1256000 };
static const u32 a14_ss_volts_0[] = { 912000, 1200000 };
static const u32 a14_ss_volts_1[] = { 912000, 1256000 };
static const u32 a14_ss_volts_2[] = { 912000, 1256000 };
static const u32 a14_ptn_volts[] = { 3072000, 1800000 };
static const struct software_node_ref_args a14_usb_reset_refs_64[] = {
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3_UNIPHY_MP0_BCR),
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3UNIPHY_PHY_MP0_BCR),
};
static const char *const a14_usb_reset_names_64[] = { "phy", "phy_phy" };
static const struct software_node_ref_args a14_usb_reset_refs_65[] = {
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3_UNIPHY_MP1_BCR),
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3UNIPHY_PHY_MP1_BCR),
};
static const char *const a14_usb_reset_names_65[] = { "phy", "phy_phy" };
static const struct software_node_ref_args a14_usb_reset_refs_17[] = {
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3_PHY_PRIM_BCR),
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59],
				GCC_USB4_0_DP0_PHY_PRIM_BCR),
};
static const char *const a14_usb_reset_names_17[] = { "phy", "common" };
/* Dedicated HDMI SS2 DP PHY, never a Type-C/USB data client. */
static const struct software_node_ref_args a14_hdmi_reset_refs[] = {
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3_PHY_TERT_BCR),
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59],
				GCC_USB4_2_DP0_PHY_TERT_BCR),
};
static const char *const a14_hdmi_reset_names[] = { "phy", "common" };
static const struct property_entry a14_hdmi_combo_props[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-acpi-hdmi-dp-only"),
	PROPERTY_ENTRY_BOOL("qcom,reference-gate"),
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "msm-dp-display.1"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "dp"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ss_volts_2),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_hdmi_reset_refs),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_hdmi_reset_names),
	{ }
};
static const struct software_node_ref_args a14_usb_reset_refs_44[] = {
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB3_PHY_SEC_BCR),
	SOFTWARE_NODE_REFERENCE(&a14_usb_nodes[59], GCC_USB4_1_DP0_PHY_SEC_BCR),
};
static const char *const a14_usb_reset_names_44[] = { "phy", "common" };
static const struct property_entry a14_usb_props_0[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	{}
};
static const struct property_entry a14_usb_props_1[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	PROPERTY_ENTRY_BOOL("qcom,required-phys"),
	PROPERTY_ENTRY_STRING("dr_mode", "host"),
	PROPERTY_ENTRY_STRING("maximum-speed", "super-speed-plus"),
	PROPERTY_ENTRY_BOOL("wakeup-source"),
	PROPERTY_ENTRY_BOOL("snps,dis_u2_susphy_quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis_enblslpm_quirk"),
	PROPERTY_ENTRY_BOOL("snps,usb3_lpm_capable"),
	PROPERTY_ENTRY_BOOL("snps,dis-u1-entry-quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis-u2-entry-quirk"),
	PROPERTY_ENTRY_STRING("qcom,icc-master", "xm_usb3_mp@x1e-usb-north-anoc.3407"),
	PROPERTY_ENTRY_STRING("qcom,icc-slave", "qhs_usb3_mp_cfg@x1e-cnoc-cfg.3407"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59], GCC_USB30_MP_BCR),
	{}
};
static const struct property_entry a14_usb_props_2[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	PROPERTY_ENTRY_BOOL("qcom,required-phys"),
	PROPERTY_ENTRY_STRING("dr_mode", "host"),
	PROPERTY_ENTRY_STRING("maximum-speed", "super-speed-plus"),
	PROPERTY_ENTRY_BOOL("wakeup-source"),
	PROPERTY_ENTRY_BOOL("snps,dis_u2_susphy_quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis_enblslpm_quirk"),
	PROPERTY_ENTRY_BOOL("snps,usb3_lpm_capable"),
	PROPERTY_ENTRY_BOOL("snps,dis-u1-entry-quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis-u2-entry-quirk"),
	PROPERTY_ENTRY_STRING("qcom,icc-master", "xm_usb3_0@x1e-usb-south-anoc.3407"),
	PROPERTY_ENTRY_STRING("qcom,icc-slave", "qhs_usb3_0_cfg@x1e-cnoc-cfg.3407"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59], GCC_USB30_PRIM_BCR),
	{}
};
static const struct property_entry a14_usb_props_3[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	PROPERTY_ENTRY_BOOL("qcom,required-phys"),
	PROPERTY_ENTRY_STRING("dr_mode", "host"),
	PROPERTY_ENTRY_STRING("maximum-speed", "super-speed-plus"),
	PROPERTY_ENTRY_BOOL("wakeup-source"),
	PROPERTY_ENTRY_BOOL("snps,dis_u2_susphy_quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis_enblslpm_quirk"),
	PROPERTY_ENTRY_BOOL("snps,usb3_lpm_capable"),
	PROPERTY_ENTRY_BOOL("snps,dis-u1-entry-quirk"),
	PROPERTY_ENTRY_BOOL("snps,dis-u2-entry-quirk"),
	PROPERTY_ENTRY_STRING("qcom,icc-master", "xm_usb3_1@x1e-usb-south-anoc.3407"),
	PROPERTY_ENTRY_STRING("qcom,icc-slave", "qhs_usb3_1_cfg@x1e-cnoc-cfg.3407"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59], GCC_USB30_SEC_BCR),
	{}
};
static const struct property_entry a14_usb_props_4[] = {
	PROPERTY_ENTRY_U32("reg", 0),
	PROPERTY_ENTRY_STRING("compatible", "usb-c-connector"),
	PROPERTY_ENTRY_STRING("power-role", "dual"),
	PROPERTY_ENTRY_STRING("data-role", "host"),
	{}
};
static const struct property_entry a14_usb_props_6[] = { PROPERTY_ENTRY_U32(
								 "reg", 0),
							 {} };
static const struct property_entry a14_usb_props_7[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[14]),
	{}
};
static const struct property_entry a14_usb_props_8[] = { PROPERTY_ENTRY_U32(
								 "reg", 1),
							 {} };
static const struct property_entry a14_usb_props_9[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[26]),
	{}
};
static const struct property_entry a14_usb_props_10[] = { PROPERTY_ENTRY_U32(
								  "reg", 2),
							  {} };
static const struct property_entry a14_usb_props_11[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[30]),
	{}
};
static const struct property_entry a14_usb_props_13[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_14[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[7]),
	{}
};
static const struct property_entry a14_usb_props_15[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_16[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[20]),
	{}
};
static struct property_entry a14_usb_props_17[] __ro_after_init = {
	PROPERTY_ENTRY_BOOL("orientation-switch"),
	PROPERTY_ENTRY_BOOL("mode-switch"),
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.1"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ss_volts_1),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb_reset_refs_17),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb_reset_names_17),
	{},
	{}
};
static const struct property_entry a14_usb_props_19[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_20[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[16]),
	{}
};
static const struct property_entry a14_usb_props_21[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_22[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[28]),
	{}
};
static const struct property_entry a14_usb_props_23[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	PROPERTY_ENTRY_BOOL("orientation-switch"),
	PROPERTY_ENTRY_BOOL("retimer-switch"),
	{}
};
static const struct property_entry a14_usb_props_25[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_26[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[9]),
	{}
};
static const struct property_entry a14_usb_props_27[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_28[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[22]),
	{}
};
static const struct property_entry a14_usb_props_29[] = { PROPERTY_ENTRY_U32(
								  "reg", 2),
							  {} };
static const struct property_entry a14_usb_props_30[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[11]),
	{}
};
static const struct property_entry a14_usb_props_31[] = {
	PROPERTY_ENTRY_U32("reg", 1),
	PROPERTY_ENTRY_STRING("compatible", "usb-c-connector"),
	PROPERTY_ENTRY_STRING("power-role", "dual"),
	PROPERTY_ENTRY_STRING("data-role", "host"),
	{}
};
static const struct property_entry a14_usb_props_33[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_34[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[41]),
	{}
};
static const struct property_entry a14_usb_props_35[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_36[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[53]),
	{}
};
static const struct property_entry a14_usb_props_37[] = { PROPERTY_ENTRY_U32(
								  "reg", 2),
							  {} };
static const struct property_entry a14_usb_props_38[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[57]),
	{}
};
static const struct property_entry a14_usb_props_40[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_41[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[34]),
	{}
};
static const struct property_entry a14_usb_props_42[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_43[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[47]),
	{}
};
static struct property_entry a14_usb_props_44[] __ro_after_init = {
	PROPERTY_ENTRY_BOOL("orientation-switch"),
	PROPERTY_ENTRY_BOOL("mode-switch"),
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.2"),
	PROPERTY_ENTRY_BOOL("qcom,reference-gate"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ss_volts_2),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb_reset_refs_44),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb_reset_names_44),
	{},
	{}
};
static const struct property_entry a14_usb_props_46[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_47[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[43]),
	{}
};
static const struct property_entry a14_usb_props_48[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_49[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[55]),
	{}
};
static const struct property_entry a14_usb_props_50[] = {
	PROPERTY_ENTRY_BOOL("qcom,a14-native-usb"),
	PROPERTY_ENTRY_BOOL("orientation-switch"),
	PROPERTY_ENTRY_BOOL("retimer-switch"),
	{}
};
static const struct property_entry a14_usb_props_52[] = { PROPERTY_ENTRY_U32(
								  "reg", 0),
							  {} };
static const struct property_entry a14_usb_props_53[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[36]),
	{}
};
static const struct property_entry a14_usb_props_54[] = { PROPERTY_ENTRY_U32(
								  "reg", 1),
							  {} };
static const struct property_entry a14_usb_props_55[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[49]),
	{}
};
static const struct property_entry a14_usb_props_56[] = { PROPERTY_ENTRY_U32(
								  "reg", 2),
							  {} };
static const struct property_entry a14_usb_props_57[] = {
	PROPERTY_ENTRY_REF("remote-endpoint", &a14_usb_nodes[38]),
	{}
};
static const struct property_entry a14_usb_props_58[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "x1e-snps-eusb2.1"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ptn_volts),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 10000),
	{}
};
static struct property_entry a14_usb_props_59[] __ro_after_init = {
	PROPERTY_ENTRY_BOOL("qcom,a14-acpi-gcc-usb"),
	PROPERTY_ENTRY_U32("#reset-cells", 1),
	{},
	{}
};
static const struct property_entry a14_usb_props_60[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.0"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb2-0"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59],
			   GCC_QUSB2PHY_HS0_MP_BCR),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_hs_volts_0),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	{}
};
static const struct property_entry a14_usb_props_61[] = {
	PROPERTY_ENTRY_BOOL("qcom,host-vbus-valid"),
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.0"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb2-1"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59],
			   GCC_QUSB2PHY_HS1_MP_BCR),
	PROPERTY_ENTRY_BOOL("qcom,repeater-required"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_hs_volts_0),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	{}
};
static const struct property_entry a14_usb_props_62[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.1"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb2-phy"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59], GCC_QUSB2PHY_PRIM_BCR),
	PROPERTY_ENTRY_BOOL("qcom,repeater-required"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_hs_volts_1),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	{}
};
static const struct property_entry a14_usb_props_63[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.2"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb2-phy"),
	PROPERTY_ENTRY_REF("resets", &a14_usb_nodes[59], GCC_QUSB2PHY_SEC_BCR),
	PROPERTY_ENTRY_BOOL("qcom,repeater-required"),
	PROPERTY_ENTRY_BOOL("qcom,reference-gate"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_hs_volts_1),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	{}
};
static const struct property_entry a14_usb_props_64[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.0"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb3-0"),
	PROPERTY_ENTRY_STRING("clock-output-names", "usb_mp_phy0_pipe_clk"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ss_volts_0),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb_reset_refs_64),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb_reset_names_64),
	{}
};
static const struct property_entry a14_usb_props_65[] = {
	PROPERTY_ENTRY_STRING("qcom,phy-consumer", "dwc3-qcom.0"),
	PROPERTY_ENTRY_STRING("qcom,phy-connection", "usb3-1"),
	PROPERTY_ENTRY_STRING("clock-output-names", "usb_mp_phy1_pipe_clk"),
	PROPERTY_ENTRY_U32_ARRAY("qcom,supply-microvolt", a14_ss_volts_0),
	PROPERTY_ENTRY_U32("qcom,hpm-load-microamp", 30000),
	PROPERTY_ENTRY_REF_ARRAY("resets", a14_usb_reset_refs_65),
	PROPERTY_ENTRY_STRING_ARRAY("reset-names", a14_usb_reset_names_65),
	{}
};
static const struct software_node a14_usb_nodes[66] = {
	[0] = { .name = "a14-pmic-glink", .properties = a14_usb_props_0 },
	[1] = { .name = "a14-usb-host-0", .properties = a14_usb_props_1 },
	[2] = { .name = "a14-usb-host-1", .properties = a14_usb_props_2 },
	[3] = { .name = "a14-usb-host-2", .properties = a14_usb_props_3 },
	[4] = { .name = "connector@0", .parent = &a14_usb_nodes[0], .properties = a14_usb_props_4 },
	[5] = { .name = "ports", .parent = &a14_usb_nodes[4], },
	[6] = { .name = "port@0", .parent = &a14_usb_nodes[5], .properties = a14_usb_props_6 },
	[7] = { .name = "endpoint", .parent = &a14_usb_nodes[6], .properties = a14_usb_props_7 },
	[8] = { .name = "port@1", .parent = &a14_usb_nodes[5], .properties = a14_usb_props_8 },
	[9] = { .name = "endpoint", .parent = &a14_usb_nodes[8], .properties = a14_usb_props_9 },
	[10] = { .name = "port@2", .parent = &a14_usb_nodes[5], .properties = a14_usb_props_10 },
	[11] = { .name = "endpoint", .parent = &a14_usb_nodes[10], .properties = a14_usb_props_11 },
	[12] = { .name = "ports", .parent = &a14_usb_nodes[2], },
	[13] = { .name = "port@0", .parent = &a14_usb_nodes[12], .properties = a14_usb_props_13 },
	[14] = { .name = "endpoint", .parent = &a14_usb_nodes[13], .properties = a14_usb_props_14 },
	[15] = { .name = "port@1", .parent = &a14_usb_nodes[12], .properties = a14_usb_props_15 },
	[16] = { .name = "endpoint", .parent = &a14_usb_nodes[15], .properties = a14_usb_props_16 },
	[17] = { .name = "a14-usb-combo-0", .properties = a14_usb_props_17 },
	[18] = { .name = "ports", .parent = &a14_usb_nodes[17], },
	[19] = { .name = "port@0", .parent = &a14_usb_nodes[18], .properties = a14_usb_props_19 },
	[20] = { .name = "endpoint", .parent = &a14_usb_nodes[19], .properties = a14_usb_props_20 },
	[21] = { .name = "port@1", .parent = &a14_usb_nodes[18], .properties = a14_usb_props_21 },
	[22] = { .name = "endpoint", .parent = &a14_usb_nodes[21], .properties = a14_usb_props_22 },
	[23] = { .name = "a14-usb-retimer-0", .properties = a14_usb_props_23 },
	[24] = { .name = "ports", .parent = &a14_usb_nodes[23], },
	[25] = { .name = "port@0", .parent = &a14_usb_nodes[24], .properties = a14_usb_props_25 },
	[26] = { .name = "endpoint", .parent = &a14_usb_nodes[25], .properties = a14_usb_props_26 },
	[27] = { .name = "port@1", .parent = &a14_usb_nodes[24], .properties = a14_usb_props_27 },
	[28] = { .name = "endpoint", .parent = &a14_usb_nodes[27], .properties = a14_usb_props_28 },
	[29] = { .name = "port@2", .parent = &a14_usb_nodes[24], .properties = a14_usb_props_29 },
	[30] = { .name = "endpoint", .parent = &a14_usb_nodes[29], .properties = a14_usb_props_30 },
	[31] = { .name = "connector@1", .parent = &a14_usb_nodes[0],
		 .properties = a14_usb_props_31 },
	[32] = { .name = "ports", .parent = &a14_usb_nodes[31], },
	[33] = { .name = "port@0", .parent = &a14_usb_nodes[32], .properties = a14_usb_props_33 },
	[34] = { .name = "endpoint", .parent = &a14_usb_nodes[33], .properties = a14_usb_props_34 },
	[35] = { .name = "port@1", .parent = &a14_usb_nodes[32], .properties = a14_usb_props_35 },
	[36] = { .name = "endpoint", .parent = &a14_usb_nodes[35], .properties = a14_usb_props_36 },
	[37] = { .name = "port@2", .parent = &a14_usb_nodes[32], .properties = a14_usb_props_37 },
	[38] = { .name = "endpoint", .parent = &a14_usb_nodes[37], .properties = a14_usb_props_38 },
	[39] = { .name = "ports", .parent = &a14_usb_nodes[3], },
	[40] = { .name = "port@0", .parent = &a14_usb_nodes[39], .properties = a14_usb_props_40 },
	[41] = { .name = "endpoint", .parent = &a14_usb_nodes[40], .properties = a14_usb_props_41 },
	[42] = { .name = "port@1", .parent = &a14_usb_nodes[39], .properties = a14_usb_props_42 },
	[43] = { .name = "endpoint", .parent = &a14_usb_nodes[42], .properties = a14_usb_props_43 },
	[44] = { .name = "a14-usb-combo-1", .properties = a14_usb_props_44 },
	[45] = { .name = "ports", .parent = &a14_usb_nodes[44], },
	[46] = { .name = "port@0", .parent = &a14_usb_nodes[45], .properties = a14_usb_props_46 },
	[47] = { .name = "endpoint", .parent = &a14_usb_nodes[46], .properties = a14_usb_props_47 },
	[48] = { .name = "port@1", .parent = &a14_usb_nodes[45], .properties = a14_usb_props_48 },
	[49] = { .name = "endpoint", .parent = &a14_usb_nodes[48], .properties = a14_usb_props_49 },
	[50] = { .name = "a14-usb-retimer-1", .properties = a14_usb_props_50 },
	[51] = { .name = "ports", .parent = &a14_usb_nodes[50], },
	[52] = { .name = "port@0", .parent = &a14_usb_nodes[51], .properties = a14_usb_props_52 },
	[53] = { .name = "endpoint", .parent = &a14_usb_nodes[52], .properties = a14_usb_props_53 },
	[54] = { .name = "port@1", .parent = &a14_usb_nodes[51], .properties = a14_usb_props_54 },
	[55] = { .name = "endpoint", .parent = &a14_usb_nodes[54], .properties = a14_usb_props_55 },
	[56] = { .name = "port@2", .parent = &a14_usb_nodes[51], .properties = a14_usb_props_56 },
	[57] = { .name = "endpoint", .parent = &a14_usb_nodes[56], .properties = a14_usb_props_57 },
	[58] = { .name = "a14-usb-ptn3222", .properties = a14_usb_props_58 },
	[59] = { .name = "a14-usb-gcc", .properties = a14_usb_props_59 },
	[60] = { .name = "a14-usb-hsphy-0", .properties = a14_usb_props_60 },
	[61] = { .name = "a14-usb-hsphy-1", .properties = a14_usb_props_61 },
	[62] = { .name = "a14-usb-hsphy-2", .properties = a14_usb_props_62 },
	[63] = { .name = "a14-usb-hsphy-3", .properties = a14_usb_props_63 },
	[64] = { .name = "a14-usb-mp-ssphy-0", .properties = a14_usb_props_64 },
	[65] = { .name = "a14-usb-mp-ssphy-1", .properties = a14_usb_props_65 },
};
static const struct software_node *const a14_usb_graph[] = {
	&a14_usb_nodes[0],
	&a14_usb_nodes[1],
	&a14_usb_nodes[2],
	&a14_usb_nodes[3],
	&a14_usb_nodes[4],
	&a14_usb_nodes[5],
	&a14_usb_nodes[6],
	&a14_usb_nodes[7],
	&a14_usb_nodes[8],
	&a14_usb_nodes[9],
	&a14_usb_nodes[10],
	&a14_usb_nodes[11],
	&a14_usb_nodes[12],
	&a14_usb_nodes[13],
	&a14_usb_nodes[14],
	&a14_usb_nodes[15],
	&a14_usb_nodes[16],
	&a14_usb_nodes[17],
	&a14_usb_nodes[18],
	&a14_usb_nodes[19],
	&a14_usb_nodes[20],
	&a14_usb_nodes[21],
	&a14_usb_nodes[22],
	&a14_usb_nodes[23],
	&a14_usb_nodes[24],
	&a14_usb_nodes[25],
	&a14_usb_nodes[26],
	&a14_usb_nodes[27],
	&a14_usb_nodes[28],
	&a14_usb_nodes[29],
	&a14_usb_nodes[30],
	&a14_usb_nodes[31],
	&a14_usb_nodes[32],
	&a14_usb_nodes[33],
	&a14_usb_nodes[34],
	&a14_usb_nodes[35],
	&a14_usb_nodes[36],
	&a14_usb_nodes[37],
	&a14_usb_nodes[38],
	&a14_usb_nodes[39],
	&a14_usb_nodes[40],
	&a14_usb_nodes[41],
	&a14_usb_nodes[42],
	&a14_usb_nodes[43],
	&a14_usb_nodes[44],
	&a14_usb_nodes[45],
	&a14_usb_nodes[46],
	&a14_usb_nodes[47],
	&a14_usb_nodes[48],
	&a14_usb_nodes[49],
	&a14_usb_nodes[50],
	&a14_usb_nodes[51],
	&a14_usb_nodes[52],
	&a14_usb_nodes[53],
	&a14_usb_nodes[54],
	&a14_usb_nodes[55],
	&a14_usb_nodes[56],
	&a14_usb_nodes[57],
	&a14_usb_nodes[58],
	&a14_usb_nodes[59],
	&a14_usb_nodes[60],
	&a14_usb_nodes[61],
	&a14_usb_nodes[62],
	&a14_usb_nodes[63],
	&a14_usb_nodes[64],
	&a14_usb_nodes[65],
	NULL,
};
static const struct software_node *const a14_usb_host_nodes[] = {
	&a14_usb_nodes[1], &a14_usb_nodes[2], &a14_usb_nodes[3]
};
static const struct software_node *const a14_usb_combo_nodes[] = {
	&a14_usb_nodes[17], &a14_usb_nodes[44]
};
static const struct software_node *const a14_usb_retimer_nodes[] = {
	&a14_usb_nodes[23], &a14_usb_nodes[50]
};
static const struct software_node *const a14_usb_snps_nodes[] = {
	&a14_usb_nodes[60], &a14_usb_nodes[61], &a14_usb_nodes[62],
	&a14_usb_nodes[63]
};
static const struct software_node *const a14_usb_mp_phy_nodes[] = {
	&a14_usb_nodes[64], &a14_usb_nodes[65]
};
#define A14_USB_GCC_NODE (&a14_usb_nodes[59])
#define A14_USB_GLINK_NODE (&a14_usb_nodes[0])
#define A14_USB_PTN_NODE (&a14_usb_nodes[58])

/* Properties are fixed before publishing the software-node graph. */
static void __init a14_usb4_enable_graph(void)
{
	a14_usb_props_59[ARRAY_SIZE(a14_usb_props_59) - 2] =
		(struct property_entry)PROPERTY_ENTRY_BOOL("qcom,a14-usb4-resources");
	a14_usb_props_17[ARRAY_SIZE(a14_usb_props_17) - 2] =
		(struct property_entry)PROPERTY_ENTRY_BOOL("qcom,a14-usb4-phy");
	a14_usb_props_44[ARRAY_SIZE(a14_usb_props_44) - 2] =
		(struct property_entry)PROPERTY_ENTRY_BOOL("qcom,a14-usb4-phy");
}
