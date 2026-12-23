/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2016-2018, The Linux Foundation. All rights reserved.
 */

#ifndef __SOC_QCOM_RPMH_H__
#define __SOC_QCOM_RPMH_H__

#include <soc/qcom/tcs.h>
#include <linux/platform_device.h>

#if IS_REACHABLE(CONFIG_QCOM_RPMH)
int rpmh_write_active_checked(const struct device *dev,
			      const struct tcs_cmd *cmd, u32 n,
			     unsigned int timeout_ms);
#else
static inline int rpmh_write_active_checked(const struct device *dev,
					    const struct tcs_cmd *cmd, u32 n,
					  unsigned int timeout_ms)
{
	return -ENODEV;
}
#endif

#if IS_BUILTIN(CONFIG_QCOM_RPMH)
/* Distinguish a missing slot from an unavailable inherited snapshot. */
int rpmh_native_inherited_state(const struct device *dev, u32 addr,
				enum rpmh_state state, u32 *data);
int rpmh_native_arc_commit_states(const struct device *dev, u32 addr,
				  u32 active, u32 sleep, u32 wake);
#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
#define RPMH_NATIVE_BCM_STATES_MAX 4
struct rpmh_native_bcm_state {
	u32 addr;
	u32 active;
	u32 sleep;
	u32 wake;
};
int rpmh_native_bcm_prepare(const struct device *dev,
			    const struct rpmh_native_bcm_state *states, u32 n);
int rpmh_native_bcm_complete(const struct device *dev, int result);
#endif
#endif

#if IS_ENABLED(CONFIG_QCOM_RPMH)
int rpmh_read(const struct device *dev, struct tcs_cmd *cmd);
int rpmh_get_inherited_votes(const struct device *dev, u32 addr,
			     u32 *sleep, u32 *wake);

int rpmh_write(const struct device *dev, enum rpmh_state state,
	       const struct tcs_cmd *cmd, u32 n);

int rpmh_write_async(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 n);

int rpmh_write_batch(const struct device *dev, enum rpmh_state state,
		     const struct tcs_cmd *cmd, u32 *n);

void rpmh_invalidate(const struct device *dev);

#else

static inline int rpmh_read(const struct device *dev, struct tcs_cmd *cmd)
{ return -ENODEV; }

static inline int rpmh_get_inherited_votes(const struct device *dev, u32 addr,
					   u32 *sleep, u32 *wake)
{ return -ENODEV; }

static inline int rpmh_write(const struct device *dev, enum rpmh_state state,
			     const struct tcs_cmd *cmd, u32 n)
{ return -ENODEV; }

static inline int rpmh_write_async(const struct device *dev,
				   enum rpmh_state state,
				   const struct tcs_cmd *cmd, u32 n)
{ return -ENODEV; }

static inline int rpmh_write_batch(const struct device *dev,
				   enum rpmh_state state,
				   const struct tcs_cmd *cmd, u32 *n)
{ return -ENODEV; }

static inline void rpmh_invalidate(const struct device *dev)
{
}

#endif /* CONFIG_QCOM_RPMH */

#endif /* __SOC_QCOM_RPMH_H__ */
