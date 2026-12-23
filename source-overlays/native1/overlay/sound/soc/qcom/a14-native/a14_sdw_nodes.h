/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef A14_SDW_NODES_H
#define A14_SDW_NODES_H

#include <linux/property.h>

struct device;
struct sdw_bus;

enum a14_sdw_codec {
 A14_SDW_SPK_LEFT, A14_SDW_SPK_RIGHT, A14_SDW_WCD_RX, A14_SDW_WCD_TX,
 A14_SDW_CODEC_COUNT,
};

extern const struct software_node a14_reset_node;
extern const struct software_node a14_sdw_nodes[A14_SDW_CODEC_COUNT];
int a14_sdw_add_slaves(struct sdw_bus *bus, struct device *dev);

#endif
