/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __ICC_A14_DWC3_H
#define __ICC_A14_DWC3_H
struct icc_path;
struct device;
#if IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
int qcom_icc_a14_dwc3_owner(struct device *dev, struct icc_path *path);
int qcom_icc_a14_dwc3_begin(struct device *dev, struct icc_path *path,
			   u32 avg, u32 peak);
int qcom_icc_a14_dwc3_verify(int token);
int qcom_icc_a14_ddr_verify(void);
void qcom_icc_a14_dwc3_end(struct icc_path *path, int token, int ret, bool claim);
void qcom_icc_a14_usb_forget(struct icc_path *path);
#else
static inline int qcom_icc_a14_dwc3_owner(struct device *dev, struct icc_path *path)
{ return -1; }
static inline int qcom_icc_a14_dwc3_begin(struct device *dev, struct icc_path *path,
					 u32 avg, u32 peak)
{ return 0; }
static inline int qcom_icc_a14_dwc3_verify(int token) { return 0; }
static inline int qcom_icc_a14_ddr_verify(void) { return 0; }
static inline void qcom_icc_a14_dwc3_end(struct icc_path *path, int token, int ret, bool claim) {}
static inline void qcom_icc_a14_usb_forget(struct icc_path *path) {}
#endif
#endif
