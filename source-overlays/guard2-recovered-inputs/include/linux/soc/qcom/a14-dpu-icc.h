/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __A14_DPU_ICC_H
#define __A14_DPU_ICC_H
#include <linux/err.h>
#include <linux/kconfig.h>
#include <linux/types.h>
struct device;
struct icc_path;
#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH) && IS_BUILTIN(CONFIG_DRM_MSM)
bool qcom_icc_a14_dpu_available(const struct device *dev);
bool qcom_icc_a14_dpu_owner(const struct device *dev, struct icc_path *path);
struct icc_path *qcom_icc_a14_dpu_get(struct device *dev);
int qcom_icc_a14_dpu_set_bw(struct device *dev, struct icc_path *path, u32 avg, u32 peak);
int qcom_icc_a14_dpu_enable(struct device *dev, struct icc_path *path, bool enable);
#else
static inline bool qcom_icc_a14_dpu_available(const struct device *dev) { return false; }
static inline bool qcom_icc_a14_dpu_owner(const struct device *dev, struct icc_path *path) { return false; }
static inline struct icc_path *qcom_icc_a14_dpu_get(struct device *dev) { return ERR_PTR(-EOPNOTSUPP); }
static inline int qcom_icc_a14_dpu_set_bw(struct device *dev, struct icc_path *path, u32 avg, u32 peak) { return -EOPNOTSUPP; }
static inline int qcom_icc_a14_dpu_enable(struct device *dev, struct icc_path *path, bool enable) { return -EOPNOTSUPP; }
#endif
#endif
