// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/regulator/consumer.h>
#include "a14_native.h"

int a14_wcd_enable_supplies(struct device *dev)
{
 static const char * const supplies[] = {
  "vdd-rxtx", "vdd-io", "vdd-buck", "vdd-mic-bias",
 };
 unsigned int i;
 int ret;

 if (!dev->parent)
  return -ENODEV;

 for (i = 0; i < ARRAY_SIZE(supplies); i++) {
  const char *alias = i == ARRAY_SIZE(supplies) - 1 ? "vdd-mic-bias" : "vdd-1p8";

  ret = devm_regulator_register_supply_alias(dev, supplies[i],
                                             dev->parent, alias);
  if (ret)
   return ret;
 }

 return devm_regulator_bulk_get_enable(dev, ARRAY_SIZE(supplies), supplies);
}
