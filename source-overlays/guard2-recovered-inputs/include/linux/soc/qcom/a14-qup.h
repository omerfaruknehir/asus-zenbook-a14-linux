/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __A14_QUP_OWNERSHIP_H
#define __A14_QUP_OWNERSHIP_H
#include <linux/acpi.h>
#include <linux/clk.h>
#include <linux/dmi.h>
#include <linux/platform_device.h>
#include <linux/string.h>
struct a14_qup_identity { const char *hid; unsigned int uid, wrapper, engine; resource_size_t base; bool managed; };
static const struct a14_qup_identity a14_qup_ids[] = {
	{ "QCOM0C10", 1, 0, 0, 0xb80000, true },
	{ "QCOM0C10", 2, 0, 1, 0xb84000, true },
	{ "QCOM0C10", 4, 0, 3, 0xb8c000, true },
	{ "QCOM0C10", 5, 0, 4, 0xb90000, true },
	{ "QCOM0C10", 6, 0, 5, 0xb94000, true },
	{ "QCOM0C10", 8, 0, 7, 0xb9c000, true },
	{ "QCOM0C10", 9, 1, 0, 0xa80000, true },
	{ "QCOM0C0E", 11, 1, 2, 0xa88000, false },
	{ "QCOM0C16", 15, 1, 6, 0xa98000, true },
	{ "QCOM0C16", 22, 2, 5, 0x894000, false },
};
static inline const struct a14_qup_identity *a14_qup_identity_lookup(const char *hid, unsigned int uid, resource_size_t base, resource_size_t len)
{
 unsigned int i;
 if (!hid || len != 0x4000) return NULL;
 for (i = 0; i < ARRAY_SIZE(a14_qup_ids); i++) {
  const struct a14_qup_identity *id = &a14_qup_ids[i];
  if (id->uid == uid && id->base == base && !strcmp(id->hid, hid)) return id;
 }
 return NULL;
}
#if IS_BUILTIN(CONFIG_CLK_X1E80100_GCC)
bool a14_qup_trial_enabled(void);
bool a14_qup_engine_adopt(struct clk *clk);
void a14_qup_engine_retire(struct clk *clk);
#else
static inline bool a14_qup_trial_enabled(void) { return false; }
static inline bool a14_qup_engine_adopt(struct clk *clk) { return false; }
static inline void a14_qup_engine_retire(struct clk *clk) { }
#endif
struct a14_qup_lease { struct clk_bulk_data clocks[5]; bool present, active, committed; };
static inline void a14_qup_lease_off(void *data)
{
 struct a14_qup_lease *lease = data;
 if (lease->active) { clk_bulk_disable_unprepare(ARRAY_SIZE(lease->clocks), lease->clocks); lease->active = false; }
}
static inline void a14_qup_lease_cleanup(void *data)
{
 struct a14_qup_lease *lease = data;
 if (lease->committed) {
  /* Stop authorizing withdrawal before a consumer leaves the ledger. */
  a14_qup_engine_retire(lease->clocks[4].clk);
  lease->committed = false;
  /* Restore inherited wrapper gates through CCF, without starting the SE. */
  if (!lease->active) {
   int ret = clk_bulk_prepare_enable(4, lease->clocks);
   if (!ret) clk_bulk_disable_unprepare(4, lease->clocks);
   else pr_warn("A14 QUP0 conservative wrapper restore failed: %d\n", ret);
  }
 }
 a14_qup_lease_off(lease);
 lease->present = false;
}
static inline void a14_qup_lease_commit(struct a14_qup_lease *lease)
{
 if (lease->present && !lease->committed)
  lease->committed = a14_qup_engine_adopt(lease->clocks[4].clk);
}
static inline int a14_qup_lease_on(struct a14_qup_lease *lease)
{
 int ret;
 if (!lease->present) return -ENODEV;
 if (lease->active) return 0;
 ret = clk_bulk_prepare_enable(ARRAY_SIZE(lease->clocks), lease->clocks);
 if (!ret) lease->active = true;
 return ret;
}
static inline int a14_qup_lease_init(struct device *dev, struct a14_qup_lease *lease)
{
 static const char * const suffix[] = { "m_ahb", "s_ahb", "core", "core_2x" };
 struct acpi_device *adev = ACPI_COMPANION(dev);
 const struct a14_qup_identity *id = NULL;
 struct resource *res;
 unsigned int i;
 int ret;
 if (!a14_qup_trial_enabled() || !adev || dev->of_node) return -ENODEV;
 res = platform_get_resource(to_platform_device(dev), IORESOURCE_MEM, 0);
 if (!res) return -EINVAL;
 for (i = 0; i < ARRAY_SIZE(a14_qup_ids); i++)
  if (acpi_dev_uid_match(adev, a14_qup_ids[i].uid)) {
   id = a14_qup_identity_lookup(acpi_device_hid(adev), a14_qup_ids[i].uid, res->start, resource_size(res));
   if (id) break;
  }
 if (!id || !id->managed) return -ENODEV;
 /* QUP1 retains the existing firmware/UART ownership. */
 if (id->wrapper != 0) return 0;
 for (i = 0; i < ARRAY_SIZE(suffix); i++) {
  lease->clocks[i].id = devm_kasprintf(dev, GFP_KERNEL, "a14_qup%u_%s", id->wrapper, suffix[i]);
  if (!lease->clocks[i].id) return -ENOMEM;
 }
 lease->clocks[4].id = devm_kasprintf(dev, GFP_KERNEL, "a14_qup%u_se%u", id->wrapper, id->engine);
 if (!lease->clocks[4].id) return -ENOMEM;
 ret = devm_clk_bulk_get(dev, ARRAY_SIZE(lease->clocks), lease->clocks);
 if (ret) return ret == -ENOENT ? -EPROBE_DEFER : ret;
 lease->present = true;
 ret = devm_add_action_or_reset(dev, a14_qup_lease_cleanup, lease);
 if (ret) return ret;
 dev_info(dev, "native QUP%u SE%u clock lease; source frequency unchanged\n", id->wrapper, id->engine);
 return 0;
}
#endif
