/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_SOC_QCOM_A14_PCIE_ICC_H
#define _LINUX_SOC_QCOM_A14_PCIE_ICC_H
#include <linux/kconfig.h>
#include <linux/types.h>
struct pci_dev;
struct device;
struct icc_path;
#if IS_BUILTIN(CONFIG_PCI) && IS_BUILTIN(CONFIG_INTERCONNECT_QCOM_RPMH)
bool icc_a14_pcie_path_matches(struct icc_path *path, struct device *dev, unsigned int segment);
int qcom_icc_a14_pcie_update(struct pci_dev *port, bool active);
int qcom_icc_a14_pcie_system_update(struct pci_dev *port, bool sleep);
bool qcom_icc_a14_pcie_sleep_owner(const struct device *dev);
#if IS_BUILTIN(CONFIG_BLK_DEV_NVME) && IS_ENABLED(CONFIG_PM_SLEEP)
bool nvme_a14_sleep_quiescent(struct pci_dev *pdev);
#else
static inline bool nvme_a14_sleep_quiescent(struct pci_dev *pdev) { return false; }
#endif
void qcom_icc_a14_pcie_release(struct pci_dev *port);
#else
static inline int qcom_icc_a14_pcie_update(struct pci_dev *port, bool active) { return 0; }
static inline int qcom_icc_a14_pcie_system_update(struct pci_dev *port, bool sleep) { return 0; }
static inline bool qcom_icc_a14_pcie_sleep_owner(const struct device *dev) { return false; }
static inline void qcom_icc_a14_pcie_release(struct pci_dev *port) { }
#endif
#endif
