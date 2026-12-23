// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/soundwire/sdw.h>
#include "bus.h"
#include "a14_sdw_nodes.h"

static const struct software_node_ref_args wsa_resets[] = {
 SOFTWARE_NODE_REFERENCE(&a14_reset_node, 3),
};
static const u32 left_ports[] = {1,2,3,7,10,13}, right_ports[] = {4,5,6,7,11,13};
/* Manager port, channel mask, interval, offset1, offset2, packing. */
static const u32 left_comp[] = {2, 0xf, 32, 3, 7, 1};
static const u32 right_comp[] = {5, 0xf, 32, 4, 7, 1};
/* Manager port, channel mask, interval, offset1, sentinel offset2, packing. */
static const u32 left_vi[] = {10, 3, 16, 6, 0xff, 1};
static const u32 right_vi[] = {11, 3, 16, 13, 0xff, 1};
static const u32 rx_ports[] = {1,2,3,4,5}, tx_ports[] = {2,2,3,4};
static const struct property_entry left_properties[] = {
 PROPERTY_ENTRY_REF_ARRAY("resets",wsa_resets),
 PROPERTY_ENTRY_U32_ARRAY("qcom,port-mapping", left_ports),
 PROPERTY_ENTRY_U32_ARRAY("qcom,comp-transport-config", left_comp),
 PROPERTY_ENTRY_U32_ARRAY("qcom,vi-transport-config", left_vi),
 PROPERTY_ENTRY_STRING("sound-name-prefix", "SpkrLeft"), {}
};
static const struct property_entry right_properties[] = {
 PROPERTY_ENTRY_REF_ARRAY("resets",wsa_resets),
 PROPERTY_ENTRY_U32_ARRAY("qcom,port-mapping", right_ports),
 PROPERTY_ENTRY_U32_ARRAY("qcom,comp-transport-config", right_comp),
 PROPERTY_ENTRY_U32_ARRAY("qcom,vi-transport-config", right_vi),
 PROPERTY_ENTRY_STRING("sound-name-prefix", "SpkrRight"), {}
};
static const struct property_entry wcd_rx_properties[] = {
 PROPERTY_ENTRY_U32_ARRAY("qcom,rx-port-mapping", rx_ports), {}
};
static const struct property_entry wcd_tx_properties[] = {
 PROPERTY_ENTRY_U32_ARRAY("qcom,tx-port-mapping", tx_ports), {}
};
const struct software_node a14_sdw_nodes[A14_SDW_CODEC_COUNT] = {
 {.name="a14-wsa-left", .properties=left_properties},
 {.name="a14-wsa-right", .properties=right_properties},
 {.name="a14-wcd-rx", .properties=wcd_rx_properties},
 {.name="a14-wcd-tx", .properties=wcd_tx_properties},
};
int a14_sdw_add_slaves(struct sdw_bus *bus, struct device *dev)
{
 static const struct {
  const char *parent;
  u16 part;
  u8 unique;
 } codecs[A14_SDW_CODEC_COUNT] = {
  [A14_SDW_SPK_LEFT] = { "a14-qcom-soundwire.0", 0x204, 0 },
  [A14_SDW_SPK_RIGHT] = { "a14-qcom-soundwire.0", 0x204, 1 },
  [A14_SDW_WCD_RX] = { "a14-qcom-soundwire.1", 0x10d, 4 },
  [A14_SDW_WCD_TX] = { "a14-qcom-soundwire.2", 0x10d, 3 },
 };
 unsigned int i, added = 0;

 for (i = 0; i < ARRAY_SIZE(codecs); i++) {
  struct sdw_slave_id id = { .sdw_version = 2, .mfg_id = 0x217 };
  struct fwnode_handle *node;
  int ret;

  if (strcmp(dev_name(dev), codecs[i].parent))
   continue;

  id.part_id = codecs[i].part;
  id.unique_id = codecs[i].unique;
  node = software_node_fwnode(&a14_sdw_nodes[i]);
  if (!node)
   return -ENODEV;
  ret = sdw_slave_add(bus, &id, node);
  if (ret)
   return ret;
  added++;
 }

 return added ? 0 : -ENODEV;
}
