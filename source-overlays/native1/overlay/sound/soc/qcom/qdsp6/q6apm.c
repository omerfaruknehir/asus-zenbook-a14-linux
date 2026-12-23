// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2020, Linaro Limited

#include <dt-bindings/soc/qcom,gpr.h>
#include <linux/delay.h>
#include <linux/dmi.h>
#include <linux/platform_device.h>
#include <linux/jiffies.h>
#include <linux/unaligned.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/overflow.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/soc/qcom/apr.h>
#include <linux/wait.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>
#include <sound/pcm.h>
#include "audioreach.h"
#include "q6apm.h"

int a14_acpi_audio_dma_configure(struct device *dev);

/* Graph Management */
struct apm_graph_mgmt_cmd {
	struct apm_module_param_data param_data;
	uint32_t num_sub_graphs;
	uint32_t sub_graph_id_list[];
} __packed;

#define APM_GRAPH_MGMT_PSIZE(p, n) ALIGN(struct_size(p, sub_graph_id_list, n), 8)

static struct q6apm *g_apm;
static DEFINE_MUTEX(q6apm_graph_lock);

#include "a14_oem_graph.inc"
#include "a14_pregain_transport.inc"

int q6apm_send_cmd_sync(struct q6apm *apm, struct gpr_pkt *pkt,
			uint32_t rsp_opcode)
{
	gpr_device_t *gdev = apm->gdev;

	pkt->hdr.dest_domain = audioreach_gpr_dest_domain(gdev);

	return audioreach_send_cmd_sync(&gdev->dev, gdev, &apm->result, &apm->lock,
					NULL, &apm->wait, pkt, rsp_opcode);
}

static struct audioreach_graph *q6apm_get_audioreach_graph(struct q6apm *apm, uint32_t graph_id)
{
	struct audioreach_graph_info *info;
	struct audioreach_graph *graph;
	int ret;

	guard(mutex)(&q6apm_graph_lock);
	graph = idr_find(&apm->graph_idr, graph_id);
	if (graph) {
		kref_get(&graph->refcount);
		return graph;
	}
	info = idr_find(&apm->graph_info_idr, graph_id);
	if (!info)
		return ERR_PTR(-ENODEV);
	graph = a14_oem_graph_storage(graph_id);
	if (!graph)
		return ERR_PTR(-ENOMEM);
	graph->apm = apm;
	graph->info = info;
	graph->id = graph_id;
	if (graph_id == 3)
		dev_info(&apm->gdev->dev,
			 "A14 mic: FE graph connection %#x:%u -> %#x:%u\n",
			 info->src_mod_inst_id, info->src_mod_op_port_id,
			 info->dst_mod_inst_id, info->dst_mod_ip_port_id);
	graph->graph = a14_oem_graph_packet(apm, info, graph);
	if (IS_ERR(graph->graph)) {
		ret = PTR_ERR(graph->graph);
		goto free_graph;
	}
	ret = idr_alloc(&apm->graph_idr, graph, graph_id,
			graph_id + 1, GFP_KERNEL);
	if (ret < 0)
		goto free_packet;
	ret = q6apm_send_cmd_sync(apm, graph->graph, 0);
	if (ret) {
		idr_remove(&apm->graph_idr, graph_id);
		goto free_packet;
	}
	kref_init(&graph->refcount);
	return graph;

free_packet:
	kfree(graph->graph);
free_graph:
	kfree(graph);
	return ERR_PTR(ret);
}

static int audioreach_graph_mgmt_cmd(struct audioreach_graph *graph, uint32_t opcode)
{
	struct audioreach_graph_info *info = graph->info;
	int num_sub_graphs = info->num_sub_graphs;
	struct apm_module_param_data *param_data;
	struct apm_graph_mgmt_cmd *mgmt_cmd;
	struct audioreach_sub_graph *sg;
	struct q6apm *apm = graph->apm;
	int i = 0, payload_size = APM_GRAPH_MGMT_PSIZE(mgmt_cmd, num_sub_graphs);

	struct gpr_pkt *pkt __free(kfree) = audioreach_alloc_apm_cmd_pkt(payload_size, opcode, 0);
	if (IS_ERR(pkt))
		return PTR_ERR(pkt);

	mgmt_cmd = (void *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE;

	mgmt_cmd->num_sub_graphs = num_sub_graphs;

	param_data = &mgmt_cmd->param_data;
	param_data->module_instance_id = APM_MODULE_INSTANCE_ID;
	param_data->param_id = APM_PARAM_ID_SUB_GRAPH_LIST;
	param_data->param_size = payload_size - APM_MODULE_PARAM_DATA_SIZE;

	list_for_each_entry(sg, &info->sg_list, node)
		mgmt_cmd->sub_graph_id_list[i++] = sg->sub_graph_id;

	return q6apm_send_cmd_sync(apm, pkt, 0);
}

static void q6apm_put_audioreach_graph(struct kref *ref)
{
	struct audioreach_graph *graph;
	struct q6apm *apm;

	graph = container_of(ref, struct audioreach_graph, refcount);
	apm = graph->apm;
	lockdep_assert_held(&q6apm_graph_lock);
	audioreach_a14_gain_before_stop(graph);
	audioreach_a14_speaker_graph_closed(graph);
	audioreach_graph_mgmt_cmd(graph, APM_CMD_GRAPH_CLOSE);
	idr_remove(&apm->graph_idr, graph->id);
	kfree(graph->graph);
	kfree(graph);
}

static void q6apm_graph_put_ref(struct audioreach_graph *graph)
{
	guard(mutex)(&q6apm_graph_lock);
	kref_put(&graph->refcount, q6apm_put_audioreach_graph);
}

int q6apm_a14_set_sp_mode(unsigned int mode)
{
	guard(mutex)(&q6apm_graph_lock);
	if (mode > PARAM_ID_SP_OP_MODE_CALIBRATION)
		return -EINVAL;
	if (mode == audioreach_get_sp_operation_mode())
		return 0;
	if (!g_apm)
		return -ENODEV;
	if (idr_find(&g_apm->graph_idr, CAL_GRAPH_ID))
		return -EBUSY;
	audioreach_set_sp_operation_mode(mode);
	return 1;
}


int q6apm_a14_set_sp_r0t0(struct device *dev, const long *vals, unsigned int count)
{
	struct q6apm *apm = dev_get_drvdata(dev);
	long cur[MAX_SP_VI_SPEAKERS * 2];
	int ret;

	if (!apm)
		return -ENODEV;
	if (!vals || count != ARRAY_SIZE(cur))
		return -EINVAL;

	guard(mutex)(&q6apm_graph_lock);
	audioreach_get_sp_vi_r0t0(cur, count);
	if (!memcmp(cur, vals, sizeof(cur)))
		return 0;
	if (idr_find(&apm->graph_idr, CAL_GRAPH_ID))
		return -EBUSY;
	ret = audioreach_set_sp_vi_r0t0(dev, vals, count);
	return ret < 0 ? ret : 1;
}

static int q6apm_get_apm_state(struct q6apm *apm)
{
	struct gpr_pkt *pkt __free(kfree) = audioreach_alloc_apm_cmd_pkt(0,
								APM_CMD_GET_SPF_STATE, 0);
	if (IS_ERR(pkt))
		return PTR_ERR(pkt);

	int ret = q6apm_send_cmd_sync(apm, pkt, APM_CMD_RSP_GET_SPF_STATE);

	if (ret < 0)
		return ret;
	return apm->state;
}

bool q6apm_is_adsp_ready(void)
{
	if (g_apm)
		return q6apm_get_apm_state(g_apm) > 0;

	return false;
}
EXPORT_SYMBOL_GPL(q6apm_is_adsp_ready);

static struct audioreach_module *__q6apm_find_module_by_mid(struct q6apm *apm,
						    struct audioreach_graph_info *info,
						    uint32_t mid)
{
	struct audioreach_container *container;
	struct audioreach_sub_graph *sgs;
	struct audioreach_module *module;

	list_for_each_entry(sgs, &info->sg_list, node) {
		list_for_each_entry(container, &sgs->container_list, node) {
			list_for_each_entry(module, &container->modules_list, node) {
				if (mid == module->module_id)
					return module;
			}
		}
	}

	return NULL;
}

int q6apm_graph_media_format_shmem(struct q6apm_graph *graph,
				   struct audioreach_module_config *cfg)
{
	struct audioreach_module *module;

	if (cfg->direction == SNDRV_PCM_STREAM_CAPTURE) {
		module = q6apm_find_module_by_mid(graph, MODULE_ID_SH_MEM_PUSH_MODE);
		if (!module)
			module = q6apm_find_module_by_mid(graph, MODULE_ID_RD_SHARED_MEM_EP);
	} else {
		module = q6apm_find_module_by_mid(graph, MODULE_ID_SH_MEM_PULL_MODE);
		if (!module)
			module = q6apm_find_module_by_mid(graph, MODULE_ID_WR_SHARED_MEM_EP);
	}

	if (!module) {
		dev_err(graph->dev, "No SHMEM module found in graph\n");
		return -ENODEV;
	}

	return audioreach_set_media_format(graph, module, cfg);
}
EXPORT_SYMBOL_GPL(q6apm_graph_media_format_shmem);

static int __q6apm_map_memory_fixed_region(struct device *dev, unsigned int graph_id,
					   phys_addr_t phys, size_t sz, bool is_pos_buf)
{
	struct audioreach_graph_info *info;
	struct q6apm *apm = dev_get_drvdata(dev->parent);
	struct apm_shared_map_region_payload *mregions;
	struct apm_cmd_shared_mem_map_regions *cmd;
	int payload_size = sizeof(*cmd) + (sizeof(*mregions));
	uint32_t buf_sz;
	void *p;
	uint32_t pos_mask = is_pos_buf ? APM_MMAP_TOKEN_MAP_TYPE_POS_BUF : 0;
	struct gpr_pkt *pkt __free(kfree) = audioreach_alloc_apm_cmd_pkt(payload_size,
					APM_CMD_SHARED_MEM_MAP_REGIONS, (graph_id | pos_mask));

	if (IS_ERR(pkt))
		return PTR_ERR(pkt);

	info = idr_find(&apm->graph_info_idr, graph_id);
	if (!info)
		return -ENODEV;

	if (is_pos_buf) {
		if (info->pos_buf_mem_map_handle)
			return 0;
	} else {
		if (info->mem_map_handle)
			return 0;
	}

	/* DSP expects size should be aligned to 4K */
	buf_sz = ALIGN(sz, 4096);

	p = (void *)pkt + GPR_HDR_SIZE;
	cmd = p;
	cmd->mem_pool_id = APM_MEMORY_MAP_SHMEM8_4K_POOL;
	cmd->num_regions = 1;
	if (is_pos_buf)
		cmd->property_flag = 0x2;
	else
		cmd->property_flag = 0x0;

	mregions = p + sizeof(*cmd);

	mregions->shm_addr_lsw = lower_32_bits(phys);
	mregions->shm_addr_msw = upper_32_bits(phys);
	mregions->mem_size_bytes = buf_sz;

	return q6apm_send_cmd_sync(apm, pkt, APM_CMD_RSP_SHARED_MEM_MAP_REGIONS);
}

int q6apm_map_pos_buffer(struct device *dev, unsigned int graph_id, phys_addr_t phys, size_t sz)
{
	return __q6apm_map_memory_fixed_region(dev, graph_id, phys, sz, true);
}
EXPORT_SYMBOL_GPL(q6apm_map_pos_buffer);

int q6apm_map_memory_fixed_region(struct device *dev, unsigned int graph_id,
				  phys_addr_t phys, size_t sz)
{
	return __q6apm_map_memory_fixed_region(dev, graph_id, phys, sz, false);
}
EXPORT_SYMBOL_GPL(q6apm_map_memory_fixed_region);

int q6apm_alloc_fragments(struct q6apm_graph *graph, unsigned int dir, phys_addr_t phys,
				size_t period_sz, unsigned int periods)
{
	struct audioreach_graph_data *data;
	struct audio_buffer *buf;
	phys_addr_t bytes, end;
	unsigned int i;

	if (!period_sz || period_sz > U32_MAX || !periods ||
	    periods > APM_WRITE_TOKEN_MASK + 1 ||
	    check_mul_overflow((phys_addr_t)period_sz, (phys_addr_t)periods, &bytes) ||
	    check_add_overflow(phys, bytes - 1, &end))
		return -EINVAL;
	if (dir == SNDRV_PCM_STREAM_PLAYBACK)
		data = &graph->rx_data;
	else if (dir == SNDRV_PCM_STREAM_CAPTURE)
		data = &graph->tx_data;
	else
		return -EINVAL;

	guard(mutex)(&graph->lock);
	if (!READ_ONCE(graph->ar_graph))
		return -ESHUTDOWN;
	if (data->buf) {
		if (data->num_periods != periods || data->buf[0].phys != phys ||
		    data->buf[0].size != period_sz)
			return -EBUSY;
	} else {
		buf = kzalloc_objs(struct audio_buffer, periods);
		if (!buf)
			return -ENOMEM;
		for (i = 0; i < periods; i++) {
			buf[i].phys = phys + i * period_sz;
			buf[i].size = period_sz;
		}
		data->buf = buf;
		data->num_periods = periods;
	}
	data->dsp_buf = 0;
	atomic_set(&data->hw_ptr, 0);
	return 0;
}
EXPORT_SYMBOL_GPL(q6apm_alloc_fragments);

static int __q6apm_unmap_memory_fixed_region(struct q6apm *apm, unsigned int graph_id,
					     bool is_pos_buf)
{
	struct apm_cmd_shared_mem_unmap_regions *cmd;
	struct audioreach_graph_info *info;
	uint32_t mem_map_handle;
	uint32_t pos_mask = is_pos_buf ? APM_MMAP_TOKEN_MAP_TYPE_POS_BUF : 0;
	struct gpr_pkt *pkt __free(kfree) = audioreach_alloc_apm_cmd_pkt(sizeof(*cmd),
					APM_CMD_SHARED_MEM_UNMAP_REGIONS, (graph_id | pos_mask));
	if (IS_ERR(pkt))
		return PTR_ERR(pkt);

	info = idr_find(&apm->graph_info_idr, graph_id);
	if (!info)
		return -ENODEV;

	if (is_pos_buf) {
		if (!info->pos_buf_mem_map_handle)
			return 0;
		mem_map_handle = info->pos_buf_mem_map_handle;
	} else {

		if (!info->mem_map_handle)
			return 0;
		mem_map_handle = info->mem_map_handle;
	}

	cmd = (void *)pkt + GPR_HDR_SIZE;
	cmd->mem_map_handle = mem_map_handle;

	return q6apm_send_cmd_sync(apm, pkt, APM_CMD_SHARED_MEM_UNMAP_REGIONS);
}

int q6apm_unmap_memory_fixed_region(struct device *dev, unsigned int graph_id)
{
	return __q6apm_unmap_memory_fixed_region(dev_get_drvdata(dev->parent),
						 graph_id, false);
}
EXPORT_SYMBOL_GPL(q6apm_unmap_memory_fixed_region);

int q6apm_unmap_pos_buffer(struct device *dev, unsigned int graph_id)
{
	return __q6apm_unmap_memory_fixed_region(dev_get_drvdata(dev->parent),
						 graph_id, true);
}
EXPORT_SYMBOL_GPL(q6apm_unmap_pos_buffer);

int q6apm_free_fragments(struct q6apm_graph *graph, unsigned int dir)
{
	audioreach_graph_free_buf(graph);

	return 0;
}
EXPORT_SYMBOL_GPL(q6apm_free_fragments);

int q6apm_remove_initial_silence(struct device *dev, struct q6apm_graph *graph, uint32_t samples)
{
	struct audioreach_module *module;

	module = q6apm_find_module_by_mid(graph, MODULE_ID_PLACEHOLDER_DECODER);
	if (!module)
		return -ENODEV;

	return audioreach_send_u32_param(graph, module, PARAM_ID_REMOVE_INITIAL_SILENCE, samples);
}
EXPORT_SYMBOL_GPL(q6apm_remove_initial_silence);

int q6apm_remove_trailing_silence(struct device *dev, struct q6apm_graph *graph, uint32_t samples)
{
	struct audioreach_module *module;

	module = q6apm_find_module_by_mid(graph, MODULE_ID_PLACEHOLDER_DECODER);
	if (!module)
		return -ENODEV;

	return audioreach_send_u32_param(graph, module, PARAM_ID_REMOVE_TRAILING_SILENCE, samples);
}
EXPORT_SYMBOL_GPL(q6apm_remove_trailing_silence);

int q6apm_enable_compress_module(struct device *dev, struct q6apm_graph *graph, bool en)
{
	struct audioreach_module *module;

	module = q6apm_find_module_by_mid(graph, MODULE_ID_PLACEHOLDER_DECODER);
	if (!module)
		return -ENODEV;

	return audioreach_send_u32_param(graph, module, PARAM_ID_MODULE_ENABLE, en);
}
EXPORT_SYMBOL_GPL(q6apm_enable_compress_module);

int q6apm_set_real_module_id(struct device *dev, struct q6apm_graph *graph,
			     uint32_t codec_id)
{
	struct audioreach_module *module;
	uint32_t module_id;

	module = q6apm_find_module_by_mid(graph, MODULE_ID_PLACEHOLDER_DECODER);
	if (!module)
		return -ENODEV;

	switch (codec_id) {
	case SND_AUDIOCODEC_MP3:
		module_id = MODULE_ID_MP3_DECODE;
		break;
	case SND_AUDIOCODEC_AAC:
		module_id = MODULE_ID_AAC_DEC;
		break;
	case SND_AUDIOCODEC_FLAC:
		module_id = MODULE_ID_FLAC_DEC;
		break;
	case SND_AUDIOCODEC_OPUS_RAW:
		module_id = MODULE_ID_OPUS_DEC;
		break;
	default:
		return -EINVAL;
	}

	return audioreach_send_u32_param(graph, module, PARAM_ID_REAL_MODULE_ID,
					 module_id);
}
EXPORT_SYMBOL_GPL(q6apm_set_real_module_id);

int q6apm_graph_media_format_pcm(struct q6apm_graph *graph, struct audioreach_module_config *cfg)
{
	struct audioreach_graph_info *info = graph->info;
	struct audioreach_sub_graph *sgs;
	struct audioreach_container *container;
	struct audioreach_module *module;
	int ret;

	list_for_each_entry(sgs, &info->sg_list, node) {
		list_for_each_entry(container, &sgs->container_list, node) {
			list_for_each_entry(module, &container->modules_list, node) {
				if ((module->module_id == MODULE_ID_WR_SHARED_MEM_EP) ||
					(module->module_id == MODULE_ID_RD_SHARED_MEM_EP) ||
					(module->module_id == MODULE_ID_SH_MEM_PULL_MODE) ||
					(module->module_id == MODULE_ID_SH_MEM_PUSH_MODE))
					continue;

				ret = a14_oem_media_format(graph, module, cfg);
				if (ret)
					return ret;
			}
		}
	}

	return 0;

}
EXPORT_SYMBOL_GPL(q6apm_graph_media_format_pcm);

int q6apm_write_async(struct q6apm_graph *graph, uint32_t len, uint32_t msw_ts,
		      uint32_t lsw_ts, uint32_t wflags)
{
	struct apm_data_cmd_wr_sh_mem_ep_data_buffer_v2 *write_buffer;
	struct audioreach_graph_data *port = &graph->rx_data;
	struct audio_buffer *ab;
	struct gpr_pkt *pkt __free(kfree) = NULL;
	int ret;

	guard(mutex)(&graph->lock);
	if (!READ_ONCE(graph->ar_graph))
		return -ESHUTDOWN;
	if (graph->id == 1 && graph->shm_iid == 0x6010 &&
	    audioreach_get_sp_operation_mode() == CAL_MODE)
		return 0;
	if (!port->buf || port->dsp_buf >= port->num_periods)
		return -EINVAL;
	ab = &port->buf[port->dsp_buf];
	if (!len || len > ab->size)
		return -EINVAL;

	pkt = audioreach_alloc_pkt(sizeof(*write_buffer),
				   DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2,
				   port->dsp_buf | (len << APM_WRITE_TOKEN_LEN_SHIFT),
				   graph->port->id, graph->shm_iid);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		pkt = NULL;
		return ret;
	}
	write_buffer = (void *)pkt + GPR_HDR_SIZE;
	write_buffer->buf_addr_lsw = lower_32_bits(ab->phys);
	write_buffer->buf_addr_msw = upper_32_bits(ab->phys);
	write_buffer->buf_size = len;
	write_buffer->timestamp_lsw = lsw_ts;
	write_buffer->timestamp_msw = msw_ts;
	write_buffer->mem_map_handle = graph->info->mem_map_handle;
	write_buffer->flags = wflags;
	pkt->hdr.dest_domain = audioreach_gpr_dest_domain(graph->apm->gdev);

	ret = gpr_send_port_pkt(graph->port, pkt);
	if (ret >= 0 && ++port->dsp_buf >= port->num_periods)
		port->dsp_buf = 0;
	return ret;
}
EXPORT_SYMBOL_GPL(q6apm_write_async);

int q6apm_read(struct q6apm_graph *graph)
{
	struct data_cmd_rd_sh_mem_ep_data_buffer_v2 *read_buffer;
	struct audioreach_graph_data *port = &graph->tx_data;
	struct audio_buffer *ab;
	struct gpr_pkt *pkt __free(kfree) = NULL;
	int ret;

	guard(mutex)(&graph->lock);
	if (!READ_ONCE(graph->ar_graph))
		return -ESHUTDOWN;
	if (!port->buf || port->dsp_buf >= port->num_periods)
		return -EINVAL;
	ab = &port->buf[port->dsp_buf];
	pkt = audioreach_alloc_pkt(sizeof(*read_buffer),
				  DATA_CMD_RD_SH_MEM_EP_DATA_BUFFER_V2,
				  port->dsp_buf, graph->port->id, graph->shm_iid);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		pkt = NULL;
		return ret;
	}

	read_buffer = (void *)pkt + GPR_HDR_SIZE;
	read_buffer->buf_addr_lsw = lower_32_bits(ab->phys);
	read_buffer->buf_addr_msw = upper_32_bits(ab->phys);
	read_buffer->mem_map_handle = graph->info->mem_map_handle;
	read_buffer->buf_size = ab->size;
	pkt->hdr.dest_domain = audioreach_gpr_dest_domain(graph->apm->gdev);

	ret = gpr_send_port_pkt(graph->port, pkt);
	if (ret >= 0 && ++port->dsp_buf >= port->num_periods)
		port->dsp_buf = 0;
	return ret;
}
EXPORT_SYMBOL_GPL(q6apm_read);

int q6apm_get_hw_pointer(struct q6apm_graph *graph, int dir)
{
	struct audioreach_graph_data *data;

	if (dir == SNDRV_PCM_STREAM_PLAYBACK)
		data = &graph->rx_data;
	else
		data = &graph->tx_data;

	return (int)atomic_read(&data->hw_ptr);
}
EXPORT_SYMBOL_GPL(q6apm_get_hw_pointer);

static void q6apm_vi_calibration_event(struct device *dev,
				       const struct apm_module_event *event,
				       int payload_size)
{
	const struct event_id_vi_per_spkr_calibration *cali;
	u32 num_ch;

	if (!event || payload_size < (int)sizeof(*event) ||
	    event->event_payload_size > payload_size - sizeof(*event) ||
	    event->event_payload_size < sizeof(*cali))
		return;

	cali = (const struct event_id_vi_per_spkr_calibration *)(event + 1);
	num_ch = cali->num_ch;
	if (!num_ch || num_ch > MAX_SP_VI_SPEAKERS ||
	    num_ch > (event->event_payload_size - sizeof(*cali)) /
		     sizeof(cali->cali_param[0]))
		return;

	audioreach_vi_calibration_event(dev, cali, num_ch);
}

static_assert(sizeof(struct data_cmd_rsp_rd_sh_mem_ep_data_buffer_done_v2) == 56);
static_assert(offsetof(struct data_cmd_rsp_rd_sh_mem_ep_data_buffer_done_v2,
		       timestamp_lsw) == 20);

static bool q6apm_read_done_valid(struct q6apm_graph *graph,
				const struct data_cmd_rsp_rd_sh_mem_ep_data_buffer_done_v2 *done,
				u32 token)
{
	const struct audio_buffer *buf;

	if (!graph->tx_data.buf || token >= graph->tx_data.num_periods)
		return false;
	buf = &graph->tx_data.buf[token];
	if (upper_32_bits(buf->phys) != done->buf_addr_msw ||
	    lower_32_bits(buf->phys) != done->buf_addr_lsw ||
	    done->data_size > buf->size)
		return false;

	/* PCM capture advances by whole ALSA periods. */
	if (graph->id == 3 &&
	    (done->mem_map_handle != graph->info->mem_map_handle ||
	     (!done->status && done->data_size != buf->size)))
		return false;
	return true;
}

static void a14_mic_read_error(struct q6apm_graph *graph, u32 token, u32 status)
{
	struct data_cmd_rsp_rd_sh_mem_ep_data_buffer_done_v2 done = {
		.status = status ? status : 1,
	};

	if (graph->id == 3 && graph->cb)
		graph->cb(APM_CLIENT_EVENT_DATA_READ_DONE, token, &done, graph->priv);
}

static int graph_callback(const struct gpr_resp_pkt *data, void *priv, int op)
{
	struct data_cmd_rsp_rd_sh_mem_ep_data_buffer_done_v2 *rd_done;
	struct data_cmd_rsp_wr_sh_mem_ep_data_buffer_done_v2 *done;
	struct apm_module_event *event;
	const struct gpr_ibasic_rsp_result_t *result;
	struct q6apm_graph *graph = priv;
	const struct gpr_hdr *hdr = &data->hdr;
	struct device *dev = graph->dev;
	uint32_t client_event;
	phys_addr_t phys;
	u32 token;

	if (!READ_ONCE(graph->ar_graph))
		return 0;
	result = data->payload;

	switch (hdr->opcode) {
	case APM_EVENT_MODULE_TO_CLIENT:
		if (!data->payload || data->payload_size < (int)sizeof(*event))
			return -EINVAL;
		event = data->payload;
		if (event->event_payload_size > data->payload_size - sizeof(*event))
			return -EINVAL;
		switch (event->event_id) {
		case EVENT_ID_SH_MEM_PULL_PUSH_MODE_WATERMARK:
			client_event = APM_CLIENT_EVENT_WATERMARK_EVENT;
			if (graph->cb)
				graph->cb(client_event, hdr->token, data->payload, graph->priv);
			break;
		case EVENT_ID_VI_PER_SPKR_CALIBRATION:
			q6apm_vi_calibration_event(dev, event, data->payload_size);
			break;
		}

		break;
	case DATA_CMD_RSP_WR_SH_MEM_EP_DATA_BUFFER_DONE_V2:
		if (!data->payload || data->payload_size < (int)sizeof(*done))
			return -EINVAL;
		client_event = APM_CLIENT_EVENT_DATA_WRITE_DONE;
		mutex_lock(&graph->lock);
		token = hdr->token & APM_WRITE_TOKEN_MASK;

		done = data->payload;
		if (!graph->rx_data.buf || token >= graph->rx_data.num_periods) {
			mutex_unlock(&graph->lock);
			break;
		}
		phys = graph->rx_data.buf[token].phys;
		if (lower_32_bits(phys) == done->buf_addr_lsw &&
		    upper_32_bits(phys) == done->buf_addr_msw) {
			if (!done->status)
				atomic_set(&graph->rx_data.hw_ptr, token + 1);
			mutex_unlock(&graph->lock);
			graph->result.opcode = hdr->opcode;
			graph->result.status = done->status;
			if (graph->cb)
				graph->cb(client_event, hdr->token, data->payload, graph->priv);
		} else {
			mutex_unlock(&graph->lock);
			dev_err(dev, "WR BUFF Unexpected addr %08x-%08x\n", done->buf_addr_lsw,
				done->buf_addr_msw);
		}

		break;
	case DATA_CMD_RSP_RD_SH_MEM_EP_DATA_BUFFER_V2:
		if (!data->payload || data->payload_size < (int)sizeof(*rd_done)) {
			if (graph->id == 3)
				dev_err_ratelimited(dev, "A14 mic: short read response %d bytes\n",
						    data->payload_size);
			a14_mic_read_error(graph, hdr->token, 1);
			return -EINVAL;
		}
		client_event = APM_CLIENT_EVENT_DATA_READ_DONE;
		mutex_lock(&graph->lock);
		rd_done = data->payload;
		token = hdr->token;
		if (!graph->tx_data.buf || token >= graph->tx_data.num_periods) {
			mutex_unlock(&graph->lock);
			if (graph->id == 3)
				dev_err_ratelimited(dev, "A14 mic: unexpected read token %u\n", token);
			a14_mic_read_error(graph, token, 1);
			break;
		}
		if (q6apm_read_done_valid(graph, rd_done, token)) {
			if (graph->id == 3 && !atomic_read(&graph->tx_data.hw_ptr))
				dev_info_ratelimited(dev, "A14 mic: read completion status=%u bytes=%u token=%u\n",
						     rd_done->status, rd_done->data_size, token);
			if (!rd_done->status)
				atomic_set(&graph->tx_data.hw_ptr, token + 1);
			mutex_unlock(&graph->lock);
			graph->result.opcode = hdr->opcode;
			graph->result.status = rd_done->status;
			if (graph->cb)
				graph->cb(client_event, hdr->token, data->payload, graph->priv);
		} else {
			mutex_unlock(&graph->lock);
			dev_err_ratelimited(dev,
					    "RD BUFF invalid completion token=%u addr=%08x-%08x handle=%u bytes=%u status=%u\n",
					    token, rd_done->buf_addr_msw, rd_done->buf_addr_lsw,
					    rd_done->mem_map_handle, rd_done->data_size, rd_done->status);
			a14_mic_read_error(graph, token, 1);
		}
		break;
	case DATA_CMD_WR_SH_MEM_EP_EOS_RENDERED:
		client_event = APM_CLIENT_EVENT_CMD_EOS_DONE;
		if (graph->cb)
			graph->cb(client_event, hdr->token, data->payload, graph->priv);
		break;
	case GPR_BASIC_RSP_RESULT:
		if (!result || data->payload_size < (int)sizeof(*result))
			return -EINVAL;
		switch (result->opcode) {
		case DATA_CMD_RD_SH_MEM_EP_DATA_BUFFER_V2:
			if (graph->id == 3 && result->status) {
				dev_err_ratelimited(dev, "A14 mic: DSP read rejected, status=%u token=%u\n",
						    result->status, hdr->token);
				a14_mic_read_error(graph, hdr->token, result->status);
			}
			break;
		case APM_CMD_SHARED_MEM_MAP_REGIONS:
		case DATA_CMD_WR_SH_MEM_EP_MEDIA_FORMAT:
		case APM_CMD_REGISTER_MODULE_EVENTS:
		case APM_CMD_SET_CFG:
			graph->result.opcode = result->opcode;
			graph->result.status = result->status;
			if (result->status)
				dev_err(dev, "Error (%d) Processing 0x%08x cmd\n",
					result->status, result->opcode);
			wake_up(&graph->cmd_wait);
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
	return 0;
}

int q6apm_register_watermark_event(struct q6apm_graph *graph, int water_mark_level_bytes,
				   int num_levels)
{
	return audioreach_shmem_register_event(graph, water_mark_level_bytes, num_levels);
}
EXPORT_SYMBOL_GPL(q6apm_register_watermark_event);

int q6apm_push_pull_config(struct q6apm_graph *graph, phys_addr_t bphys,
			   phys_addr_t pphys, uint32_t size)
{
	struct audioreach_graph_info *info = graph->info;

	return audioreach_setup_push_pull(graph, bphys, pphys, info->mem_map_handle,
					  info->pos_buf_mem_map_handle, size);
}
EXPORT_SYMBOL_GPL(q6apm_push_pull_config);

bool q6apm_is_graph_in_push_pull_mode_from_id(struct device *dev, unsigned int graph_id, int dir)
{
	struct audioreach_graph_info *info;
	struct q6apm *apm = dev_get_drvdata(dev->parent);
	struct audioreach_module *module;

	info = idr_find(&apm->graph_info_idr, graph_id);
	if (!info)
		return false;

	if (dir == SNDRV_PCM_STREAM_PLAYBACK)
		module = __q6apm_find_module_by_mid(apm, info, MODULE_ID_SH_MEM_PULL_MODE);
	else
		module = __q6apm_find_module_by_mid(apm, info, MODULE_ID_SH_MEM_PUSH_MODE);

	return !!module;

}
EXPORT_SYMBOL_GPL(q6apm_is_graph_in_push_pull_mode_from_id);

bool q6apm_is_graph_in_push_pull_mode(struct q6apm_graph *graph)
{
	return graph->info->is_push_pull_mode;
}
EXPORT_SYMBOL_GPL(q6apm_is_graph_in_push_pull_mode);

static int q6apm_graph_get_module_iid(struct q6apm_graph *graph, uint32_t mid)
{
	struct audioreach_module *module;

	module = q6apm_find_module_by_mid(graph, mid);
	if (!module)
		return -ENODEV;

	return module->instance_id;
}

struct q6apm_graph *q6apm_graph_open(struct device *dev, q6apm_cb cb,
				     void *priv, int graph_id, int dir)
{
	struct q6apm *apm = dev_get_drvdata(dev->parent);
	struct audioreach_graph *ar_graph;
	struct q6apm_graph *graph;
	int ret, iid = 0;

	ar_graph = q6apm_get_audioreach_graph(apm, graph_id);
	if (IS_ERR(ar_graph)) {
		dev_err(dev, "No graph found with id %d\n", graph_id);
		return ERR_CAST(ar_graph);
	}

	graph = kzalloc_obj(*graph);
	if (!graph) {
		ret = -ENOMEM;
		goto put_ar_graph;
	}

	graph->apm = apm;
	graph->priv = priv;
	graph->cb = cb;
	graph->info = ar_graph->info;
	graph->ar_graph = ar_graph;
	graph->id = ar_graph->id;
	graph->dev = dev;

	if (dir == SNDRV_PCM_STREAM_PLAYBACK) {
		iid = q6apm_graph_get_module_iid(graph, MODULE_ID_SH_MEM_PULL_MODE);
		if (iid < 0)
			iid = q6apm_graph_get_module_iid(graph, MODULE_ID_WR_SHARED_MEM_EP);
		else
			graph->info->is_push_pull_mode = true;

	} else {
		iid = q6apm_graph_get_module_iid(graph, MODULE_ID_SH_MEM_PUSH_MODE);
		if (iid < 0)
			iid = q6apm_graph_get_module_iid(graph, MODULE_ID_RD_SHARED_MEM_EP);
		else
			graph->info->is_push_pull_mode = true;
	}

	if (iid > 0)
		graph->shm_iid = iid;

	mutex_init(&graph->lock);
	init_waitqueue_head(&graph->cmd_wait);

	graph->port = gpr_alloc_port(apm->gdev, dev, graph_callback, graph);
	if (IS_ERR(graph->port)) {
		ret = PTR_ERR(graph->port);
		goto free_graph;
	}

	return graph;

free_graph:
	kfree(graph);
put_ar_graph:
	q6apm_graph_put_ref(ar_graph);
	return ERR_PTR(ret);
}
EXPORT_SYMBOL_GPL(q6apm_graph_open);

static void q6apm_graph_abort_vi_calibration(struct q6apm_graph *graph)
{
	if (q6apm_find_module_by_mid(graph, MODULE_ID_SPEAKER_PROTECTION_VI))
		audioreach_vi_calibration_abort(graph->dev);
}

int q6apm_graph_close(struct q6apm_graph *graph)
{
	struct audioreach_graph *ar_graph = graph->ar_graph;

	/* Reject late stream events and drain callbacks before releasing the graph. */
	mutex_lock(&graph->lock);
	WRITE_ONCE(graph->ar_graph, NULL);
	mutex_unlock(&graph->lock);
	gpr_free_port(graph->port);

	/* No calibration event from this port can race with the abort. */
	q6apm_graph_abort_vi_calibration(graph);
	audioreach_graph_free_buf(graph);
	q6apm_graph_put_ref(ar_graph);
	kfree(graph);

	return 0;
}
EXPORT_SYMBOL_GPL(q6apm_graph_close);

int q6apm_graph_prepare(struct q6apm_graph *graph)
{
	return audioreach_graph_mgmt_cmd(graph->ar_graph, APM_CMD_GRAPH_PREPARE);
}
EXPORT_SYMBOL_GPL(q6apm_graph_prepare);

int q6apm_graph_start(struct q6apm_graph *graph)
{
	struct audioreach_graph *ar_graph = graph->ar_graph;
	int ret;

	guard(mutex)(&q6apm_graph_lock);
	if (ar_graph->start_count == INT_MAX)
		return -EOVERFLOW;
	if (ar_graph->start_count == 0) {
		ret = audioreach_a14_gain_before_start(ar_graph);
		if (ret)
			return ret;
		ret = audioreach_graph_mgmt_cmd(ar_graph, APM_CMD_GRAPH_START);
		if (ret)
			return ret;
	}

	ar_graph->start_count++;

	return 0;
}
EXPORT_SYMBOL_GPL(q6apm_graph_start);

int q6apm_graph_stop(struct q6apm_graph *graph)
{
	struct audioreach_graph *ar_graph = graph->ar_graph;
	int ret;

	guard(mutex)(&q6apm_graph_lock);
	if (ar_graph->start_count == 0)
		return 0;
	if (ar_graph->start_count > 1) {
		ar_graph->start_count--;
		return 0;
	}

	audioreach_a14_gain_before_stop(ar_graph);
	ret = audioreach_graph_mgmt_cmd(ar_graph, APM_CMD_GRAPH_STOP);
	if (!ret) {
		ar_graph->start_count = 0;
		q6apm_graph_abort_vi_calibration(graph);
	}
	return ret;
}
EXPORT_SYMBOL_GPL(q6apm_graph_stop);

int q6apm_graph_flush(struct q6apm_graph *graph)
{
	return audioreach_graph_mgmt_cmd(graph->ar_graph, APM_CMD_GRAPH_FLUSH);
}
EXPORT_SYMBOL_GPL(q6apm_graph_flush);

static int q6apm_audio_probe(struct snd_soc_component *component)
{
	return audioreach_tplg_init(component);
}

static void q6apm_audio_remove(struct snd_soc_component *component)
{
	struct q6apm *apm = dev_get_drvdata(component->dev);
	struct audioreach_graph_info *info;
	int id;

	/*
	 * The card core removes components before freeing the PCMs, so
	 * q6apm-dai's pcm_free() runs after the topology (and graph_info)
	 * is gone and can no longer unmap. Release the DSP mappings here,
	 * otherwise the next pcm_new() fails to map the same buffer again.
	 */
	idr_for_each_entry(&apm->graph_info_idr, info, id) {
		__q6apm_unmap_memory_fixed_region(apm, id, false);
		__q6apm_unmap_memory_fixed_region(apm, id, true);
	}

	/* remove topology */
	snd_soc_tplg_component_remove(component);
}

#define APM_AUDIO_DRV_NAME "q6apm-audio"

static const struct snd_soc_component_driver q6apm_audio_component = {
	.name		= APM_AUDIO_DRV_NAME,
	.probe		= q6apm_audio_probe,
	.remove		= q6apm_audio_remove,
	.remove_order   = SND_SOC_COMP_ORDER_LAST,
};

static ssize_t dsp_state_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct q6apm *apm = dev_get_drvdata(dev);
	return sysfs_emit(buf, "%u\n", apm->state);
}
static DEVICE_ATTR_RO(dsp_state);
static struct attribute *apm_native_attrs[] = {
	&dev_attr_dsp_state.attr, NULL
};
static const struct attribute_group apm_native_group = {
	.attrs = apm_native_attrs,
};

static int apm_probe(gpr_device_t *gdev)
{
	struct device *dev = &gdev->dev;
	struct q6apm *apm;
	int ret;

	apm = devm_kzalloc(dev, sizeof(*apm), GFP_KERNEL);
	if (!apm)
		return -ENOMEM;

	dev_set_drvdata(dev, apm);

	mutex_init(&apm->lock);
	spin_lock_init(&apm->a14_gain_reply_lock);
	apm->dev = dev;
	apm->gdev = gdev;
	init_waitqueue_head(&apm->wait);

	INIT_LIST_HEAD(&apm->widget_list);
	idr_init(&apm->graph_idr);
	idr_init(&apm->graph_info_idr);
	idr_init(&apm->sub_graphs_idr);
	idr_init(&apm->containers_idr);
	idr_init(&apm->control_links_idr);

	idr_init(&apm->modules_idr);

	ret = q6apm_get_apm_state(apm);
	if (!dev->of_node) {
		if (ret <= 0)
			return dev_err_probe(dev, ret < 0 ? ret : -EPROBE_DEFER,
					     "ACPI AudioReach DSP is not ready\n");
		ret = devm_device_add_group(dev, &apm_native_group);
		if (ret)
			return ret;
		dev_info(dev, "ACPI AudioReach DSP readiness confirmed, state=%u\n", apm->state);
	}
	g_apm = apm;

	ret = snd_soc_register_component(dev, &q6apm_audio_component, NULL, 0);
	if (ret < 0) {
		dev_err(dev, "failed to register q6apm: %d\n", ret);
		g_apm = NULL;
		return ret;
	}

	if (!dev->of_node) {
		if (!dmi_match(DMI_SYS_VENDOR, "ASUSTeK COMPUTER INC.") ||
		    !dmi_match(DMI_PRODUCT_NAME, "ASUS Zenbook A14 UX3407RA_UX3407RA"))
			return 0;
		apm->acpi_lpass_dais = platform_device_register_data(dev, "q6apm-lpass-dais",
							      PLATFORM_DEVID_NONE, NULL, 0);
		if (IS_ERR(apm->acpi_lpass_dais)) {
			ret = PTR_ERR(apm->acpi_lpass_dais);
			apm->acpi_lpass_dais = NULL;
			goto err_acpi_children;
		}
		apm->acpi_fe_dai = platform_device_alloc("q6apm-dai", PLATFORM_DEVID_NONE);
		if (apm->acpi_fe_dai) {
			apm->acpi_fe_dai->dev.parent = dev;
			ret = a14_acpi_audio_dma_configure(&apm->acpi_fe_dai->dev);
			if (!ret)
				ret = device_set_driver_override(&apm->acpi_fe_dai->dev, "a14-q6apm-dai");
			if (!ret)
				ret = platform_device_add(apm->acpi_fe_dai);
			if (ret) {
				platform_device_put(apm->acpi_fe_dai);
				apm->acpi_fe_dai = ERR_PTR(ret);
			}
		} else {
			apm->acpi_fe_dai = ERR_PTR(-ENOMEM);
		}

		if (IS_ERR(apm->acpi_fe_dai)) {
			ret = PTR_ERR(apm->acpi_fe_dai);
			apm->acpi_fe_dai = NULL;
			platform_device_unregister(apm->acpi_lpass_dais);
			apm->acpi_lpass_dais = NULL;
			goto err_acpi_children;
		}
		return 0;
	}
	ret = of_platform_populate(dev->of_node, NULL, NULL, dev);
	if (ret) {
		snd_soc_unregister_component(dev);
		g_apm = NULL;
	}

	return ret;

err_acpi_children:
	snd_soc_unregister_component(dev);
	g_apm = NULL;
	return ret;
}

static void apm_remove(gpr_device_t *gdev)
{
	struct q6apm *apm = dev_get_drvdata(&gdev->dev);

	audioreach_a14_gain_shutdown(apm);

	if (apm->acpi_fe_dai)
		platform_device_unregister(apm->acpi_fe_dai);
	if (apm->acpi_lpass_dais)
		platform_device_unregister(apm->acpi_lpass_dais);
	if (gdev->dev.of_node)
		of_platform_depopulate(&gdev->dev);
	snd_soc_unregister_component(&gdev->dev);
	g_apm = NULL;
}

struct audioreach_module *q6apm_find_module_by_mid(struct q6apm_graph *graph, uint32_t mid)
{
	struct audioreach_graph_info *info = graph->info;
	struct q6apm *apm = graph->apm;

	return __q6apm_find_module_by_mid(apm, info, mid);

}

static int apm_callback(const struct gpr_resp_pkt *data, void *priv, int op)
{
	gpr_device_t *gdev = priv;
	struct audioreach_graph_info *info;
	struct q6apm *apm = dev_get_drvdata(&gdev->dev);
	struct apm_cmd_rsp_shared_mem_map_regions *rsp;
	struct device *dev = &gdev->dev;
	struct gpr_ibasic_rsp_result_t *result;
	const struct gpr_hdr *hdr = &data->hdr;
	int graph_id, is_pos_buf;

	if (hdr->token & A14_GAIN_TOKEN)
		return a14_gain_callback(apm, data);
	result = data->payload;

	switch (hdr->opcode) {
	case APM_CMD_RSP_GET_SPF_STATE:
		if (!result || data->payload_size < (int)sizeof(uint32_t))
			return -EINVAL;
		apm->result.opcode = hdr->opcode;
		apm->result.status = 0;
		/* First word of result it state */
		apm->state = result->opcode;
		wake_up(&apm->wait);
		break;
	case GPR_BASIC_RSP_RESULT:
		if (!result || data->payload_size < (int)sizeof(*result))
			return -EINVAL;
		switch (result->opcode) {
		case APM_CMD_SHARED_MEM_MAP_REGIONS:
		case APM_CMD_GRAPH_START:
		case APM_CMD_GRAPH_OPEN:
		case APM_CMD_GRAPH_PREPARE:
		case APM_CMD_GRAPH_CLOSE:
		case APM_CMD_GRAPH_FLUSH:
		case APM_CMD_GRAPH_STOP:
		case APM_CMD_SET_CFG:
			apm->result.opcode = result->opcode;
			apm->result.status = result->status;
			if (result->status)
				dev_err(dev, "Error (%d) Processing 0x%08x cmd\n", result->status,
					result->opcode);
			wake_up(&apm->wait);
			break;
		case APM_CMD_SHARED_MEM_UNMAP_REGIONS:
			apm->result.opcode = result->opcode;
			apm->result.status = result->status;
			if (result->status)
				dev_err(dev, "Error (%d) Processing 0x%08x cmd\n", result->status,
					result->opcode);

			graph_id = hdr->token & APM_MMAP_TOKEN_GID_MASK;
			is_pos_buf = hdr->token & APM_MMAP_TOKEN_MAP_TYPE_POS_BUF;

			info = idr_find(&apm->graph_info_idr, graph_id);
			if (info && !result->status) {
				if (is_pos_buf)
					info->pos_buf_mem_map_handle = 0;
				else
					info->mem_map_handle = 0;
			}

			wake_up(&apm->wait);
			break;
		default:
			break;
		}
		break;
	case APM_CMD_RSP_SHARED_MEM_MAP_REGIONS:
		if (!data->payload || data->payload_size < (int)sizeof(*rsp))
			return -EINVAL;
		apm->result.opcode = hdr->opcode;
		apm->result.status = 0;
		rsp = data->payload;
		graph_id = hdr->token & APM_MMAP_TOKEN_GID_MASK;
		is_pos_buf = hdr->token & APM_MMAP_TOKEN_MAP_TYPE_POS_BUF;

		info = idr_find(&apm->graph_info_idr, graph_id);
		if (info) {
			if (is_pos_buf)
				info->pos_buf_mem_map_handle = rsp->mem_map_handle;
			else
				info->mem_map_handle = rsp->mem_map_handle;
		} else {
			apm->result.status = 1;
			dev_err(dev, "Shared memory map response for unknown graph %d\n",
				graph_id);
		}

		wake_up(&apm->wait);
		break;
	default:
		break;
	}

	return 0;
}

#ifdef CONFIG_OF
static const struct of_device_id apm_device_id[]  = {
	{ .compatible = "qcom,q6apm" },
	{},
};
MODULE_DEVICE_TABLE(of, apm_device_id);
#endif

static const struct apr_device_id apm_native_id[] = {
	{ .name = "q6apm", .domain_id = GPR_DOMAIN_ID_ADSP,
	  .svc_id = GPR_APM_MODULE_IID },
	{}
};
MODULE_ALIAS("apr:q6apm");

static gpr_driver_t apm_driver = {
	.id_table = apm_native_id,
	.probe = apm_probe,
	.remove = apm_remove,
	.gpr_callback = apm_callback,
	.driver = {
		.name = "qcom-apm",
		.of_match_table = of_match_ptr(apm_device_id),
	},
};

module_gpr_driver(apm_driver);
MODULE_DESCRIPTION("Audio Process Manager");
MODULE_LICENSE("GPL");
