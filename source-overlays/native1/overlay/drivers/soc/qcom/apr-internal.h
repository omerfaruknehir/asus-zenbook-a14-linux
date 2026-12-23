/* SPDX-License-Identifier: GPL-2.0 */
#ifndef QCOM_APR_INTERNAL_H
#define QCOM_APR_INTERNAL_H

/* Historically opaque in APR's exported symbol versions; no layout change. */
#ifndef __GENKSYMS__
struct packet_router {
	struct rpmsg_endpoint *ch;
	struct device *dev;
	spinlock_t svcs_lock;
	spinlock_t rx_lock;
	struct idr svcs_idr;
	int dest_domain_id;
	int type;
	struct pdr_handle *pdr;
	struct workqueue_struct *rxwq;
	struct work_struct rx_work;
	struct list_head rx_list;
};
#endif


bool qcom_apr_is_acpi(struct packet_router *apr);
bool qcom_apr_acpi_pd_status(int state, char *svc_path, struct packet_router *apr);
int qcom_apr_receive(struct rpmsg_device *rpdev, void *buf, int len, void *priv, u32 addr);
int qcom_apr_remove_service(struct device *dev, void *svc_path);
int qcom_apr_init_gpr(struct packet_router *apr, struct device *dev);
void qcom_apr_destroy_gpr(struct packet_router *apr);
int qcom_apr_add_service(struct packet_router *apr, u32 svc_id);
struct pdr_handle *qcom_apr_alloc_pdr(struct packet_router *apr);
bool qcom_apr_acpi_enabled(void);
int qcom_apr_acpi_rpdev_probe(struct rpmsg_device *rpdev);
void qcom_apr_acpi_rpdev_remove(struct rpmsg_device *rpdev);
#endif
