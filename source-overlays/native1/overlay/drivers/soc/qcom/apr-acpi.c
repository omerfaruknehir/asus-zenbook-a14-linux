// SPDX-License-Identifier: GPL-2.0
/* Native ACPI GPR attachment to the remote-owned ADSP RPMSG service. */
#include <linux/acpi.h>
#include <linux/a14-acpi-ipc.h>
#include <linux/dmi.h>
#include <linux/idr.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/rpmsg.h>
#include <linux/rcupdate.h>
#include <linux/rpmsg/qcom_glink.h>
#include <linux/slab.h>
#include <linux/soc/qcom/apr.h>
#include <linux/soc/qcom/pdr.h>
#include <linux/workqueue.h>
#include "apr-internal.h"

#if defined(CONFIG_ACPI) && IS_REACHABLE(CONFIG_RPMSG_QCOM_GLINK)

/* Keep the exported GPR-port types and the packet_router definition stable. */
struct native_packet_router {
	struct packet_router apr;
	bool services;
	struct mutex lock;
};

bool qcom_apr_is_acpi(struct packet_router *apr)
{
	return !apr->dev->of_node && apr->dev->driver &&
	       !strcmp(apr->dev->driver->name, "qcom,apr");
}

static struct native_packet_router *native_apr(struct packet_router *apr)
{
	return container_of(apr, struct native_packet_router, apr);
}

static void native_apr_register_services(struct packet_router *apr)
{
	if (native_apr(apr)->services)
		return;
	if (qcom_apr_add_service(apr, GPR_APM_MODULE_IID))
		return;
	if (qcom_apr_add_service(apr, GPR_PRM_MODULE_IID)) {
		device_for_each_child(apr->dev, NULL, qcom_apr_remove_service);
		return;
	}
	native_apr(apr)->services = true;
}

bool qcom_apr_acpi_pd_status(int state, char *svc_path, struct packet_router *apr)
{
	if (qcom_apr_is_acpi(apr)) {
		mutex_lock(&native_apr(apr)->lock);
		dev_info(apr->dev, "ACPI GPR audio protection domain %s state=%d\n",
			 svc_path, state);
		if (state == SERVREG_SERVICE_STATE_UP) {
			if (native_apr(apr)->services) {
				device_for_each_child(apr->dev, NULL, qcom_apr_remove_service);
				native_apr(apr)->services = false;
			}
			native_apr_register_services(apr);
		}
		else if (state == SERVREG_SERVICE_STATE_DOWN) {
			device_for_each_child(apr->dev, svc_path, qcom_apr_remove_service);
			native_apr(apr)->services = false;
		}
		mutex_unlock(&native_apr(apr)->lock);
		return true;
	}

	return false;
}
bool qcom_apr_acpi_enabled(void)
{
	const char *product = dmi_get_system_info(DMI_PRODUCT_NAME);

	return !acpi_disabled && !of_have_populated_dt() && product &&
	       !strcmp(product, "ASUS Zenbook A14 UX3407RA_UX3407RA") &&
	       qcom_a14_acpi_ipc_enabled();
}

/* The remote announces adsp_apps after the guarded ADSP handoff. */
int qcom_apr_acpi_rpdev_probe(struct rpmsg_device *rpdev)
{
	struct device *dev = &rpdev->dev;
	struct acpi_device *adev;
	struct device *edge = dev->parent, *parent;
	struct native_packet_router *native;
	struct packet_router *apr;
	struct pdr_service *pds;
	bool matches;
	int ret;

	if (!qcom_apr_acpi_enabled() || dev->of_node ||
	    strcmp(rpdev->id.name, "adsp_apps") ||
	    !edge || !edge->parent || !strstr(dev_name(edge), ":glink-edge"))
		return -ENODEV;

	adev = acpi_dev_get_first_match_dev("QCOM0C84", NULL, -1);
	if (!adev)
		return -ENODEV;
	parent = bus_find_device_by_fwnode(&platform_bus_type, acpi_fwnode_handle(adev));
	acpi_dev_put(adev);
	matches = parent && parent == edge->parent;
	put_device(parent);
	if (!matches)
		return -ENODEV;
	if (!rpdev->ept)
		return -ENOTCONN;

	native = devm_kzalloc(dev, sizeof(*native), GFP_KERNEL);
	if (!native)
		return -ENOMEM;
	apr = &native->apr;
	mutex_init(&native->lock);
	ret = qcom_apr_init_gpr(apr, dev);
	if (ret)
		return ret;
	apr->ch = rpdev->ept;
	smp_store_release(&dev->driver_data, apr);

	ret = qcom_glink_announce_ept(apr->ch, 512, 20);
	if (ret)
		goto destroy;
	apr->pdr = qcom_apr_alloc_pdr(apr);
	if (IS_ERR(apr->pdr)) {
		ret = PTR_ERR(apr->pdr);
		goto destroy;
	}

	mutex_lock(&native->lock);
	native_apr_register_services(apr);
	mutex_unlock(&native->lock);
	pds = pdr_add_lookup(apr->pdr, "avs/audio", "msm/adsp/audio_pd");
	if (IS_ERR(pds) && PTR_ERR(pds) != -EALREADY)
		dev_warn(dev, "ACPI GPR: audio PD lookup unavailable: %ld\n", PTR_ERR(pds));
	dev_info(dev, "native ACPI GPR bound to remote adsp_apps service\n");
	return 0;

destroy:
	WRITE_ONCE(dev->driver_data, NULL);
	synchronize_rcu();
	qcom_apr_destroy_gpr(apr);
	return ret;
}

void qcom_apr_acpi_rpdev_remove(struct rpmsg_device *rpdev)
{
	struct packet_router *apr = dev_get_drvdata(&rpdev->dev);
	struct native_packet_router *native;

	if (!apr)
		return;
	native = native_apr(apr);
	pdr_handle_release(apr->pdr);
	mutex_lock(&native->lock);
	device_for_each_child(apr->dev, NULL, qcom_apr_remove_service);
	native->services = false;
	mutex_unlock(&native->lock);
	WRITE_ONCE(rpdev->dev.driver_data, NULL);
	synchronize_rcu();
	qcom_apr_destroy_gpr(apr);
}

#else
bool qcom_apr_is_acpi(struct packet_router *apr) { return false; }
bool qcom_apr_acpi_pd_status(int state, char *path, struct packet_router *apr)
{
	return false;
}
bool qcom_apr_acpi_enabled(void) { return false; }
int qcom_apr_acpi_rpdev_probe(struct rpmsg_device *rpdev) { return -ENODEV; }
void qcom_apr_acpi_rpdev_remove(struct rpmsg_device *rpdev) {}
#endif
