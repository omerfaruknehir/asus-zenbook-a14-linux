// SPDX-License-Identifier: GPL-2.0-only
/* Native ACPI board resources for ASUS UX3407RA. */
#include "a14_native.h"
#include "a14_sdw_nodes.h"
#include <linux/acpi.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/clkdev.h>
#include <linux/delay.h>
#include <linux/dmi.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/machine.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/module.h>
#include <linux/iommu.h>
#include <linux/dma-map-ops.h>
#include "bus.h"
#include <linux/soc/qcom/apr.h>
#include <dt-bindings/gpio/gpio.h>
#include <linux/pinctrl/machine.h>
#include <linux/pinctrl/pinconf-generic.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/qcom-rpmh.h>
#include <linux/reset-controller.h>
#include <linux/reset.h>
#include <linux/soundwire/sdw_type.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include "q6prm.h"

static struct platform_device *devices[16];
static unsigned int ndevices;
static struct device *aucd;
static struct acpi_device *aucd_adev, *adcm_adev;
static struct platform_device *clockdev;
static struct clk_lookup *lookups[32];
static unsigned int nlookups;
static struct gpio_desc *amp_reset;
static bool native_ready;
static unsigned int slave_nodes_registered;
static bool lpi_node_registered, reset_node_registered;
static const struct software_node_ref_args swr0_resets[]={SOFTWARE_NODE_REFERENCE(&a14_reset_node,0)};
static const struct software_node_ref_args swr1_resets[]={SOFTWARE_NODE_REFERENCE(&a14_reset_node,1)};
static const struct software_node_ref_args swr2_resets[]={SOFTWARE_NODE_REFERENCE(&a14_reset_node,2)};

#define CTRL "a14-lpass-lpi"

static const char * const macro_clocks[] = { "mclk", "macro", "dcodec", "fsgen" };
static const char * const lpi_clocks[] = { "core", "audio" };
static const struct property_entry va_properties[] = {
 PROPERTY_ENTRY_STRING_ARRAY_LEN("clock-names", macro_clocks, 3),
 PROPERTY_ENTRY_STRING("clock-output-names", "a14-va-fsgen"),
 PROPERTY_ENTRY_U32("qcom,dmic-sample-rate", 4800000),
 {}
};
static const struct property_entry rx_properties[] = {
 PROPERTY_ENTRY_STRING_ARRAY("clock-names", macro_clocks),
 PROPERTY_ENTRY_STRING("clock-output-names", "a14-rx-mclk"), {}
};
static const struct property_entry tx_properties[] = {
 PROPERTY_ENTRY_STRING_ARRAY("clock-names", macro_clocks),
 PROPERTY_ENTRY_STRING("clock-output-names", "a14-tx-mclk"), {}
};
static const struct property_entry wsa_properties[] = {
 PROPERTY_ENTRY_STRING_ARRAY("clock-names", macro_clocks),
 PROPERTY_ENTRY_STRING("clock-output-names", "a14-wsa-mclk"),
 PROPERTY_ENTRY_STRING("sound-name-prefix", "WSA"), {}
};
static const struct property_entry lpi_properties[] = {
 PROPERTY_ENTRY_STRING_ARRAY("clock-names", lpi_clocks),
 PROPERTY_ENTRY_BOOL("gpio-controller"), PROPERTY_ENTRY_U32("#gpio-cells", 2), {}
};
static const u32 swr0_din_ports[] = { 4 };
static const u32 swr0_dout_ports[] = { 9 };
static const u16 swr0_ports_sinterval[] = { 0x07, 0x1f, 0x3f, 0x07, 0x1f, 0x3f, 0xc8, 0xff, 0xff, 0x0f, 0x0f, 0xff, 0x31f };
static const u8 swr0_ports_offset1[] = { 0x01, 0x03, 0x05, 0x02, 0x04, 0x15, 0x00, 0xff, 0xff, 0x06, 0x0d, 0xff, 0x00 };
static const u8 swr0_ports_offset2[] = { 0xff, 0x07, 0x1f, 0xff, 0x07, 0x1f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr0_ports_hstart[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0x0f };
static const u8 swr0_ports_hstop[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0x0f };
static const u8 swr0_ports_word_length[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0x18 };
static const u8 swr0_ports_block_pack_mode[] = { 0x00, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00 };
static const u8 swr0_ports_block_group_count[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr0_ports_lane_control[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const struct property_entry swr0_properties[] = {
 PROPERTY_ENTRY_REF_ARRAY("resets",swr0_resets),
 PROPERTY_ENTRY_STRING("reset-names","swr_audio_cgcr"),
 PROPERTY_ENTRY_U32_ARRAY("qcom,din-ports", swr0_din_ports),
 PROPERTY_ENTRY_U32_ARRAY("qcom,dout-ports", swr0_dout_ports),
 PROPERTY_ENTRY_U16_ARRAY("qcom,ports-sinterval", swr0_ports_sinterval),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset1", swr0_ports_offset1),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset2", swr0_ports_offset2),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstart", swr0_ports_hstart),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstop", swr0_ports_hstop),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-word-length", swr0_ports_word_length),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-pack-mode", swr0_ports_block_pack_mode),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-group-count", swr0_ports_block_group_count),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-lane-control", swr0_ports_lane_control),
 PROPERTY_ENTRY_STRING("label", "WSA"), {}
};
static const u32 swr1_din_ports[] = { 1 };
static const u32 swr1_dout_ports[] = { 11 };
static const u16 swr1_ports_sinterval[] = { 0x03, 0x1f, 0x1f, 0x07, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_offset1[] = { 0x00, 0x00, 0x0b, 0x01, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_offset2[] = { 0x00, 0x00, 0x0b, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_hstart[] = { 0xff, 0x03, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_hstop[] = { 0xff, 0x06, 0x0f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_word_length[] = { 0x01, 0x07, 0x04, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_block_pack_mode[] = { 0xff, 0xff, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_block_group_count[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr1_ports_lane_control[] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const struct property_entry swr1_properties[] = {
 PROPERTY_ENTRY_REF_ARRAY("resets",swr1_resets),
 PROPERTY_ENTRY_STRING("reset-names","swr_audio_cgcr"),
 PROPERTY_ENTRY_U32_ARRAY("qcom,din-ports", swr1_din_ports),
 PROPERTY_ENTRY_U32_ARRAY("qcom,dout-ports", swr1_dout_ports),
 PROPERTY_ENTRY_U16_ARRAY("qcom,ports-sinterval", swr1_ports_sinterval),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset1", swr1_ports_offset1),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset2", swr1_ports_offset2),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstart", swr1_ports_hstart),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstop", swr1_ports_hstop),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-word-length", swr1_ports_word_length),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-pack-mode", swr1_ports_block_pack_mode),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-group-count", swr1_ports_block_group_count),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-lane-control", swr1_ports_lane_control),
 PROPERTY_ENTRY_STRING("label", "RX"), {}
};
static const u32 swr2_din_ports[] = { 4 };
static const u32 swr2_dout_ports[] = { 1 };
static const u8 swr2_ports_sinterval_low[] = { 0x00, 0x01, 0x03, 0x03, 0x00 };
static const u8 swr2_ports_offset1[] = { 0x00, 0x01, 0x02, 0x00, 0x00 };
static const u8 swr2_ports_offset2[] = { 0x00, 0x00, 0x00, 0x00, 0xff };
static const u8 swr2_ports_hstart[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr2_ports_hstop[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr2_ports_word_length[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr2_ports_block_pack_mode[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr2_ports_block_group_count[] = { 0xff, 0xff, 0xff, 0xff, 0xff };
static const u8 swr2_ports_lane_control[] = { 0xff, 0x00, 0x00, 0x01, 0xff };
static const struct property_entry swr2_properties[] = {
 PROPERTY_ENTRY_REF_ARRAY("resets",swr2_resets),
 PROPERTY_ENTRY_STRING("reset-names","swr_audio_cgcr"),
 PROPERTY_ENTRY_U32_ARRAY("qcom,din-ports", swr2_din_ports),
 PROPERTY_ENTRY_U32_ARRAY("qcom,dout-ports", swr2_dout_ports),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-sinterval-low", swr2_ports_sinterval_low),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset1", swr2_ports_offset1),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-offset2", swr2_ports_offset2),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstart", swr2_ports_hstart),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-hstop", swr2_ports_hstop),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-word-length", swr2_ports_word_length),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-pack-mode", swr2_ports_block_pack_mode),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-block-group-count", swr2_ports_block_group_count),
 PROPERTY_ENTRY_U8_ARRAY("qcom,ports-lane-control", swr2_ports_lane_control),
 PROPERTY_ENTRY_STRING("label", "TX"), {}
};

static const struct software_node lpi_node = { .name = "a14-lpass-lpi", .properties = lpi_properties };
static const u32 mbhc_buttons[] = {75000,150000,237000,500000,500000,500000,500000,500000};
static const struct property_entry wcd_properties[] = {
 PROPERTY_ENTRY_U32("qcom,micbias1-microvolt",1800000),
 PROPERTY_ENTRY_U32("qcom,micbias2-microvolt",1800000),
 PROPERTY_ENTRY_U32("qcom,micbias3-microvolt",1800000),
 PROPERTY_ENTRY_U32("qcom,micbias4-microvolt",1800000),
 PROPERTY_ENTRY_U32("qcom,mbhc-headset-vthreshold-microvolt",1700000),
 PROPERTY_ENTRY_U32("qcom,mbhc-headphone-vthreshold-microvolt",50000),
 PROPERTY_ENTRY_U32_ARRAY("qcom,mbhc-buttons-vthreshold-microvolt",mbhc_buttons), {}
};

struct fwnode_handle *a14_wcd_node(bool tx)
{
 return software_node_fwnode(&a14_sdw_nodes[tx ? 3 : 2]);
}

static void drop_aliases(void *data)
{
 struct device *dev = data;
 regulator_unregister_supply_alias(dev,"vdd-1p8");
 regulator_unregister_supply_alias(dev,"vdd-io");
}

int a14_sdw_supply_aliases(struct device *dev)
{
 int ret;
 if (dev_fwnode(dev) != software_node_fwnode(&a14_sdw_nodes[0]) &&
     dev_fwnode(dev) != software_node_fwnode(&a14_sdw_nodes[1]))
  return -ENODEV;
 ret = regulator_register_supply_alias(dev,"vdd-1p8",aucd,"vdd-1p8");
 if (ret) return ret;
 ret = regulator_register_supply_alias(dev,"vdd-io",aucd,"vdd-io");
 if (ret) { regulator_unregister_supply_alias(dev,"vdd-1p8"); return ret; }
 return devm_add_action_or_reset(dev,drop_aliases,dev);
}

int a14_pm_clks_add(struct device *dev)
{
 const char *names[8];
 int ret,i,count=device_property_string_array_count(dev,"clock-names");
 if(count<=0 || count>ARRAY_SIZE(names))return -EINVAL;
 ret=device_property_read_string_array(dev,"clock-names",names,count);
 if(ret<0)return ret;
 for(i=0;i<count;i++) { ret=pm_clk_add(dev,names[i]);if(ret)return ret; }
 return 0;
}

static int alias_clock(struct clk_hw *hw,const char *con,const char *dev)
{
 struct clk_lookup *cl;
 if(nlookups>=ARRAY_SIZE(lookups)) return -E2BIG;
 cl=clkdev_hw_create(hw,con,"%s",dev);
 if(!cl)return -ENOMEM;
 lookups[nlookups++]=cl;
 return 0;
}

static void drop_clk_alias(void *data){clkdev_drop(data);}
static int macro_alias(struct device *owner,struct clk_hw *hw,const char *con,const char *client)
{
 struct clk_lookup *cl=clkdev_hw_create(hw,con,"%s",client);
 if(!cl)return -ENOMEM;
 return devm_add_action_or_reset(owner,drop_clk_alias,cl);
}
int a14_macro_clk_publish(struct device *dev,struct clk_hw *hw)
{
 static const char *const others[]={"a14-rx_macro","a14-tx_macro","a14-wsa_macro"};
 unsigned int i;int ret;
 if(!strcmp(dev_name(dev),"a14-va_macro")){
  for(i=0;i<ARRAY_SIZE(others);i++){ret=macro_alias(dev,hw,"fsgen",others[i]);if(ret)return ret;}
  return 0;
 }
 if(!strcmp(dev_name(dev),"a14-wsa_macro"))i=0;
 else if(!strcmp(dev_name(dev),"a14-rx_macro"))i=1;
 else if(!strcmp(dev_name(dev),"a14-tx_macro"))i=2;
 else return -EINVAL;
 return macro_alias(dev,hw,"iface",i==0?"a14-qcom-soundwire.0":i==1?"a14-qcom-soundwire.1":"a14-qcom-soundwire.2");
}
int a14_acpi_audio_dma_validate(struct device *dev)
{
 static const u32 sids[]={0x1061,0x1001,0x1081};
 struct iommu_fwspec *f=dev_iommu_fwspec_get(dev);
 unsigned int i;
 if(!f||f->num_ids!=ARRAY_SIZE(sids))return -EINVAL;
 for(i=0;i<ARRAY_SIZE(sids);i++)if(f->ids[i]!=sids[i])return -EINVAL;
 if(dev->bus_dma_limit>0x1fffffff||!dev->bus_dma_limit||dev_is_dma_coherent(dev))return -EINVAL;
 return 0;
}

struct native_clock {
 struct clk_hw hw;
 u32 id, handle;
 unsigned long rate;
 bool vote;
};
#define to_native_clock(h) container_of(h,struct native_clock,hw)
static int native_clk_prepare(struct clk_hw *hw)
{
 struct native_clock *c=to_native_clock(hw);
 if(c->vote)return q6prm_vote_lpass_core_hw(&clockdev->dev,c->id,clk_hw_get_name(hw),&c->handle);
 return q6prm_set_lpass_clock(&clockdev->dev,c->id,1,0,c->rate);
}
static void native_clk_unprepare(struct clk_hw *hw)
{
 struct native_clock *c=to_native_clock(hw);
 int ret=c->vote ? q6prm_unvote_lpass_core_hw(&clockdev->dev,c->id,c->handle) :
  q6prm_set_lpass_clock(&clockdev->dev,c->id,1,0,0);
 if(ret)dev_err(&clockdev->dev,"PRM release %s failed: %d\n",clk_hw_get_name(hw),ret);
}
static unsigned long native_clk_recalc(struct clk_hw *hw,unsigned long parent)
{ return to_native_clock(hw)->rate; }
static int native_clk_determine(struct clk_hw *hw,struct clk_rate_request *req)
{ return 0; }
static int native_clk_rate(struct clk_hw *hw,unsigned long rate,unsigned long parent)
{ to_native_clock(hw)->rate=rate;return 0; }
static const struct clk_ops native_clk_ops={.prepare=native_clk_prepare,.unprepare=native_clk_unprepare,
 .set_rate=native_clk_rate,.determine_rate=native_clk_determine,.recalc_rate=native_clk_recalc};
static struct native_clock clocks[] = {
 {.id=Q6PRM_HW_CORE_ID_LPASS,.vote=true}, {.id=Q6PRM_HW_CORE_ID_DCODEC,.vote=true},
 {.id=Q6PRM_LPASS_CLK_ID_TX_CORE_MCLK,.rate=19200000},
 {.id=Q6PRM_LPASS_CLK_ID_RX_CORE_TX_MCLK,.rate=19200000},
 {.id=Q6PRM_LPASS_CLK_ID_WSA_CORE_TX_MCLK,.rate=19200000},
};
static int clocks_registered;
static int clocks_init(void)
{
 static const char *const names[]={"a14-prm-macro","a14-prm-dcodec","a14-prm-tx","a14-prm-rx","a14-prm-wsa"};
 static const char *const clients[]={"a14-va_macro","a14-rx_macro","a14-tx_macro","a14-wsa_macro"};
 int i,ret;
 for(i=0;i<ARRAY_SIZE(clocks);i++) {
  struct clk_init_data init={.name=names[i],.ops=&native_clk_ops};
  clocks[i].hw.init=&init;
  ret=clk_hw_register(&clockdev->dev,&clocks[i].hw);
  if(ret)return ret;
  clocks_registered++;
 }
 for(i=0;i<ARRAY_SIZE(clients);i++) {
  ret=alias_clock(&clocks[0].hw,"macro",clients[i]);if(ret)return ret;
  ret=alias_clock(&clocks[1].hw,"dcodec",clients[i]);if(ret)return ret;
  ret=alias_clock(&clocks[i==1?3:i==3?4:2].hw,"mclk",clients[i]);if(ret)return ret;
 }
 ret=alias_clock(&clocks[0].hw,"core",CTRL);if(ret)return ret;
 return alias_clock(&clocks[1].hw,"audio",CTRL);
}

static void __iomem *reset_audio,*reset_lpass;
static DEFINE_MUTEX(reset_lock);
static const u32 reset_offsets[]={0xb0,0xa0,0xc010};
static int reset_set(struct reset_controller_dev *rcdev,unsigned long id,bool asserted)
{
 void __iomem *reg;
 u32 val;
 if(id>=4)return -EINVAL;
 if (id == 3) {
  int ret;

  if (!amp_reset)
   return -EPROBE_DEFER;
  ret = gpiod_set_value_cansleep(amp_reset, asserted);
  if (ret)
   return ret;
  if (!asserted) {
   usleep_range(1000, 1500);
   dev_info(rcdev->dev, "shared WSA884x reset released\n");
  }
  return 0;
 }
 reg=(id==2?reset_lpass:reset_audio)+reset_offsets[id];
 mutex_lock(&reset_lock);
 val=readl(reg);val=asserted?val|BIT(1):val&~BIT(1);writel(val,reg);readl(reg);
 mutex_unlock(&reset_lock);
 return 0;
}
static int native_reset_assert(struct reset_controller_dev *r,unsigned long i){return reset_set(r,i,true);}
static int native_reset_deassert(struct reset_controller_dev *r,unsigned long i){return reset_set(r,i,false);}
static int native_reset_pulse(struct reset_controller_dev *r,unsigned long i)
{
 int ret=reset_set(r,i,true);if(ret)return ret;usleep_range(10,20);return reset_set(r,i,false);
}
static const struct reset_control_ops reset_ops={.assert=native_reset_assert,.deassert=native_reset_deassert,.reset=native_reset_pulse};
static struct reset_controller_dev resets={.owner=THIS_MODULE,.ops=&reset_ops,.nr_resets=4};
static int a14_reset_probe(struct platform_device *pdev)
{
 struct device *dev = &pdev->dev;
 struct gpio_desc *gpio;
 void __iomem *audio, *lpass;
 int ret;

 gpio = devm_gpiod_get(dev, "amp", GPIOD_ASIS);
 if (IS_ERR(gpio))
  return dev_err_probe(dev, PTR_ERR(gpio), "speaker reset GPIO unavailable\n");

 audio = devm_ioremap(dev, 0x6b6c000, 0x1000);
 lpass = devm_ioremap(dev, 0x6ea0000, 0x12000);
 if (!audio || !lpass)
  return -ENOMEM;

 amp_reset = gpio;
 reset_audio = audio;
 reset_lpass = lpass;
 resets.dev = dev;
 resets.fwnode = dev_fwnode(dev);
 resets.fwnode_reset_n_cells = 1;
 ret = devm_reset_controller_register(dev, &resets);
 if (ret) {
  amp_reset = NULL;
  reset_audio = NULL;
  reset_lpass = NULL;
  return dev_err_probe(dev, ret, "audio reset controller registration failed\n");
 }
 return 0;
}

static void a14_reset_remove(struct platform_device *pdev)
{
 gpiod_set_value_cansleep(amp_reset, 1);
 amp_reset = NULL;
 reset_audio = NULL;
 reset_lpass = NULL;
}

static struct platform_driver a14_reset_driver = {
 .probe = a14_reset_probe,
 .remove = a14_reset_remove,
 .driver = { .name = "a14-audio-resets" },
};

static int a14_register_resets(void)
{
 return platform_driver_register(&a14_reset_driver);
}

static void a14_unregister_resets(void)
{
 platform_driver_unregister(&a14_reset_driver);
}


static unsigned long swr_clk_cfg[]={PIN_CONF_PACKED(PIN_CONFIG_DRIVE_STRENGTH,2),PIN_CONF_PACKED(PIN_CONFIG_SLEW_RATE,1),PIN_CONF_PACKED(PIN_CONFIG_BIAS_DISABLE,1)};
static unsigned long swr_data_cfg[]={PIN_CONF_PACKED(PIN_CONFIG_DRIVE_STRENGTH,2),PIN_CONF_PACKED(PIN_CONFIG_SLEW_RATE,1),PIN_CONF_PACKED(PIN_CONFIG_BIAS_BUS_HOLD,1)};
static unsigned long dmic_clk_cfg[]={PIN_CONF_PACKED(PIN_CONFIG_DRIVE_STRENGTH,8),PIN_CONF_PACKED(PIN_CONFIG_LEVEL,1)};
static unsigned long dmic_data_cfg[]={PIN_CONF_PACKED(PIN_CONFIG_DRIVE_STRENGTH,8),PIN_CONF_PACKED(PIN_CONFIG_INPUT_ENABLE,1)};
static unsigned long amp_reset_cfg[] = {
 PIN_CONF_PACKED(PIN_CONFIG_DRIVE_STRENGTH, 16),
 PIN_CONF_PACKED(PIN_CONFIG_BIAS_DISABLE, 1),
 PIN_CONF_PACKED(PIN_CONFIG_LEVEL, 0),
};
#define MUX(d,g,f) PIN_MAP_MUX_GROUP(d,"default",CTRL,g,f)
#define CFG(d,g,c) PIN_MAP_CONFIGS_GROUP(d,"default",CTRL,g,c)
static struct pinctrl_map pin_maps[]={
 MUX("a14-audio-resets","gpio12","gpio"),CFG("a14-audio-resets","gpio12",amp_reset_cfg),
 MUX("a14-qcom-soundwire.0","gpio10","wsa_swr_clk"),CFG("a14-qcom-soundwire.0","gpio10",swr_clk_cfg),
 MUX("a14-qcom-soundwire.0","gpio11","wsa_swr_data"),CFG("a14-qcom-soundwire.0","gpio11",swr_data_cfg),
 MUX("a14-qcom-soundwire.1","gpio3","swr_rx_clk"),CFG("a14-qcom-soundwire.1","gpio3",swr_clk_cfg),
 MUX("a14-qcom-soundwire.1","gpio4","swr_rx_data"),CFG("a14-qcom-soundwire.1","gpio4",swr_data_cfg),
 MUX("a14-qcom-soundwire.1","gpio5","swr_rx_data"),CFG("a14-qcom-soundwire.1","gpio5",swr_data_cfg),
 MUX("a14-qcom-soundwire.2","gpio0","swr_tx_clk"),CFG("a14-qcom-soundwire.2","gpio0",swr_clk_cfg),
 MUX("a14-qcom-soundwire.2","gpio1","swr_tx_data"),CFG("a14-qcom-soundwire.2","gpio1",swr_data_cfg),
 MUX("a14-qcom-soundwire.2","gpio2","swr_tx_data"),CFG("a14-qcom-soundwire.2","gpio2",swr_data_cfg),
 MUX("a14-va_macro","gpio6","dmic1_clk"),CFG("a14-va_macro","gpio6",dmic_clk_cfg),
 MUX("a14-va_macro","gpio7","dmic1_data"),CFG("a14-va_macro","gpio7",dmic_data_cfg),
};
#undef MUX
#undef CFG
static bool pin_maps_registered;
static const struct software_node_ref_args amp_gpio[]={SOFTWARE_NODE_REFERENCE(&lpi_node,12,GPIO_ACTIVE_LOW)};
static const struct property_entry reset_properties[]={PROPERTY_ENTRY_REF_ARRAY("amp-gpios",amp_gpio),PROPERTY_ENTRY_U32("#reset-cells",1),{}};
const struct software_node a14_reset_node={.name="a14-audio-resets",.properties=reset_properties};

static int a14_soundwire_irq(u32 gsi)
{
 unsigned int irq;
 int ret;

 /* ACPI and the native board can describe the same interrupt. */
 if (!acpi_gsi_to_irq(gsi, &irq)) {
  pr_info("a14-native-audio: SoundWire GSI %u retains IRQ %u type %#x\n",
          gsi, irq, irq_get_trigger_type(irq));
  return irq;
 }

 ret = acpi_register_gsi(NULL, gsi, ACPI_LEVEL_SENSITIVE, ACPI_ACTIVE_HIGH);
 if (ret < 0)
  pr_err("a14-native-audio: SoundWire GSI %u mapping failed: %d\n", gsi, ret);
 return ret;
}

static struct platform_device *add_device(struct device *parent,const char *name,int id,
 resource_size_t addr,resource_size_t len,unsigned int gsi,unsigned int wake,
 const struct property_entry *props,const struct software_node *node)
{
 struct platform_device *pdev;
 struct resource res[3];
 int n=0,irq,ret;
 if(ndevices>=ARRAY_SIZE(devices))return ERR_PTR(-E2BIG);
 pdev=platform_device_alloc(name,id);if(!pdev)return ERR_PTR(-ENOMEM);
 pdev->dev.parent=parent;
 if(addr)res[n++]=(struct resource)DEFINE_RES_MEM(addr,len);
 if(gsi) {
  irq=a14_soundwire_irq(gsi);
  if(irq<0){ret=irq;goto err;}
  res[n++]=(struct resource)DEFINE_RES_IRQ(irq);
 }
 if(wake) {
  irq=a14_soundwire_irq(wake);
  if(irq<0){ret=irq;goto err;}
  res[n++]=(struct resource)DEFINE_RES_IRQ(irq);
 }
 if(n){ret=platform_device_add_resources(pdev,res,n);if(ret)goto err;}
 if(node)device_set_node(&pdev->dev,software_node_fwnode(node));
 if(props){ret=device_create_managed_software_node(&pdev->dev,props,NULL);if(ret)goto err;}
 ret=platform_device_add(pdev);if(ret)goto err;
 devices[ndevices++]=pdev;return pdev;
err:
 dev_err(parent, "%s.%d registration failed: %d\n", name, id, ret);
 platform_device_put(pdev);return ERR_PTR(ret);
}

static void a14_put_sdw_device(void *data)
{
 put_device(data);
}

static int a14_match_hdmi_codec(struct device *dev, const void *unused)
{
 return !strcmp(to_platform_device(dev)->name, "hdmi-audio-codec") &&
        dev->parent &&
        device_property_read_bool(dev->parent, "qcom,a14-acpi-dp2-external");
}

int a14_card_links(struct snd_soc_card *card)
{
 static const char *const names[]={"VA Capture","WCD Capture","WCD Playback","WSA Playback",
                                   "HDMI Playback"};
 static const char *const cpu_names[]={"VA_CODEC_DMA_TX_0","TX_CODEC_DMA_TX_3","RX_CODEC_DMA_RX_0",
                                       "WSA_CODEC_DMA_RX_0","DISPLAY_PORT_RX_2"};
 struct snd_soc_dai_link *links;
 struct snd_soc_dai_link_component *cpus,*platforms,*codecs;
 struct device *sdw_devices[A14_SDW_CODEC_COUNT];
 struct device *hdmi;
 unsigned int i, nlinks=4;
 int ret;
 if(!native_ready)return -EPROBE_DEFER;
 for(i=0;i<ARRAY_SIZE(sdw_devices);i++) {
  struct device *codec = bus_find_device_by_fwnode(&sdw_bus_type,
                                     software_node_fwnode(&a14_sdw_nodes[i]));
  if(!codec)return -EPROBE_DEFER;
  ret=devm_add_action_or_reset(card->dev,a14_put_sdw_device,codec);
  if(ret)return ret;
  if(!device_is_bound(codec))return -EPROBE_DEFER;
  sdw_devices[i]=codec;
 }
 hdmi=bus_find_device(&platform_bus_type,NULL,NULL,a14_match_hdmi_codec);
 if(hdmi && !device_is_bound(hdmi)) {
  put_device(hdmi);
  hdmi=NULL;
 }
 if(hdmi) {
  ret=devm_add_action_or_reset(card->dev,a14_put_sdw_device,hdmi);
  if(ret)return ret;
  nlinks++;
 }
 links=devm_kcalloc(card->dev,nlinks,sizeof(*links),GFP_KERNEL);
 cpus=devm_kcalloc(card->dev,nlinks,sizeof(*cpus),GFP_KERNEL);
 platforms=devm_kcalloc(card->dev,nlinks,sizeof(*platforms),GFP_KERNEL);
 codecs=devm_kcalloc(card->dev,hdmi ? 12 : 11,sizeof(*codecs),GFP_KERNEL);
 if(!links||!cpus||!platforms||!codecs)return -ENOMEM;
 for(i=0;i<nlinks;i++) {
  cpus[i].name="q6apm-lpass-dais";cpus[i].dai_name=cpu_names[i];
  platforms[i].name="gprsvc:q6apm:2:1";
  links[i].name=names[i];links[i].stream_name=names[i];
  links[i].cpus=&cpus[i];links[i].num_cpus=1;
  links[i].platforms=&platforms[i];links[i].num_platforms=1;
  links[i].no_pcm=1;links[i].nonatomic=1;links[i].ignore_pmdown_time=1;
 }
 codecs[0]=(struct snd_soc_dai_link_component){.name="a14-va_macro",.dai_name="va_macro_tx1"};
 links[0].codecs=&codecs[0];links[0].num_codecs=1;
 codecs[1]=(struct snd_soc_dai_link_component){.name="a14-wcd938x-codec",.dai_name="wcd938x-sdw-tx"};
 codecs[2]=(struct snd_soc_dai_link_component){.name="a14-qcom-soundwire.2",.dai_name="SDW Pin1"};
 codecs[3]=(struct snd_soc_dai_link_component){.name="a14-tx_macro",.dai_name="tx_macro_tx1"};
 links[1].codecs=&codecs[1];links[1].num_codecs=3;
 codecs[4]=(struct snd_soc_dai_link_component){.name="a14-wcd938x-codec",.dai_name="wcd938x-sdw-rx"};
 codecs[5]=(struct snd_soc_dai_link_component){.name="a14-qcom-soundwire.1",.dai_name="SDW Pin0"};
 codecs[6]=(struct snd_soc_dai_link_component){.name="a14-rx_macro",.dai_name="rx_macro_rx1"};
 links[2].codecs=&codecs[4];links[2].num_codecs=3;
 codecs[7]=(struct snd_soc_dai_link_component){.name=dev_name(sdw_devices[0]),.dai_name="SPKR"};
 codecs[8]=(struct snd_soc_dai_link_component){.name=dev_name(sdw_devices[1]),.dai_name="SPKR"};
 codecs[9]=(struct snd_soc_dai_link_component){.name="a14-qcom-soundwire.0",.dai_name="SDW Pin0"};
 codecs[10]=(struct snd_soc_dai_link_component){.name="a14-wsa_macro",.dai_name="wsa_macro_rx1"};
 links[3].codecs=&codecs[7];links[3].num_codecs=4;
 if(hdmi) {
  codecs[11]=(struct snd_soc_dai_link_component){
   .name=dev_name(hdmi),.dai_name="i2s-hifi",
  };
  links[4].codecs=&codecs[11];links[4].num_codecs=1;
  links[4].playback_only=1;
  dev_info(card->dev,"A14 HDMI audio bound to %s\n",dev_name(hdmi));
 }
 card->name="X1E80100-A14-ACPI";
 card->dai_link=links;card->num_links=nlinks;
 card->components="Speaker WSA8845 Headphones WCD9385 Mic";
 return a14_configure_card_dapm(card, dev_name(sdw_devices[0]), dev_name(sdw_devices[1]));
}

struct driver_entry {int (*start)(void);void (*stop)(void);};
static const struct driver_entry drivers[]={
 {a14_register_va,a14_unregister_va},
 {a14_register_rx,a14_unregister_rx},
 {a14_register_tx,a14_unregister_tx},
 {a14_register_wsa,a14_unregister_wsa},
 {a14_register_lpi,a14_unregister_lpi},
 {a14_register_resets,a14_unregister_resets},
 {a14_register_swr,a14_unregister_swr},
 {a14_register_wsa_codec,a14_unregister_wsa_codec},
 {a14_register_wcd_sdw,a14_unregister_wcd_sdw},
 {a14_register_wcd_codec,a14_unregister_wcd_codec},
 {a14_register_fe,a14_unregister_fe},
 {a14_register_card,a14_unregister_card},
};
static unsigned int ndrivers;

static struct gpiod_lookup_table wcd_gpio_lookup={
 .dev_id="a14-wcd938x-codec",
 .table={ GPIO_LOOKUP("QCOM0C0C:00",191,"reset",GPIO_ACTIVE_LOW),{} }
};
static bool wcd_lookup_registered;

#define A14_RPMH_SUPPLIER "qcom-rpmh-native-regulators"
#define A14_VA_MIC_SUPPLIER A14_RPMH_SUPPLIER ".56"
#define A14_MIC_VOLTAGE_UV 1800000

static struct regulator_consumer_supply va_mic_consumers[] = {
 REGULATOR_SUPPLY("vreg_l1b_1p8", A14_VA_MIC_SUPPLIER),
 REGULATOR_SUPPLY("vdd-micb", "a14-va_macro"),
};

static const struct rpmh_regulator_platform_entry va_mic_rail = {
 .pmic = RPMH_REGULATOR_PM8550, .pmic_id = 'b', .resource = "ldo1",
 .name = "vreg_l1b_1p8", .supply = "vreg_s4c_1p8",
 .min_uv = A14_MIC_VOLTAGE_UV, .max_uv = A14_MIC_VOLTAGE_UV,
 .valid_ops_mask = REGULATOR_CHANGE_STATUS | REGULATOR_CHANGE_VOLTAGE,
 .preserve_boot = true,
 .consumers = va_mic_consumers,
 .num_consumers = ARRAY_SIZE(va_mic_consumers),
};

static const struct rpmh_regulator_platform_data va_mic_supply = {
 .root_supply = "vreg_s4c_1p8", .entries = &va_mic_rail,
 .num_entries = 1, .timeout_ms = 1000,
};

static const struct property_entry va_mic_rpmh_properties[] = {
 PROPERTY_ENTRY_BOOL("qcom,a14-native-icc"), {},
};

static int a14_register_va_mic_supply(void)
{
 struct platform_device *pdev;
 struct regulator *rail;
 struct device *boot;
 struct tcs_cmd command;
 u32 address;
 int ret;

 address = cmd_db_read_addr("ldob1");
 if (!address || cmd_db_read_slave_id("ldob1") != CMD_DB_HW_VRM)
  return -ENODEV;

 boot = bus_find_device_by_name(&platform_bus_type, NULL, A14_RPMH_SUPPLIER);
 if (!boot || !device_is_bound(boot)) {
  put_device(boot);
  return -EPROBE_DEFER;
 }

 pdev = platform_device_alloc(A14_RPMH_SUPPLIER, 56);
 if (!pdev) {
  put_device(boot);
  return -ENOMEM;
 }
 pdev->dev.parent = boot->parent;
 ret = platform_device_add_data(pdev, &va_mic_supply, sizeof(va_mic_supply));
 if (!ret)
  ret = device_create_managed_software_node(&pdev->dev, va_mic_rpmh_properties, NULL);
 if (!ret)
  ret = platform_device_add(pdev);
 put_device(boot);
 if (ret) {
  platform_device_put(pdev);
  return ret;
 }

 devices[ndevices++] = pdev;
 if (!device_is_bound(&pdev->dev))
  return -EPROBE_DEFER;

 rail = devm_regulator_get_optional(&pdev->dev, va_mic_rail.name);
 if (IS_ERR(rail))
  return PTR_ERR(rail);

 command = (struct tcs_cmd){ .addr = address + 4 };
 ret = rpmh_read(&pdev->dev, &command);
 if (ret)
  return ret;

 if (command.data & BIT(0)) {
  command.addr = address;
  ret = rpmh_read(&pdev->dev, &command);
  if (ret)
   return ret;
  if ((command.data & GENMASK(12, 0)) * 1000 != A14_MIC_VOLTAGE_UV)
   return -ERANGE;
 } else {
  ret = regulator_set_voltage(rail, A14_MIC_VOLTAGE_UV, A14_MIC_VOLTAGE_UV);
  if (ret)
   return ret;
 }
 dev_info(&pdev->dev, "VA microphone bias available at %u uV\n", A14_MIC_VOLTAGE_UV);
 return 0;
}

static int native_board_init(void)
{
 struct platform_device *pdev,*lpi,*resetdev;
 struct device *prm,*apm;
 acpi_handle h;
 int i,ret;
 const char *board=dmi_get_system_info(DMI_BOARD_NAME);
 const char *product=dmi_get_system_info(DMI_PRODUCT_NAME);
 if(!acpi_disabled && ((board&&!strcmp(board,"UX3407RA"))||(product&&strstr(product,"UX3407RA")))){}else return -ENODEV;
 if(ACPI_FAILURE(acpi_get_handle(NULL,"\\_SB.ADSP.ADCM",&h)))return -ENODEV;
 adcm_adev=acpi_get_acpi_dev(h);if(!adcm_adev)return -ENODEV;
 if(ACPI_FAILURE(acpi_get_handle(NULL,"\\_SB.ADSP.ADCM.AUCD",&h)))return -ENODEV;
 aucd_adev=acpi_get_acpi_dev(h);if(!aucd_adev)return -ENODEV;
 aucd=&aucd_adev->dev;
 ret=a14_acpi_audio_enable_supplies();
 if(ret)return dev_err_probe(aucd,ret,"isolated native audio supplies unavailable\n");
 prm=bus_find_device_by_name(&aprbus,NULL,"gprsvc:q6prm:2:2");
 if(!prm)return -ENODEV;
 if(!device_is_bound(prm)){put_device(prm);return -EPROBE_DEFER;}
 clockdev=add_device(prm,"a14-prm-clocks",PLATFORM_DEVID_NONE,0,0,0,0,NULL,NULL);put_device(prm);
 if(IS_ERR(clockdev))return PTR_ERR(clockdev);
 ret=clocks_init();if(ret)return ret;
 for(i=0;i<ARRAY_SIZE(a14_sdw_nodes);i++){ret=software_node_register(&a14_sdw_nodes[i]);if(ret)return ret;slave_nodes_registered++;}
 ret=software_node_register(&lpi_node);if(ret)return ret;lpi_node_registered=true;
 ret=software_node_register(&a14_reset_node);if(ret)return ret;reset_node_registered=true;
 ret=pinctrl_register_mappings(pin_maps,ARRAY_SIZE(pin_maps));if(ret)return ret;pin_maps_registered=true;
 for(i=0;i<ARRAY_SIZE(drivers);i++){ret=drivers[i].start();if(ret)return ret;ndrivers++;}
 lpi=platform_device_alloc(CTRL,PLATFORM_DEVID_NONE);if(!lpi)return -ENOMEM;
 lpi->dev.parent=&adcm_adev->dev;device_set_node(&lpi->dev,software_node_fwnode(&lpi_node));
 { struct resource res[]={DEFINE_RES_MEM(0x6e80000,0x20000),DEFINE_RES_MEM(0x7250000,0x10000)};
   ret=platform_device_add_resources(lpi,res,ARRAY_SIZE(res));if(ret){platform_device_put(lpi);return ret;}}
 ret=platform_device_add(lpi);if(ret){platform_device_put(lpi);return ret;}devices[ndevices++]=lpi;
 if(!device_is_bound(&lpi->dev))return -EPROBE_DEFER;
 resetdev=add_device(&lpi->dev,"a14-audio-resets",PLATFORM_DEVID_NONE,0,0,0,0,NULL,&a14_reset_node);
 if(IS_ERR(resetdev))return PTR_ERR(resetdev);
 if(!device_is_bound(&resetdev->dev))
  return dev_err_probe(&resetdev->dev,-EPROBE_DEFER,"audio reset driver unavailable\n");
 /* The native WCD reset line is the board's dedicated TLMM pin. */
 gpiod_add_lookup_table(&wcd_gpio_lookup);wcd_lookup_registered=true;
 ret=a14_register_va_mic_supply();
 if(ret)return dev_err_probe(aucd,ret,"VA microphone supply unavailable\n");
 pdev=add_device(&adcm_adev->dev,"a14-va_macro",PLATFORM_DEVID_NONE,0x6d44000,0x1000,0,0,va_properties,NULL);
 if(IS_ERR(pdev))return PTR_ERR(pdev);
 if(!device_is_bound(&pdev->dev))return -EPROBE_DEFER;
 pdev=add_device(&adcm_adev->dev,"a14-rx_macro",PLATFORM_DEVID_NONE,0x6ac0000,0x1000,0,0,rx_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(&adcm_adev->dev,"a14-tx_macro",PLATFORM_DEVID_NONE,0x6ae0000,0x1000,0,0,tx_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(&adcm_adev->dev,"a14-wsa_macro",PLATFORM_DEVID_NONE,0x6b00000,0x1000,0,0,wsa_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(&adcm_adev->dev,"a14-qcom-soundwire",0,0x6b10000,0x10000,202,0,swr0_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(&adcm_adev->dev,"a14-qcom-soundwire",1,0x6ad0000,0x10000,187,0,swr1_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(&adcm_adev->dev,"a14-qcom-soundwire",2,0x6d30000,0x10000,528,552,swr2_properties,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 pdev=add_device(aucd,"a14-wcd938x-codec",PLATFORM_DEVID_NONE,0,0,0,0,wcd_properties,NULL);
 if(IS_ERR(pdev))return PTR_ERR(pdev);
 apm=bus_find_device_by_name(&platform_bus_type,NULL,"q6apm-dai");
 if(!apm)return -ENODEV;
 if(!apm->driver || strcmp(apm->driver->name,"a14-q6apm-dai"))ret=-ENODEV;
 else ret=a14_acpi_audio_dma_validate(apm);
 if(ret)dev_err(apm,"native audio frontend unavailable: %d\n",ret);
 put_device(apm);if(ret)return ret;
 native_ready=true;
 pdev=add_device(&adcm_adev->dev,"a14-snd-x1e80100",PLATFORM_DEVID_NONE,0,0,0,0,NULL,NULL);if(IS_ERR(pdev))return PTR_ERR(pdev);
 dev_info(&pdev->dev,"native UX3407RA AudioReach board registered\n");
 return 0;
}

static void native_board_exit(void)
{
 native_ready=false;
 /* FE is an APM child: release it before removing clocks and codecs. */
 {
  struct device *fe=bus_find_device_by_name(&platform_bus_type,NULL,"q6apm-dai");
  if(fe){if(fe->driver&&!strcmp(fe->driver->name,"a14-q6apm-dai"))device_release_driver(fe);put_device(fe);}
 }
 while(ndevices){
  struct platform_device *p=devices[--ndevices];
  if(p!=clockdev)platform_device_unregister(p);
 }
 while(ndrivers)drivers[--ndrivers].stop();
 if(wcd_lookup_registered){gpiod_remove_lookup_table(&wcd_gpio_lookup);wcd_lookup_registered=false;}
 while(nlookups)clkdev_drop(lookups[--nlookups]);
 while(clocks_registered)clk_hw_unregister(&clocks[--clocks_registered].hw);
 if(clockdev&&!IS_ERR(clockdev)){platform_device_unregister(clockdev);clockdev=NULL;}
 if(pin_maps_registered){pinctrl_unregister_mappings(pin_maps);pin_maps_registered=false;}
 if(reset_node_registered){software_node_unregister(&a14_reset_node);reset_node_registered=false;}
 if(lpi_node_registered){software_node_unregister(&lpi_node);lpi_node_registered=false;}
 while(slave_nodes_registered)software_node_unregister(&a14_sdw_nodes[--slave_nodes_registered]);
 if(aucd_adev){acpi_dev_put(aucd_adev);aucd_adev=NULL;}
 if(adcm_adev){acpi_dev_put(adcm_adev);adcm_adev=NULL;}
}
static int __init native_init(void)
{
 int ret=native_board_init();
 if(ret){pr_err("a14-native-audio: board registration failed: %d\n",ret);native_board_exit();}
 return ret;
}
module_init(native_init);
module_exit(native_board_exit);
MODULE_DESCRIPTION("ASUS UX3407RA native ACPI AudioReach and SoundWire board");
MODULE_LICENSE("GPL");
