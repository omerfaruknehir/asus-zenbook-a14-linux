// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2020, The Linux Foundation. All rights reserved.
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include <linux/bitfield.h>
#include <linux/acpi.h>
#include <linux/dmi.h>
#if IS_ENABLED(CONFIG_MHI_BUS)
#include <linux/mhi.h>
#include "../../bus/mhi/host/internal.h"
#endif
#include "../a14-dwc3-icc.h"
#include <linux/mutex.h>
#include <asm/current.h>
#include <linux/clk.h>
#include <linux/interconnect.h>
#include <linux/interconnect-provider.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/slab.h>
#include <linux/pci.h>
#include <linux/pm_runtime.h>
#include <linux/soc/qcom/a14-pcie-icc.h>
#include <linux/soc/qcom/a14-camcc.h>
#include <linux/soc/qcom/a14-dpu-icc.h>
#include <linux/soc/qcom/a14-pep-ddr.h>
#include "a14-ddr-scope.h"
#include <linux/soc/qcom/a14-usb4-icc.h>

#include "bcm-voter.h"
#include "icc-common.h"
#include "icc-rpmh.h"

/* Native X1E ACPI retains its firmware-owned RSC contracts by default.
 * 0: topology only (no RPMh read/vote); 1: RPMh read-only diagnosis;
 * 2: global active native votes (experimental).
 * 3: passive topology with explicitly scoped active requests.
 * Linux DT retains its regular interconnect behavior in every mode.
 */
static unsigned int a14_native_icc_mode;
static DEFINE_MUTEX(a14_native_vote_lock);
static struct task_struct *a14_native_vote_owner;
static bool a14_native_vote_camss;
static enum a14_usb4_vote_scope a14_native_vote_usb4;
#define A14_NATIVE_SCOPED_TAG BIT(31)
#define A14_NATIVE_DWC3_TAG BIT(30)
#define A14_NATIVE_DPU_TAG BIT(29)
#define A14_NATIVE_PCIE_TAG BIT(28)
#define A14_USB_OWNERS 5
/* Protected by a14_native_vote_lock. Path pointers are never dereferenced. */
static struct icc_path *a14_usb_owners[A14_USB_OWNERS];
static bool a14_native_sn4_acked;
static bool a14_native_acv_acked;
static bool a14_native_mc0_acked;
static u32 a14_native_dpu_fabric_acked;
static bool a14_native_acv_reused;

static int __init a14_native_icc_mode_setup(char *str)
{
	unsigned int mode;
	int ret = kstrtouint(str, 0, &mode);

	if (ret || mode > 3)
		return -EINVAL;
	a14_native_icc_mode = mode;
	return 0;
}
early_param("a14.acpi.icc_mode", a14_native_icc_mode_setup);

bool qcom_icc_native_lpass_scoped(void)
{
	return a14_native_icc_mode == 3;
}
EXPORT_SYMBOL_GPL(qcom_icc_native_lpass_scoped);

bool qcom_icc_native_rpmh_writes_enabled(void)
{
	return a14_native_icc_mode == 2 ||
	       (qcom_icc_native_lpass_scoped() &&
		READ_ONCE(a14_native_vote_owner) == current);
}

bool qcom_icc_native_camss_vote_active(void)
{
	return READ_ONCE(a14_native_vote_owner) == current &&
	       READ_ONCE(a14_native_vote_camss);
}

enum a14_usb4_vote_scope qcom_icc_native_usb4_vote_scope(void)
{
	if (READ_ONCE(a14_native_vote_owner) != current)
		return A14_USB4_VOTE_NONE;
	return READ_ONCE(a14_native_vote_usb4);
}

bool qcom_icc_a14_usb_handoff_board(void)
{
	return IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH) &&
		qcom_icc_native_lpass_scoped() && !acpi_disabled &&
		!of_have_populated_dt() &&
		dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") &&
		dmi_match(DMI_BOARD_NAME, "UX3407RA");
}

bool qcom_icc_a14_usb_owners_complete(void)
{
	unsigned int i;

	if (READ_ONCE(a14_native_vote_owner) != current)
		return false;
	for (i = 0; i < A14_USB_OWNERS; i++)
		if (!a14_usb_owners[i])
			return false;
	return true;
}

void qcom_icc_a14_sn4_ack(void)
{
	enum a14_usb4_vote_scope scope = qcom_icc_native_usb4_vote_scope();

	if (scope == A14_USB4_VOTE_MEMORY ||
	    scope == A14_USB4_VOTE_DWC3_MEMORY)
		a14_native_sn4_acked = true;
}

void qcom_icc_a14_acv_ack(void)
{
	enum a14_usb4_vote_scope scope = qcom_icc_native_usb4_vote_scope();

	if (scope == A14_USB4_VOTE_DDR_PERF ||
	    scope == A14_USB4_VOTE_DWC3_MEMORY ||
	    scope == A14_USB4_VOTE_DPU_MEMORY ||
	    scope == A14_USB4_VOTE_PCIE_MEMORY)
		a14_native_acv_acked = true;
}

void qcom_icc_a14_mc0_ack(void)
{
	enum a14_usb4_vote_scope scope = qcom_icc_native_usb4_vote_scope();

	if (scope == A14_USB4_VOTE_DWC3_MEMORY || scope == A14_USB4_VOTE_DPU_MEMORY ||
	    scope == A14_USB4_VOTE_PCIE_MEMORY)
		a14_native_mc0_acked = true;
}

void qcom_icc_a14_dpu_fabric_ack(u32 addr)
{
	enum a14_usb4_vote_scope scope = qcom_icc_native_usb4_vote_scope();

	if (scope != A14_USB4_VOTE_DPU_MEMORY &&
	    !(scope == A14_USB4_VOTE_DWC3_MEMORY && addr == 0x50004) &&
	    !(scope == A14_USB4_VOTE_PCIE_MEMORY &&
	      (addr == 0x50004 || addr == 0x5000c)))
		return;
	if (addr == 0x50024)
		a14_native_dpu_fabric_acked |= BIT(0);
	else if (addr == 0x50004)
		a14_native_dpu_fabric_acked |= BIT(1);
	else if (addr == 0x5000c)
		a14_native_dpu_fabric_acked |= BIT(2);
}

void qcom_icc_a14_acv_reuse(void)
{
	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DDR_PERF)
		a14_native_acv_reused = true;
}

bool qcom_icc_a14_ddr_scope_available(void)
{
	return IS_ENABLED(CONFIG_QCOM_WOA_PEP_DDR) &&
		qcom_icc_a14_usb_handoff_board();
}

static int a14_native_scope_begin(struct icc_path *path, bool camss,
				 enum a14_usb4_vote_scope usb4, int owner)
{
	u32 tag = A14_NATIVE_SCOPED_TAG | QCOM_ICC_TAG_ACTIVE_ONLY;

	if (READ_ONCE(a14_native_vote_owner) == current)
		return -EDEADLK;
	mutex_lock(&a14_native_vote_lock);
	if (owner >= 0 && (owner >= A14_USB_OWNERS ||
	    (a14_usb_owners[owner] && a14_usb_owners[owner] != path))) {
		mutex_unlock(&a14_native_vote_lock);
		return -EBUSY;
	}
	if (usb4 == A14_USB4_VOTE_DWC3_MEMORY)
		tag |= A14_NATIVE_DWC3_TAG;
	if (usb4 == A14_USB4_VOTE_DPU_MEMORY)
		tag |= A14_NATIVE_DPU_TAG;
	if (usb4 == A14_USB4_VOTE_PCIE_MEMORY)
		tag |= A14_NATIVE_PCIE_TAG;
	a14_native_sn4_acked = false;
	a14_native_acv_acked = false;
	a14_native_mc0_acked = false;
	a14_native_dpu_fabric_acked = 0;
	a14_native_acv_reused = false;
	WRITE_ONCE(a14_native_vote_camss, camss);
	WRITE_ONCE(a14_native_vote_usb4, usb4);
	WRITE_ONCE(a14_native_vote_owner, current);
	icc_set_tag(path, tag);
	return 0;
}

static void a14_native_scope_end(struct icc_path *path, int owner, int ret,
				  bool claim)
{
	if (owner >= 0) {
		if (!ret && a14_native_sn4_acked && claim)
			a14_usb_owners[owner] = path;
		else if ((ret || !a14_native_sn4_acked) &&
			 a14_usb_owners[owner] == path)
			a14_usb_owners[owner] = NULL;
	}
	a14_native_sn4_acked = false;
	a14_native_acv_acked = false;
	a14_native_mc0_acked = false;
	a14_native_dpu_fabric_acked = 0;
	a14_native_acv_reused = false;
	WRITE_ONCE(a14_native_vote_owner, NULL);
	WRITE_ONCE(a14_native_vote_usb4, A14_USB4_VOTE_NONE);
	WRITE_ONCE(a14_native_vote_camss, false);
	mutex_unlock(&a14_native_vote_lock);
}

static int qcom_icc_native_set_bw(struct icc_path *path, u32 avg, u32 peak,
				 bool camss, enum a14_usb4_vote_scope usb4,
				 int owner)
{
	int ret = a14_native_scope_begin(path, camss, usb4, owner);

	if (ret)
		return ret;
	ret = icc_set_bw(path, avg, peak);
	a14_native_scope_end(path, owner, ret, avg || peak);
	return ret;
}

#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
/* Exact native DWC3 memory paths share SN4 and the EBI endpoint. */
static const char * const a14_dwc3_memory_paths[] = {
	"xm_usb3_mp@x1e-usb-north-anoc.3407-ebi@x1e-mc-virt.3407",
	"xm_usb3_0@x1e-usb-south-anoc.3407-ebi@x1e-mc-virt.3407",
	"xm_usb3_1@x1e-usb-south-anoc.3407-ebi@x1e-mc-virt.3407",
};

int qcom_icc_a14_dwc3_owner(struct device *dev, struct icc_path *path)
{
	const char *name;
	int id;

	if (!dev || !path || dev->bus != &platform_bus_type || dev->of_node ||
	    !qcom_icc_a14_usb_handoff_board() ||
	    !device_property_read_bool(dev, "qcom,a14-native-usb") ||
	    strcmp(to_platform_device(dev)->name, "dwc3-qcom"))
		return -1;
	id = to_platform_device(dev)->id;
	name = icc_get_name(path);
	if (id < 0 || id >= ARRAY_SIZE(a14_dwc3_memory_paths) || !name ||
	    strcmp(name, a14_dwc3_memory_paths[id]))
		return -1;
	return id;
}

int qcom_icc_a14_dwc3_begin(struct device *dev, struct icc_path *path,
			   u32 avg, u32 peak)
{
	int id = qcom_icc_a14_dwc3_owner(dev, path);
	int ret;

	if (id < 0)
		return 0;
	if (!((!avg && !peak) || (avg == 240000 && peak == 700000) ||
	      (avg == 1000000 && peak == 2500000)))
		return -EINVAL;
	ret = a14_native_scope_begin(path, false, A14_USB4_VOTE_DWC3_MEMORY, id);
	return ret ? ret : id + 1;
}

int qcom_icc_a14_ddr_verify(void)
{
	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DDR_PERF &&
	    !a14_native_acv_acked && !a14_native_acv_reused)
		return -ENODATA;
	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_DPU_MEMORY &&
	    (!a14_native_acv_acked || !a14_native_mc0_acked ||
	     a14_native_dpu_fabric_acked != (BIT(0) | BIT(1))))
		return -ENODATA;
	if (qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_PCIE_MEMORY &&
	    (!a14_native_acv_acked || !a14_native_mc0_acked ||
	     a14_native_dpu_fabric_acked != (BIT(1) | BIT(2))))
		return -ENODATA;
	return 0;
}

int qcom_icc_a14_dwc3_verify(int token)
{
	/* A native USB4 memory path owns the same exclusive BCM. Do not
	 * report success to either USB owner without its checked transfer.
	 */
	if ((token > 0 ||
	     (qcom_icc_a14_usb_handoff_board() &&
	      qcom_icc_native_usb4_vote_scope() == A14_USB4_VOTE_MEMORY)) &&
	    !a14_native_sn4_acked)
		return -ENODATA;
	if (token > 0 && qcom_icc_a14_ddr_scope_available() &&
	    (!a14_native_acv_acked || !a14_native_mc0_acked ||
	     !(a14_native_dpu_fabric_acked & BIT(1))))
		return -ENODATA;
	return 0;
}

void qcom_icc_a14_dwc3_end(struct icc_path *path, int token, int ret, bool claim)
{
	if (token > 0)
		a14_native_scope_end(path, token - 1, ret, claim);
}

void qcom_icc_a14_usb_forget(struct icc_path *path)
{
	unsigned int i;

	if (!qcom_icc_a14_usb_handoff_board())
		return;
	mutex_lock(&a14_native_vote_lock);
	for (i = 0; i < A14_USB_OWNERS; i++)
		if (a14_usb_owners[i] == path)
			a14_usb_owners[i] = NULL;
	mutex_unlock(&a14_native_vote_lock);
}
#endif

#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH) && IS_BUILTIN(CONFIG_DRM_MSM)
#define A14_DPU_SRC "qnm_mdp@x1e-mmss-noc.3407"
#define A14_DPU_DST "ebi@x1e-mc-virt.3407"
static struct icc_path *a14_native_dpu_path;
static struct device *a14_native_dpu_dev;
static bool a14_native_dpu_touched;
struct a14_dpu_path_owner {
	struct device *dev;
	struct icc_path *path;
};

bool qcom_icc_a14_dpu_available(const struct device *dev)
{
	return dev && !dev->of_node && dev->bus == &platform_bus_type &&
	       !strcmp(dev_name(dev), "msm_dpu.0") && dev->parent &&
	       device_property_read_bool(dev, "qcom,a14-acpi-dpu-native") &&
	       device_property_read_bool(dev->parent, "qcom,a14-acpi-mdss") &&
	       qcom_icc_a14_ddr_scope_available();
}

bool qcom_icc_a14_dpu_owner(const struct device *dev, struct icc_path *path)
{
	const char *name;

	if (!qcom_icc_a14_dpu_available(dev) || IS_ERR_OR_NULL(path) ||
	    READ_ONCE(a14_native_dpu_path) != path || READ_ONCE(a14_native_dpu_dev) != dev)
		return false;
	name = icc_get_name(path);
	return name && !strcmp(name, A14_DPU_SRC "-" A14_DPU_DST);
}

int qcom_icc_a14_dpu_set_bw(struct device *dev, struct icc_path *path, u32 avg, u32 peak)
{
	if (!qcom_icc_a14_dpu_owner(dev, path))
		return -EPERM;
	WRITE_ONCE(a14_native_dpu_touched, true);
	return qcom_icc_native_set_bw(path, avg, peak, false, A14_USB4_VOTE_DPU_MEMORY, -1);
}

int qcom_icc_a14_dpu_enable(struct device *dev, struct icc_path *path, bool enable)
{
	int ret;

	if (!qcom_icc_a14_dpu_owner(dev, path))
		return -EPERM;
	ret = a14_native_scope_begin(path, false, A14_USB4_VOTE_DPU_MEMORY, -1);
	if (ret)
		return ret;
	WRITE_ONCE(a14_native_dpu_touched, true);
	ret = enable ? icc_enable(path) : icc_disable(path);
	a14_native_scope_end(path, -1, ret, enable);
	return ret;
}

static void a14_dpu_path_release(void *data)
{
	struct a14_dpu_path_owner *owner = data;
	int ret = 0;

	if (READ_ONCE(a14_native_dpu_touched))
		ret = qcom_icc_a14_dpu_set_bw(owner->dev, owner->path, 0, 0);

	if (ret)
		dev_err(owner->dev, "native display memory release failed: %d\n", ret);
	mutex_lock(&a14_native_vote_lock);
	if (a14_native_dpu_path == owner->path) {
		WRITE_ONCE(a14_native_dpu_path, NULL);
		WRITE_ONCE(a14_native_dpu_dev, NULL);
		WRITE_ONCE(a14_native_dpu_touched, false);
	}
	mutex_unlock(&a14_native_vote_lock);
	icc_put(owner->path);
}

struct icc_path *qcom_icc_a14_dpu_get(struct device *dev)
{
	struct a14_dpu_path_owner *owner;
	struct icc_path *path;
	const char *name;
	int ret;

	if (!qcom_icc_a14_dpu_available(dev))
		return ERR_PTR(-EPERM);
	owner = devm_kzalloc(dev, sizeof(*owner), GFP_KERNEL);
	if (!owner)
		return ERR_PTR(-ENOMEM);
	path = icc_get(dev, A14_DPU_SRC, A14_DPU_DST);
	if (IS_ERR_OR_NULL(path))
		return path ? path : ERR_PTR(-EPROBE_DEFER);
	name = icc_get_name(path);
	if (!name || strcmp(name, A14_DPU_SRC "-" A14_DPU_DST)) {
		icc_put(path);
		return ERR_PTR(-EINVAL);
	}
	mutex_lock(&a14_native_vote_lock);
	if (a14_native_dpu_path) {
		mutex_unlock(&a14_native_vote_lock);
		icc_put(path);
		return ERR_PTR(-EBUSY);
	}
	WRITE_ONCE(a14_native_dpu_touched, false);
	WRITE_ONCE(a14_native_dpu_dev, dev);
	WRITE_ONCE(a14_native_dpu_path, path);
	mutex_unlock(&a14_native_vote_lock);
	owner->dev = dev;
	owner->path = path;
	ret = devm_add_action_or_reset(dev, a14_dpu_path_release, owner);
	return ret ? ERR_PTR(ret) : path;
}
#endif

int qcom_icc_native_lpass_set_bw(struct icc_path *path, u32 avg, u32 peak);

int qcom_icc_native_lpass_set_bw(struct icc_path *path, u32 avg, u32 peak)
{
	if (!qcom_icc_native_lpass_scoped())
		return -EPERM;
	if (IS_ERR_OR_NULL(path) || avg > peak || peak > 25000)
		return -EINVAL;

	return qcom_icc_native_set_bw(path, avg, peak, false, A14_USB4_VOTE_NONE, -1);
}
EXPORT_SYMBOL_GPL(qcom_icc_native_lpass_set_bw);

static const struct {
	const char *src;
	const char *dst;
	u32 max_bw;
} a14_camss_paths[] = {
	{ "chm_apps@x1e-gem-noc.3407", "qhs_camera_cfg@x1e-cnoc-cfg.3407", 300000 },
	{ "qnm_camnoc_hf@x1e-mmss-noc.3407", "ebi@x1e-mc-virt.3407", 2097152 },
	{ "qnm_camnoc_sf@x1e-mmss-noc.3407", "ebi@x1e-mc-virt.3407", 2097152 },
	{ "qnm_camnoc_icp@x1e-mmss-noc.3407", "ebi@x1e-mc-virt.3407", 2097152 },
};

static int qcom_icc_a14_camss_check(struct device *dev, unsigned int index)
{
	const struct qcom_a14_camss_platform_data *data = dev_get_platdata(dev);

	if (!qcom_icc_native_lpass_scoped() || dev->of_node ||
	    strcmp(dev_name(dev), "a14-camss-acpi") || !data ||
	    !data->rgb_resources)
		return -EPERM;
	if (index >= ARRAY_SIZE(a14_camss_paths))
		return -EINVAL;

	return 0;
}

#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
bool qcom_icc_a14_camss_hf_available(struct device *dev)
{
	return dev && dev->bus == &platform_bus_type && device_is_bound(dev) &&
	       !qcom_icc_a14_camss_check(dev, 1);
}
#endif

struct icc_path *qcom_icc_a14_camss_get(struct device *dev, unsigned int index)
{
	int ret = qcom_icc_a14_camss_check(dev, index);

	if (ret)
		return ERR_PTR(ret);

	return icc_get(dev, a14_camss_paths[index].src, a14_camss_paths[index].dst);
}

int qcom_icc_a14_camss_set_bw(struct device *dev, unsigned int index,
			     struct icc_path *path, u32 avg, u32 peak)
{
	char expected[64];
	const char *name;
	int ret = qcom_icc_a14_camss_check(dev, index);

	if (ret)
		return ret;
	if (IS_ERR_OR_NULL(path) || avg > peak ||
	    peak > a14_camss_paths[index].max_bw)
		return -EINVAL;

	name = icc_get_name(path);
	snprintf(expected, sizeof(expected), "%s-%s",
		 a14_camss_paths[index].src, a14_camss_paths[index].dst);
	if (!name || strcmp(name, expected))
		return -EINVAL;

	return qcom_icc_native_set_bw(path, avg, peak, true, A14_USB4_VOTE_NONE, -1);
}

/* ACPI providers register unique, provider-qualified node names. */
#define A14_USB4_MEM_SRC(n) "xm_usb4_" #n "@x1e-usb-south-anoc.3407"
#define A14_USB4_MEM_DST "ebi@x1e-mc-virt.3407"
#define A14_USB4_CFG_SRC "chm_apps@x1e-gem-noc.3407"
#define A14_USB4_CFG_DST(n) "qhs_usb4_" #n "_cfg@x1e-cnoc-cfg.3407"

static const struct {
	const char *src;
	const char *dst;
	const char *name;
	u32 avg, peak;
} a14_usb4_paths[2][2] = {
	{
		{ A14_USB4_MEM_SRC(0), A14_USB4_MEM_DST,
			A14_USB4_MEM_SRC(0) "-" A14_USB4_MEM_DST, 671089, 671089 },
		{ A14_USB4_CFG_SRC, A14_USB4_CFG_DST(0),
			A14_USB4_CFG_SRC "-" A14_USB4_CFG_DST(0), 400000, 0 },
	}, {
		{ A14_USB4_MEM_SRC(1), A14_USB4_MEM_DST,
			A14_USB4_MEM_SRC(1) "-" A14_USB4_MEM_DST, 671089, 671089 },
		{ A14_USB4_CFG_SRC, A14_USB4_CFG_DST(1),
			A14_USB4_CFG_SRC "-" A14_USB4_CFG_DST(1), 400000, 0 },
	},
};

static int qcom_icc_a14_usb4_check(struct device *dev, unsigned int port)
{
	if (!dev || port >= ARRAY_SIZE(a14_usb4_paths) ||
		dev->bus != &platform_bus_type || dev->of_node ||
		strcmp(to_platform_device(dev)->name, "qcom_usb4") ||
		to_platform_device(dev)->id != port ||
		!device_property_read_bool(dev, "qcom,a14-usb4-three-irqs"))
		return -EINVAL;
	if (!qcom_icc_native_lpass_scoped())
		return -EPERM;
	return 0;
}

struct icc_path *qcom_icc_a14_usb4_get(struct device *dev, unsigned int port,
				bool config)
{
	int ret = qcom_icc_a14_usb4_check(dev, port);

	if (ret)
		return ERR_PTR(ret);
	return icc_get(dev, a14_usb4_paths[port][config].src,
					a14_usb4_paths[port][config].dst);
}

int qcom_icc_a14_usb4_set_bw(struct device *dev, unsigned int port,
				bool config, struct icc_path *path, bool active)
{
	const char *name;
	int ret = qcom_icc_a14_usb4_check(dev, port);

	if (ret) {
		if (dev)
			dev_err(dev, "USB4 ICC %s %s admission failed: %d\n",
				config ? "config" : "memory",
				active ? "activate" : "release", ret);
		return ret;
	}
	if (IS_ERR_OR_NULL(path)) {
		dev_err(dev, "USB4 ICC missing %s path\n",
			config ? "config" : "memory");
		return -EINVAL;
	}
	name = icc_get_name(path);
	if (!name || strcmp(name, a14_usb4_paths[port][config].name)) {
		dev_err(dev, "USB4 ICC %s path identity mismatch\n",
			config ? "config" : "memory");
		return -EINVAL;
	}

	ret = qcom_icc_native_set_bw(path,
			active ? a14_usb4_paths[port][config].avg : 0,
			active ? a14_usb4_paths[port][config].peak : 0, false,
			config ? A14_USB4_VOTE_CONFIG : A14_USB4_VOTE_MEMORY,
			!config && qcom_icc_a14_usb_handoff_board() ? port + 3 : -1);
	if (ret)
		dev_err(dev, "USB4 ICC %s %s constraints failed: %d\n",
			config ? "config" : "memory",
			active ? "activate" : "release", ret);
	return ret;
}

/* QNOC QoS */
#define QOSGEN_MAINCTL_LO(p, qp)	(0x8 + (p->port_offsets[qp]))
#define QOS_SLV_URG_MSG_EN_MASK		GENMASK(3, 3)
#define QOS_DFLT_PRIO_MASK		GENMASK(6, 4)
#define QOS_DISABLE_MASK		GENMASK(24, 24)

/**
 * qcom_icc_set_qos - initialize static QoS configurations
 * @qp: qcom icc provider to which @node belongs
 * @node: qcom icc node to operate on
 */
static void qcom_icc_set_qos(struct qcom_icc_provider *qp,
			     struct qcom_icc_node *node)
{
	const struct qcom_icc_qosbox *qos = node->qosbox;
	int port;

	for (port = 0; port < qos->num_ports; port++) {
		regmap_update_bits(qp->regmap, QOSGEN_MAINCTL_LO(qos, port),
				   QOS_DISABLE_MASK,
				   FIELD_PREP(QOS_DISABLE_MASK, qos->prio_fwd_disable));

		regmap_update_bits(qp->regmap, QOSGEN_MAINCTL_LO(qos, port),
				   QOS_DFLT_PRIO_MASK,
				   FIELD_PREP(QOS_DFLT_PRIO_MASK, qos->prio));

		regmap_update_bits(qp->regmap, QOSGEN_MAINCTL_LO(qos, port),
				   QOS_SLV_URG_MSG_EN_MASK,
				   FIELD_PREP(QOS_SLV_URG_MSG_EN_MASK, qos->urg_fwd));
	}
}

/**
 * qcom_icc_pre_aggregate - cleans up stale values from prior icc_set
 * @node: icc node to operate on
 */
void qcom_icc_pre_aggregate(struct icc_node *node)
{
	size_t i;
	struct qcom_icc_node *qn;
	struct qcom_icc_provider *qp;

	qn = node->data;
	qp = to_qcom_provider(node->provider);

	for (i = 0; i < QCOM_ICC_NUM_BUCKETS; i++) {
		qn->sum_avg[i] = 0;
		qn->max_peak[i] = 0;
	}

	for (i = 0; i < qn->num_bcms; i++)
		qcom_icc_bcm_voter_add(qp->voter, qn->bcms[i]);
}
EXPORT_SYMBOL_GPL(qcom_icc_pre_aggregate);

/**
 * qcom_icc_aggregate - aggregate bw for buckets indicated by tag
 * @node: node to aggregate
 * @tag: tag to indicate which buckets to aggregate
 * @avg_bw: new bw to sum aggregate
 * @peak_bw: new bw to max aggregate
 * @agg_avg: existing aggregate avg bw val
 * @agg_peak: existing aggregate peak bw val
 */
int qcom_icc_aggregate(struct icc_node *node, u32 tag, u32 avg_bw,
		       u32 peak_bw, u32 *agg_avg, u32 *agg_peak)
{
	size_t i;
	struct qcom_icc_node *qn;

	qn = node->data;

	if (!node->provider->dev->of_node && qcom_icc_native_lpass_scoped()) {
		if (!(tag & A14_NATIVE_SCOPED_TAG))
			return 0;
		if ((tag & A14_NATIVE_DWC3_TAG) &&
		    strcmp(node->name, "qnm_usb_anoc@x1e-system-noc.3407") &&
		    !(qcom_icc_a14_ddr_scope_available() &&
		      (!strcmp(node->name, "ebi@x1e-mc-virt.3407") ||
	       !strcmp(node->name, "qns_llcc@x1e-gem-noc.3407"))))
			return 0;
		if ((tag & A14_NATIVE_PCIE_TAG) &&
		    (!qcom_icc_a14_ddr_scope_available() ||
		     (strcmp(node->name, "qns_pcie_mem_noc@a14-pcie-mem.3407") &&
		      strcmp(node->name, "qns_llcc@x1e-gem-noc.3407") &&
		      strcmp(node->name, "ebi@x1e-mc-virt.3407"))))
			return 0;
		if ((tag & A14_NATIVE_DPU_TAG) &&
		    (!qcom_icc_a14_ddr_scope_available() ||
		     (strcmp(node->name, "qns_mem_noc_hf@x1e-mmss-noc.3407") &&
		      strcmp(node->name, "qns_llcc@x1e-gem-noc.3407") &&
		      strcmp(node->name, "ebi@x1e-mc-virt.3407"))))
			return 0;
	}

	if (!tag)
		tag = QCOM_ICC_TAG_ALWAYS;

	for (i = 0; i < QCOM_ICC_NUM_BUCKETS; i++) {
		if (tag & BIT(i)) {
			qn->sum_avg[i] += avg_bw;
			qn->max_peak[i] = max_t(u32, qn->max_peak[i], peak_bw);
		}

		if (node->init_avg || node->init_peak) {
			qn->sum_avg[i] = max_t(u64, qn->sum_avg[i], node->init_avg);
			qn->max_peak[i] = max_t(u64, qn->max_peak[i], node->init_peak);
		}
	}

	*agg_avg += avg_bw;
	*agg_peak = max_t(u32, *agg_peak, peak_bw);

	return 0;
}
EXPORT_SYMBOL_GPL(qcom_icc_aggregate);

/**
 * qcom_icc_set - set the constraints based on path
 * @src: source node for the path to set constraints on
 * @dst: destination node for the path to set constraints on
 *
 * Return: 0 on success, or an error code otherwise
 */
int qcom_icc_set(struct icc_node *src, struct icc_node *dst)
{
	struct qcom_icc_provider *qp;
	struct icc_node *node;

	if (!src)
		node = dst;
	else
		node = src;

	qp = to_qcom_provider(node->provider);
	/* Native modes 0 and 1 register the USB graph without touching
	 * firmware-owned BCM resources. ICC consumers can still establish
	 * topology and request bandwidth for host initialization.
	 */
	if (!qp->dev->of_node &&
	    device_property_read_bool(qp->dev, "qcom,a14-native-icc") &&
	    !qcom_icc_native_rpmh_writes_enabled()) {
		if (qcom_icc_native_lpass_scoped())
			qcom_icc_bcm_voter_discard(qp->voter);
		return 0;
	}

	return qcom_icc_bcm_voter_commit(qp->voter);
}
EXPORT_SYMBOL_GPL(qcom_icc_set);

static int qcom_icc_get_bw(struct icc_node *node, u32 *avg, u32 *peak)
{
	struct qcom_icc_node *qn = node->data;
	u32 avg_max = 0;
	u32 peak_max = 0;
	u64 x, y;
	int i;

	if (!qn->num_bcms) {
		*avg = INT_MAX;
		*peak = INT_MAX;

		return 0;
	}

	for (i = 0; i < qn->num_bcms; ++i) {
		struct qcom_icc_bcm *bcm = qn->bcms[i];

		/* Use AMC vote for boot-up */
		x = bcm->vote_x[QCOM_ICC_BUCKET_AMC];
		y = bcm->vote_y[QCOM_ICC_BUCKET_AMC];

		/* Consider enable mask and convert to INT_MAX */
		if (bcm->enable_mask) {
			if (x & bcm->enable_mask)
				avg_max = INT_MAX;
			if (y & bcm->enable_mask)
				peak_max = INT_MAX;
		} else {
			if (x) {
				x *= le32_to_cpu(bcm->aux_data.unit);
				do_div(x, bcm->vote_scale);
				x *= qn->buswidth * qn->channels;
				do_div(x, le16_to_cpu(bcm->aux_data.width));

				avg_max = max(avg_max, x);
			}

			if (y) {
				y *= le32_to_cpu(bcm->aux_data.unit);
				do_div(y, bcm->vote_scale);
				y *= qn->buswidth;
				do_div(y, le16_to_cpu(bcm->aux_data.width));

				peak_max = max(peak_max, y);
			}
		}
	}

	*avg = avg_max;
	*peak = peak_max;

	return 0;
}

/**
 * qcom_icc_bcm_init - populates bcm aux data and connect qnodes
 * @bcm: bcm to be initialized
 * @dev: associated provider device
 *
 * Return: 0 on success, or an error code otherwise
 */
int qcom_icc_bcm_init(struct qcom_icc_bcm *bcm, struct device *dev)
{
	struct qcom_icc_node *qn;
	const struct bcm_db *data;
	size_t data_count;
	int i;

	/* BCM is already initialised*/
	if (bcm->addr)
		return 0;

	bcm->addr = cmd_db_read_addr(bcm->name);
	if (!bcm->addr) {
		dev_err(dev, "%s could not find RPMh address\n",
			bcm->name);
		return -EINVAL;
	}

	data = cmd_db_read_aux_data(bcm->name, &data_count);
	if (IS_ERR(data)) {
		dev_err(dev, "%s command db read error (%ld)\n",
			bcm->name, PTR_ERR(data));
		return PTR_ERR(data);
	}
	if (!data_count) {
		dev_err(dev, "%s command db missing or partial aux data\n",
			bcm->name);
		return -EINVAL;
	}

	bcm->aux_data = *data;
	INIT_LIST_HEAD(&bcm->list);
	INIT_LIST_HEAD(&bcm->ws_list);

	if (!bcm->vote_scale)
		bcm->vote_scale = 1000;

	/* Link Qnodes to their respective BCMs */
	for (i = 0; i < bcm->num_nodes; i++) {
		qn = bcm->nodes[i];
		qn->bcms[qn->num_bcms] = bcm;
		qn->num_bcms++;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(qcom_icc_bcm_init);

/**
 * qcom_icc_rpmh_configure_qos - configure QoS parameters
 * @qp: qcom icc provider associated with QoS endpoint nodes
 *
 * Return: 0 on success, or an error code otherwise
 */
static int qcom_icc_rpmh_configure_qos(struct qcom_icc_provider *qp)
{
	struct qcom_icc_node *qnode;
	size_t i;
	int ret;

	ret = clk_bulk_prepare_enable(qp->num_clks, qp->clks);
	if (ret)
		return ret;

	for (i = 0; i < qp->num_nodes; i++) {
		qnode = qp->nodes[i];
		if (!qnode)
			continue;

		if (qnode->qosbox)
			qcom_icc_set_qos(qp, qnode);
	}

	clk_bulk_disable_unprepare(qp->num_clks, qp->clks);

	return ret;
}

/* Native ACPI clients retain their firmware contracts in the BCM voter.
 * Replaying a hardware snapshot as a request from every logical node would
 * rescale the same vote and submit it during topology registration. Only real
 * consumers may change the native aggregate; DT keeps its boot handover path.
 */
static int qcom_icc_native_get_bw(struct icc_node *node, u32 *avg, u32 *peak)
{
	/* No bootstrap replay of firmware-owned active votes. */
	(void)node;
	*avg = 0;
	*peak = 0;
	return 0;
}

static int qcom_icc_rpmh_probe_desc(struct platform_device *pdev,
				    const struct qcom_icc_desc *desc)
{
	struct device *dev = &pdev->dev;
	struct icc_onecell_data *data;
	struct icc_provider *provider;
	struct qcom_icc_node * const *qnodes, *qn;
	struct qcom_icc_provider *qp;
	struct icc_node *node;
	size_t num_nodes, i, j;
	int ret;

	if (!desc)
		desc = of_device_get_match_data(dev);
	if (!desc && !dev->of_node &&
	    device_property_read_bool(dev, "qcom,a14-native-icc") &&
	    platform_get_device_id(pdev))
		desc = (void *)platform_get_device_id(pdev)->driver_data;
	if (!desc)
		return -EINVAL;

	qnodes = desc->nodes;
	num_nodes = desc->num_nodes;

	qp = devm_kzalloc(dev, sizeof(*qp), GFP_KERNEL);
	if (!qp)
		return -ENOMEM;

	data = devm_kzalloc(dev, struct_size(data, nodes, num_nodes), GFP_KERNEL);
	if (!data)
		return -ENOMEM;
	data->num_nodes = num_nodes;

	provider = &qp->provider;
	provider->dev = dev;
	provider->set = qcom_icc_set;
	/*
	 * Programming the QoS registers below requires the NoC to be clocked,
	 * which during probe is only guaranteed by the INT_MAX initial votes
	 * the interconnect core applies when get_bw() is absent.
	 */
	if (!dev->of_node)
		provider->get_bw = qcom_icc_native_get_bw;
	else if (!desc->config)
		provider->get_bw = qcom_icc_get_bw;
	provider->pre_aggregate = qcom_icc_pre_aggregate;
	provider->aggregate = qcom_icc_aggregate;
	provider->xlate_extended = qcom_icc_xlate_extended;
	provider->data = data;

	icc_provider_init(provider);

	qp->dev = dev;
	qp->bcms = desc->bcms;
	qp->nodes = desc->nodes;
	qp->num_bcms = desc->num_bcms;
	qp->num_nodes = desc->num_nodes;

	if (!dev->of_node &&
	    device_property_read_bool(dev, "qcom,a14-native-icc"))
		dev_info(dev, "native ICC mode %u: %s\n",
			 a14_native_icc_mode,
			 a14_native_icc_mode == 0 ? "passive topology, no RPMh I/O" :
			 a14_native_icc_mode == 1 ? "RPMh read-only test" :
			 a14_native_icc_mode == 2 ? "global active RPMh votes" :
			 "passive topology, scoped LPASS requests");

	qp->voter = of_bcm_voter_get(qp->dev, NULL);
	if (IS_ERR(qp->voter))
		return PTR_ERR(qp->voter);

	for (i = 0; i < qp->num_bcms; i++) {
		/* Topology-only mode does not require BCM command DB access,
		 * node-to-BCM links, any RPMh command, or firmware resources.
		 */
		if (!dev->of_node && a14_native_icc_mode == 0)
			continue;
		ret = qcom_icc_bcm_init(qp->bcms[i], dev);
		if (ret)
			return ret;
		if (!dev->of_node && qcom_icc_native_lpass_scoped())
			continue;
		/* DT owns boot votes; native ACPI uses firmware-owned votes.
		 * An RPMh read is itself a TCS transaction and may block firmware
		 * initialization. Never issue it in passive mode.
		 */
		if (!dev->of_node && a14_native_icc_mode == 0)
			continue;
		if (!dev->of_node)
			dev_info(dev, "native ICC: reading %s\n", qp->bcms[i]->name);
		ret = qcom_icc_bcm_read_bw(qp->voter, qp->bcms[i]);
		if (ret && !dev->of_node)
			return ret;
	}

	for (i = 0; i < num_nodes; i++) {
		qn = qnodes[i];
		if (!qn)
			continue;

		if (!qn->node)
			qn->node = icc_node_create_dyn();

		node = qn->node;
		if (IS_ERR(node)) {
			ret = PTR_ERR(node);
			goto err_remove_nodes;
		}

		ret = icc_node_set_name(node, provider, qn->name);
		if (ret) {
			icc_node_destroy(node->id);
			goto err_remove_nodes;
		}

		node->data = qn;
		icc_node_add(node, provider);

		for (j = 0; j < qn->num_links; j++)
			icc_link_nodes(node, &qn->link_nodes[j]->node);

		data->nodes[i] = node;
	}

	/* No native QoS MMIO until exclusive ownership is established.
	 * The firmware can keep configuring QoS while we discover USB.
	 */
	if (desc->config && dev->of_node) {
		struct resource *res;
		void __iomem *base;

		/* Try parent's regmap first */
		qp->regmap = dev_get_regmap(dev->parent, NULL);
		if (!qp->regmap) {
			base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
			if (IS_ERR(base))
				goto skip_qos_config;

			qp->regmap = devm_regmap_init_mmio(dev, base, desc->config);
			if (IS_ERR(qp->regmap)) {
				dev_info(dev, "Skipping QoS, regmap failed; %ld\n",
					 PTR_ERR(qp->regmap));
				goto skip_qos_config;
			}
		}

		qp->num_clks = devm_clk_bulk_get_all(qp->dev, &qp->clks);
		if (qp->num_clks == -EPROBE_DEFER)
			return dev_err_probe(dev, qp->num_clks, "Failed to get QoS clocks\n");

		if (qp->num_clks < 0 || (!qp->num_clks && desc->qos_requires_clocks)) {
			dev_info(dev, "Skipping QoS, failed to get clk: %d\n", qp->num_clks);
			goto skip_qos_config;
		}

		ret = qcom_icc_rpmh_configure_qos(qp);
		if (ret)
			dev_info(dev, "Failed to program QoS: %d\n", ret);
	}

skip_qos_config:
	ret = icc_provider_register(provider);
	if (ret)
		goto err_remove_nodes;

	platform_set_drvdata(pdev, qp);
	if (!dev->of_node)
		dev_info(dev, "native ICC: registered %zu slots; no boot votes\n",
			 num_nodes);
	/* Native shared-floor contracts remain valid until reboot. */
	if (!dev->of_node)
		__module_get(dev->driver->owner);

	/* Populate child NoC devices if any */
	if (of_get_child_count(dev->of_node) > 0) {
		ret = of_platform_populate(dev->of_node, NULL, NULL, dev);
		if (ret)
			goto err_deregister_provider;
	}

	return 0;

err_deregister_provider:
	icc_provider_deregister(provider);
err_remove_nodes:
	icc_nodes_remove(provider);

	return ret;
}
int qcom_icc_rpmh_probe(struct platform_device *pdev)
{
	return qcom_icc_rpmh_probe_desc(pdev, NULL);
}
EXPORT_SYMBOL_GPL(qcom_icc_rpmh_probe);

#if IS_BUILTIN(CONFIG_PCI) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
/* X1E80100 PCI4 and PCI6a paths, joined to the existing GEM provider. */
static struct qcom_icc_node a14_pcie_center = {
	.name = "qns_pcie_mem_noc", .channels = 1, .buswidth = 64, .num_links = 1,
	.link_nodes = { NULL },
};
static struct qcom_icc_node a14_pcie_north_in = {
	.name = "qnm_pcie_north_gem_noc", .channels = 1, .buswidth = 64,
	.num_links = 1, .link_nodes = { &a14_pcie_center },
};
static struct qcom_icc_node a14_pcie_south_in = {
	.name = "qnm_pcie_south_gem_noc", .channels = 1, .buswidth = 64,
	.num_links = 1, .link_nodes = { &a14_pcie_center },
};
static struct qcom_icc_node a14_pcie_north_out = {
	.name = "qns_pcie_north_gem_noc", .channels = 1, .buswidth = 64,
	.num_links = 1, .link_nodes = { &a14_pcie_north_in },
};
static struct qcom_icc_node a14_pcie_south_out = {
	.name = "qns_pcie_south_gem_noc", .channels = 1, .buswidth = 64,
	.num_links = 1, .link_nodes = { &a14_pcie_south_in },
};
static struct qcom_icc_node a14_pcie4 = {
	.name = "xm_pcie_4", .channels = 1, .buswidth = 8,
	.num_links = 1, .link_nodes = { &a14_pcie_north_out },
};
static struct qcom_icc_node a14_pcie6 = {
	.name = "xm_pcie_6a", .channels = 1, .buswidth = 32,
	.num_links = 1, .link_nodes = { &a14_pcie_south_out },
};
static struct qcom_icc_bcm a14_pc0 = {
	.name = "PC0", .num_nodes = 1, .nodes = { &a14_pcie_center },
};
static struct qcom_icc_node * const a14_pcie_nodes[] = {
	&a14_pcie4, &a14_pcie6, &a14_pcie_north_out, &a14_pcie_south_out,
	&a14_pcie_north_in, &a14_pcie_south_in, &a14_pcie_center,
};
static struct qcom_icc_bcm * const a14_pcie_bcms[] = { &a14_pc0 };
static const struct qcom_icc_desc a14_pcie_desc = {
	.nodes = a14_pcie_nodes, .num_nodes = ARRAY_SIZE(a14_pcie_nodes),
	.bcms = a14_pcie_bcms, .num_bcms = ARRAY_SIZE(a14_pcie_bcms),
};
static const struct {
	int segment;
	const char *acpi_path, *src;
	enum pci_bus_speed speed;
	enum pcie_link_width width;
} a14_pcie_contracts[] = {
	{ 4, "\\_SB_.PCI4.RP1_", "xm_pcie_4@a14-pcie-mem.3407", PCIE_SPEED_8_0GT, PCIE_LNK_X2 },
	{ 6, "\\_SB_.PCI6.RP1_", "xm_pcie_6a@a14-pcie-mem.3407", PCIE_SPEED_16_0GT, PCIE_LNK_X4 },
};
struct a14_pcie_owner {
	struct pci_dev *port;
	struct icc_path *path;
	bool acknowledged, active, quarantined, sleep_quiescent;
};
static struct a14_pcie_owner a14_pcie_owners[ARRAY_SIZE(a14_pcie_contracts)];
static DEFINE_MUTEX(a14_pcie_lock);
static bool a14_pcie_ready;
static bool a14_pcie_attempted;

static int a14_pcie_owner_index(struct pci_dev *port)
{
	unsigned int i;
	acpi_handle handle;

	if (!port || !port->bus || !qcom_icc_a14_ddr_scope_available() ||
	    port->vendor != 0x17cb || port->device != 0x0111 ||
	    port->bus->number || port->devfn || !pci_is_pcie(port) ||
	    pci_pcie_type(port) != PCI_EXP_TYPE_ROOT_PORT ||
	    !ACPI_HANDLE(&port->dev))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(a14_pcie_contracts); i++)
		if (pci_domain_nr(port->bus) == a14_pcie_contracts[i].segment &&
		    ACPI_SUCCESS(acpi_get_handle(NULL, (acpi_string)a14_pcie_contracts[i].acpi_path, &handle)) &&
		    handle == ACPI_HANDLE(&port->dev))
			return i;
	return -ENODEV;
}

/* Same encoding and units as the native Qualcomm PCIe interconnect driver. */
static int a14_pcie_peak(enum pci_bus_speed speed, unsigned int width, u32 *peak)
{
	unsigned int mbps;

	switch (speed) {
	case PCIE_SPEED_2_5GT: mbps = 2500 * 8 / 10; break;
	case PCIE_SPEED_5_0GT: mbps = 5000 * 8 / 10; break;
	case PCIE_SPEED_8_0GT: mbps = 8000 * 128 / 130; break;
	case PCIE_SPEED_16_0GT: mbps = 16000 * 128 / 130; break;
	default: return -EINVAL;
	}
	if (width != 1 && width != 2 && width != 4)
		return -EINVAL;
	*peak = width * Mbps_to_icc(mbps);
	return 0;
}

int qcom_icc_a14_pcie_update(struct pci_dev *port, bool active)
{
	struct a14_pcie_owner *owner;
	enum pci_bus_speed speed;
	enum pcie_link_width width;
	int index, ret = 0;
	u32 peak = 0;

	if (!smp_load_acquire(&a14_pcie_ready))
		return 0;
	index = a14_pcie_owner_index(port);
	if (index < 0)
		return 0;
	mutex_lock(&a14_pcie_lock);
	owner = &a14_pcie_owners[index];
	if (owner->quarantined || (owner->port && owner->port != port)) {
		ret = -EBUSY;
		goto out;
	}
	if (!active && !owner->path)
		goto out;
	owner->sleep_quiescent = false;
	owner->acknowledged = false;
	if (active) {
		speed = pcie_get_speed_cap(port);
		width = pcie_get_width_cap(port);
		if (speed != a14_pcie_contracts[index].speed ||
		    width != a14_pcie_contracts[index].width) {
			ret = -ERANGE;
			goto out;
		}
		ret = a14_pcie_peak(speed, width, &peak);
		if (ret)
			goto out;
	}
	if (!owner->path) {
		struct icc_path *path;

		path = icc_get(&port->dev, a14_pcie_contracts[index].src,
			       "ebi@x1e-mc-virt.3407");
		if (IS_ERR_OR_NULL(path)) {
			ret = path ? PTR_ERR(path) : -ENODATA;
			goto out;
		}
		if (!icc_a14_pcie_path_matches(path, &port->dev, a14_pcie_contracts[index].segment)) {
			icc_put(path);
			ret = -EINVAL;
			goto out;
		}
		owner->path = path;
		owner->port = pci_dev_get(port);
	}
	ret = qcom_icc_native_set_bw(owner->path, 0, peak, false,
				     A14_USB4_VOTE_PCIE_MEMORY, -1);
	owner->acknowledged = !ret;
	if (!ret) {
		owner->active = active;
		dev_dbg(&port->dev, "native PCIe memory: checked peak %u kB/s\n", peak);
	}
out:
	if (ret)
		dev_warn_ratelimited(&port->dev, "native PCIe memory vote failed: %d\n", ret);
	mutex_unlock(&a14_pcie_lock);
	return ret;
}

#ifdef CONFIG_PM_SLEEP
struct a14_pcie_sleep_check {
	struct pci_dev *port;
	unsigned int count;
	bool safe;
};

#if IS_ENABLED(CONFIG_MHI_BUS)
struct a14_mhi_sleep_check {
	struct device *endpoint;
	unsigned int count;
	bool safe;
};

/* The MHI controller is a direct child of the exact WLAN endpoint.
 * Consult the completed device and host M3 transition, not a successful
 * wrapper return or a generic PCI D-state. No controller MMIO is needed.
 */
static int a14_pcie_mhi_sleep_child(struct device *dev, void *data)
{
	struct a14_mhi_sleep_check *check = data;
	struct mhi_device *mdev;
	struct mhi_controller *ctrl;
	unsigned long flags;

	if (!dev->bus || strcmp(dev->bus->name, "mhi"))
		return 0;
	check->count++;
	mdev = to_mhi_device(dev);
	if (mdev->dev_type != MHI_DEVICE_CONTROLLER || !mdev->mhi_cntrl)
		return 0;
	ctrl = mdev->mhi_cntrl;
	if (ctrl->cntrl_dev != check->endpoint || ctrl->mhi_dev != mdev)
		return 0;
	read_lock_irqsave(&ctrl->pm_lock, flags);
	check->safe = !ctrl->no_m3 && ctrl->dev_state == MHI_STATE_M3 &&
		      ctrl->pm_state == MHI_PM_M3 && !atomic_read(&ctrl->dev_wake) &&
		      !atomic_read(&ctrl->pending_pkts);
	read_unlock_irqrestore(&ctrl->pm_lock, flags);
	dev_info(check->endpoint, "native PCIe sleep MHI M3 proof: %u\n", check->safe);
	return 0;
}
#endif

static bool a14_pcie_wlan_quiescent(struct pci_dev *pdev)
{
#if IS_ENABLED(CONFIG_MHI_BUS)
	struct a14_mhi_sleep_check check = { .endpoint = &pdev->dev };

	if (!pdev->driver || strcmp(pdev->driver->name, "ath12k_wifi7_pci"))
		return false;
	device_for_each_child(&pdev->dev, &check, a14_pcie_mhi_sleep_child);
	return check.count == 1 && check.safe;
#else
	return false;
#endif
}

static bool a14_pcie_endpoint_quiescent(struct pci_dev *pdev, struct pci_dev *port)
{
	bool d3, safe = false;
	int segment = pci_domain_nr(port->bus);

	if (!pdev->bus || pdev->bus != port->subordinate || pdev->bus->number != 1 ||
	    pdev->devfn || pdev->subordinate || !pdev->dev.power.is_suspended ||
	    !pdev->driver)
		return false;
	d3 = pdev->current_state == PCI_D3hot || pdev->current_state == PCI_D3cold;
	if (segment == 4 && pdev->vendor == 0x17cb && pdev->device == 0x1107 &&
	    !strcmp(pdev->driver->name, "ath12k_wifi7_pci")) {
		safe = a14_pcie_wlan_quiescent(pdev);
		/* MHI M3 uses a separate wake signal. Keep the wake TCS vote. */
	} else if (segment == 6 && pdev->vendor == 0x1344 && pdev->device == 0x5425 &&
		   !strcmp(pdev->driver->name, "nvme") && !device_may_wakeup(&pdev->dev) &&
		   !device_wakeup_path(&pdev->dev)) {
		safe = d3 || nvme_a14_sleep_quiescent(pdev);
	} else {
		return false;
	}
	dev_info(&pdev->dev, "native PCIe sleep endpoint proof: %u (PCI state %d, wake %u)\n",
		 safe, pdev->current_state, device_may_wakeup(&pdev->dev));
	return safe;
}

static int a14_pcie_sleep_child(struct pci_dev *pdev, void *data)
{
	struct a14_pcie_sleep_check *check = data;

	check->count++;
	if (!a14_pcie_endpoint_quiescent(pdev, check->port))
		check->safe = false;
	return 0;
}

static bool a14_pcie_system_quiescent(struct pci_dev *port)
{
	struct a14_pcie_sleep_check check = { .port = port, .safe = true };

	if (!port->subordinate || !port->dev.power.is_suspended)
		return false;
	if (pci_domain_nr(port->bus) == 6 &&
	    (device_may_wakeup(&port->dev) || device_wakeup_path(&port->dev)))
		return false;
	pci_walk_bus(port->subordinate, a14_pcie_sleep_child, &check);
	return check.safe && check.count == 1;
}
#endif

bool qcom_icc_a14_pcie_sleep_owner(const struct device *dev)
{
	unsigned int i;

	if (qcom_icc_native_usb4_vote_scope() != A14_USB4_VOTE_PCIE_MEMORY)
		return false;
	lockdep_assert_held(&a14_pcie_lock);
	for (i = 0; i < ARRAY_SIZE(a14_pcie_owners); i++) {
		struct a14_pcie_owner *owner = &a14_pcie_owners[i];

		if (owner->port && &owner->port->dev == dev)
			return owner->path && owner->acknowledged &&
			       !owner->quarantined && owner->sleep_quiescent;
	}
	return false;
}

/* System sleep is not runtime D3. Keep the active and wake demand unchanged. */
int qcom_icc_a14_pcie_system_update(struct pci_dev *port, bool sleep)
{
	struct a14_pcie_owner *owner;
	bool quiescent = false;
	int index, ret = 0;
	u32 peak = 0;

	if (!smp_load_acquire(&a14_pcie_ready))
		return 0;
	index = a14_pcie_owner_index(port);
	if (index < 0)
		return 0;
#ifdef CONFIG_PM_SLEEP
	if (sleep)
		quiescent = a14_pcie_system_quiescent(port);
#endif
	mutex_lock(&a14_pcie_lock);
	owner = &a14_pcie_owners[index];
	if (!owner->path)
		goto out;
	if (owner->quarantined || owner->port != port) {
		ret = -EBUSY;
		goto out;
	}
	if (owner->active) {
		ret = a14_pcie_peak(a14_pcie_contracts[index].speed,
				    a14_pcie_contracts[index].width, &peak);
		if (ret)
			goto out;
	}
	owner->sleep_quiescent = quiescent && owner->acknowledged;
	ret = qcom_icc_native_set_bw(owner->path, 0, peak, false,
				     A14_USB4_VOTE_PCIE_MEMORY, -1);
	owner->acknowledged = !ret;
	if (ret)
		owner->sleep_quiescent = false;
	else
		dev_dbg(&port->dev, "native PCIe system %s: peak %u, sleep owner %u\n",
			sleep ? "suspend" : "resume", peak, owner->sleep_quiescent);
out:
	mutex_unlock(&a14_pcie_lock);
	return ret;
}

void qcom_icc_a14_pcie_release(struct pci_dev *port)
{
	struct a14_pcie_owner *owner;
	unsigned int index;

	if (!port || !smp_load_acquire(&a14_pcie_ready))
		return;
	mutex_lock(&a14_pcie_lock);
	for (index = 0; index < ARRAY_SIZE(a14_pcie_owners); index++)
		if (a14_pcie_owners[index].port == port)
			break;
	if (index == ARRAY_SIZE(a14_pcie_owners))
		goto out;
	owner = &a14_pcie_owners[index];
	owner->sleep_quiescent = false;
	if (owner->path) {
		if (qcom_icc_native_set_bw(owner->path, 0, 0, false,
					   A14_USB4_VOTE_PCIE_MEMORY, -1)) {
			owner->acknowledged = false;
			owner->quarantined = true;
		} else {
			icc_put(owner->path);
			pci_dev_put(owner->port);
			memset(owner, 0, sizeof(*owner));
		}
	}
out:
	mutex_unlock(&a14_pcie_lock);
}

static int a14_pcie_mem_probe(struct platform_device *pdev)
{
	struct platform_device **gem = dev_get_platdata(&pdev->dev);
	struct qcom_icc_provider *qp;
	struct qcom_icc_node *link = NULL;
	unsigned int i;
	int ret;

	if (!qcom_icc_a14_ddr_scope_available() || pdev->id != 3407 ||
	    pdev->dev.of_node || !device_property_read_bool(&pdev->dev, "qcom,a14-native-icc") ||
	    !gem || !*gem || (*gem)->dev.parent != pdev->dev.parent ||
	    strcmp(dev_name(&(*gem)->dev), "x1e-gem-noc.3407"))
		return -ENODEV;
	qp = platform_get_drvdata(*gem);
	if (!qp || !device_is_bound(&(*gem)->dev))
		return -EPROBE_DEFER;
	for (i = 0; i < qp->num_nodes; i++)
		if (qp->nodes[i] && !strcmp(qp->nodes[i]->name, "qnm_pcie")) {
			if (link)
				return -EINVAL;
			link = qp->nodes[i];
		}
	if (!link || !link->node || link->node->provider != &qp->provider ||
	    strcmp(link->node->name, "qnm_pcie@x1e-gem-noc.3407"))
		return -ENODEV;
	/* Static descriptor nodes are not reused after a partial probe failure. */
	if (a14_pcie_attempted)
		return -EBUSY;
	a14_pcie_attempted = true;
	a14_pcie_center.link_nodes[0] = link;
	ret = qcom_icc_rpmh_probe_desc(pdev, &a14_pcie_desc);
	if (ret)
		return ret;
	smp_store_release(&a14_pcie_ready, true);
	/* Ports may have bound before the late native ICC providers. */
	for (i = 0; i < ARRAY_SIZE(a14_pcie_contracts); i++) {
		struct pci_dev *port = pci_get_domain_bus_and_slot(a14_pcie_contracts[i].segment, 0, 0);

		if (!port)
			continue;
		device_lock(&port->dev);
		if (device_is_bound(&port->dev) && pm_runtime_get_if_active(&port->dev) > 0) {
			qcom_icc_a14_pcie_update(port, true);
			pm_runtime_put(&port->dev);
		}
		device_unlock(&port->dev);
		pci_dev_put(port);
	}
	dev_info(&pdev->dev, "native PCIe memory fabric registered (inherited floors retained)\n");
	return 0;
}

static struct platform_driver a14_pcie_mem_driver = {
	.probe = a14_pcie_mem_probe,
	.driver = { .name = "a14-pcie-mem", .suppress_bind_attrs = true },
};
static int __init a14_pcie_mem_init(void)
{
	return platform_driver_register(&a14_pcie_mem_driver);
}
subsys_initcall(a14_pcie_mem_init);
#endif


#if IS_ENABLED(CONFIG_QCOM_WOA_PEP_DDR)
/* The PEP client controls only its logical ACV demand, not DDR traffic. */
int qcom_icc_a14_ddr_set_bw(struct device *dev, struct icc_path *path,
			    bool active)
{
	const char *name;

	if (!qcom_icc_a14_ddr_scope_available() ||
	    !a14_pep_ddr_provider_eligible(dev))
		return -EPERM;
	if (IS_ERR_OR_NULL(path))
		return -EINVAL;
	name = icc_get_name(path);
	if (!name || strcmp(name, A14_PEP_DDR_MASTER_PATH "-"
				 A14_PEP_DDR_SLAVE_PATH))
		return -EINVAL;
	return qcom_icc_native_set_bw(path, 0, active ? 1 : 0, false,
				       A14_USB4_VOTE_DDR_PERF, -1);
}

int qcom_icc_a14_ddr_probe(struct platform_device *pdev,
			   const struct qcom_icc_desc *desc)
{
	if (!desc || !a14_pep_ddr_provider_eligible(&pdev->dev))
		return -EOPNOTSUPP;
	return qcom_icc_rpmh_probe_desc(pdev, desc);
}
EXPORT_SYMBOL_GPL(qcom_icc_a14_ddr_probe);
#endif

void qcom_icc_rpmh_remove(struct platform_device *pdev)
{
	struct qcom_icc_provider *qp = platform_get_drvdata(pdev);

	icc_provider_deregister(&qp->provider);
	icc_nodes_remove(&qp->provider);
}
EXPORT_SYMBOL_GPL(qcom_icc_rpmh_remove);

MODULE_DESCRIPTION("Qualcomm RPMh interconnect driver");
MODULE_LICENSE("GPL v2");
