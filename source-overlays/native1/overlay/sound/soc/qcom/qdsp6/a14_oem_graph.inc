/* SPDX-License-Identifier: GPL-2.0-only */
#include "oem_payload.h"

#define CAL_GRAPH_ID 105
#define CAL_MAGIC 0x41313443u
#define CAL_MODE 1
#define SG_ID 0x4005
#define RX_CONTAINER 0x4005
#define VI_CONTAINER 0xe0000036
#define CPS_SOURCE_CONTAINER 0xe0000038
#define CPS_DEMUX_CONTAINER 0xe0000039

struct cal_bundle {
	struct audioreach_graph ar;
	u32 magic;
	struct audioreach_graph_info info;
	struct audioreach_sub_graph sg;
	struct audioreach_container containers[4];
	struct audioreach_module modules[12];
	struct audioreach_control_link links[2];
};

static_assert(sizeof(struct audioreach_graph) == 48);
static_assert(offsetof(struct audioreach_graph, info) == 0);
static_assert(offsetof(struct audioreach_graph, id) == 8);
static_assert(offsetof(struct audioreach_graph, graph) == 24);
static_assert(offsetof(struct audioreach_graph, apm) == 40);
static_assert(sizeof(struct audioreach_graph_info) == 56);
static_assert(offsetof(struct audioreach_graph_info, sg_list) == 16);
static_assert(offsetof(struct audioreach_graph_info, src_mod_inst_id) == 36);
static_assert(offsetof(struct audioreach_graph_info, dst_mod_inst_id) == 44);
static_assert(offsetof(struct audioreach_sub_graph, node) == 16);
static_assert(offsetof(struct audioreach_sub_graph, container_list) == 48);
static_assert(offsetof(struct audioreach_sub_graph, num_control_links) == 64);
static_assert(offsetof(struct audioreach_container, node) == 24);
static_assert(offsetof(struct audioreach_container, num_modules) == 40);
static_assert(offsetof(struct audioreach_container, modules_list) == 48);
static_assert(offsetof(struct audioreach_module, node) == 216);
static_assert(offsetof(struct audioreach_module, container) == 232);
static_assert(offsetof(struct snd_kcontrol, private_value) == 120);
static_assert(offsetof(struct snd_ctl_elem_value, value) == 72);


struct module_spec {
	u32 iid, mid, container, in, out, dst;
	bool keep;
};
static const struct module_spec specs[] = {
	{0x6050, 0x0700101a, RX_CONTAINER, 1, 1, 0x6051, false},
	{0x6051, 0x07001015, RX_CONTAINER, 1, 1, 0x6054, false},
	{0x6054, 0x07001014, RX_CONTAINER, 1, 1, 0x6055, false},
	{0x6055, 0x07001010, RX_CONTAINER, 1, 1, 0x411a, true},
	{0x411a, 0x070010e2, RX_CONTAINER, 1, 1, 0x6053, true},
	{0x6053, 0x07001002, RX_CONTAINER, 1, 1, 0x6052, true},
	{0x6052, 0x07001023, RX_CONTAINER, 1, 0, 0, true},
	{0x411b, 0x07001024, VI_CONTAINER, 0, 1, 0x4121, true},
	{0x4121, 0x070010e3, VI_CONTAINER, 1, 0, 0, true},
	{0x411d, 0x07001024, CPS_SOURCE_CONTAINER, 0, 1, 0x411f, true},
	{0x411f, 0x0700101a, CPS_SOURCE_CONTAINER, 1, 1, 0x4122, true},
	{0x4122, 0x07001098, CPS_DEMUX_CONTAINER, 2, 1, 0x4123, true},
	{0x4123, 0x070010e4, CPS_DEMUX_CONTAINER, 1, 0, 0, true},
	{0x6056, 0x0700101a, RX_CONTAINER, 1, 1, 0x6052, false},
	{0x6057, 0x0700101a, VI_CONTAINER, 1, 1, 0x4121, false},
};

static void init_head(struct list_head *h)
{
	h->next = h->prev = h;
}

static void append_node(struct list_head *h, struct list_head *n)
{
	n->next = h;
	n->prev = h->prev;
	h->prev->next = n;
	h->prev = n;
}

static int container_index(u32 id)
{
	switch (id) {
	case RX_CONTAINER: return 0;
	case VI_CONTAINER: return 1;
	case CPS_SOURCE_CONTAINER: return 2;
	case CPS_DEMUX_CONTAINER: return 3;
	default: return -1;
	}
}

static int module_index(const struct audioreach_module *m, u32 cid)
{
	unsigned int i, j;
	for (i = 0; i < ARRAY_SIZE(specs); i++) {
		const struct module_spec *s = &specs[i];
		if (s->iid != m->instance_id)
			continue;
		if (s->mid != m->module_id || s->container != cid ||
		    s->in != m->max_ip_port || s->out != m->max_op_port ||
		    m->num_connections != !!s->dst)
			return -1;
		for (j = 0; j < AR_MAX_MOD_LINKS; j++) {
			u32 dst = j == 0 ? s->dst : 0;
			if (j == 0 && s->iid == 0x6053 && m->dst_mod_inst_id[0] == 0x6056)
                dst = 0x6056;
            if (j == 0 && s->iid == 0x411b && m->dst_mod_inst_id[0] == 0x6057)
                dst = 0x6057;
            if (m->dst_mod_inst_id[j] != dst ||
			    (dst && (m->src_mod_op_port_id[j] != 1 ||
				     m->dst_mod_ip_port_id[j] != 2)))
				return -1;
		}
		return i;
	}
	return -1;
}

static int link_index(const struct audioreach_control_link *l)
{
	unsigned int i;
	int n;
	if (l->peer2_mod_inst_id != 0x411a ||
	    l->peer1_mod_port_id != 0x80000000 ||
	    l->peer2_mod_port_id < 0x80000000 ||
	    l->peer2_mod_port_id > 0x80000001)
		return -1;
	n = l->peer2_mod_port_id - 0x80000000;
	if (l->peer1_mod_inst_id != (n ? 0x4123 : 0x4121) ||
	    l->intent[0] != (n ? 0x08001537 : 0x08001204))
		return -1;
	for (i = 1; i < MAX_INTENTS; i++)
		if (l->intent[i])
			return -1;
	return n;
}

static int a14_r63_clone_endpoint(struct cal_bundle *b, const struct audioreach_graph_info *src)
{
    struct audioreach_sub_graph *sg;
    struct audioreach_container *c, *nc;
    struct audioreach_module *m, *nm;
    const struct audioreach_module *original[ARRAY_SIZE(specs)] = {0};
    struct audioreach_control_link *l, *nl;
    unsigned int seen = 0, cseen = 0, lseen = 0, total = 0, count, j;
    int ix, ci;
    /* Match the authenticated CPS33 input graph before constructing OEM shape. */
    if (src->id != CAL_GRAPH_ID || src->num_sub_graphs != 1 ||
        list_empty(&src->sg_list) || src->is_push_pull_mode ||
        src->mem_map_handle || src->pos_buf_mem_map_handle)
        return -EINVAL;
    if ((src->src_mod_inst_id || src->src_mod_op_port_id ||
         src->dst_mod_inst_id || src->dst_mod_ip_port_id) &&
        (!src->src_mod_inst_id || src->src_mod_op_port_id != 1 ||
         src->dst_mod_inst_id != 0x6050 || src->dst_mod_ip_port_id != 2))
        return -EINVAL;
    sg = list_first_entry(&src->sg_list, struct audioreach_sub_graph, node);
    if (sg->node.next != &src->sg_list || sg->sub_graph_id != SG_ID ||
        sg->num_containers != 4 || sg->num_control_links != 2 || sg->info != src)
        return -EINVAL;
    b->info = *src;
    b->info.src_mod_inst_id = b->info.src_mod_op_port_id = 0;
    b->info.dst_mod_inst_id = b->info.dst_mod_ip_port_id = 0;
    init_head(&b->info.sg_list);
    b->sg = *sg;
    b->sg.direction = 2;
    b->sg.info = &b->info;
    init_head(&b->sg.container_list);
    init_head(&b->sg.control_link_list);
    append_node(&b->info.sg_list, &b->sg.node);
    list_for_each_entry(c, &sg->container_list, node) {
        ci = container_index(c->container_id);
        if (ci < 0 || cseen & (1u << ci) || c->sub_graph != sg)
            return -EINVAL;
        cseen |= 1u << ci;
        nc = &b->containers[ci];
        *nc = *c;
        nc->sub_graph = &b->sg;
        nc->num_modules = 0;
        nc->graph_pos = ci ? 0xffffffff : 4;
        nc->stack_size = ci < 2 ? 4096 : 2048;
        init_head(&nc->modules_list);
        count = 0;
        list_for_each_entry(m, &c->modules_list, node) {
            if (++count > c->num_modules || ++total > ARRAY_SIZE(specs) || m->container != c)
                return -EINVAL;
            ix = module_index(m, c->container_id);
            if (ix < 0 || seen & (1u << ix))
                return -EINVAL;
            seen |= 1u << ix;
            original[ix] = m;
        }
        if (count != c->num_modules)
            return -EINVAL;
    }
    list_for_each_entry(l, &sg->control_link_list, node) {
        ix = link_index(l);
        if (ix < 0 || lseen & (1u << ix) || l->sub_graph != sg)
            return -EINVAL;
        lseen |= 1u << ix;
        nl = &b->links[ix];
        *nl = *l;
        nl->sub_graph = &b->sg;
        append_node(&b->sg.control_link_list, &nl->node);
    }
    if (cseen != 15 || lseen != 3)
        return -EINVAL;
    if (seen == (1u << 13) - 1) {
        if (original[5]->dst_mod_inst_id[0] != 0x6052 ||
            original[7]->dst_mod_inst_id[0] != 0x4121)
            return -EINVAL;
    } else if (seen == (1u << ARRAY_SIZE(specs)) - 1) {
        if (original[5]->dst_mod_inst_id[0] != 0x6056 ||
            original[7]->dst_mod_inst_id[0] != 0x6057)
            return -EINVAL;
    } else {
        return -EINVAL;
    }
    for (j = 0; j < 4; j++)
        append_node(&b->sg.container_list, &b->containers[j].node);
    /* Original instances are retained for all existing SP/VI/CPS settings.
     * Reuse three disconnected playback-only instance IDs for OEM modules.
     * The prior calibration output gain was unity; no gain boost is added.
     */
    {
        static const struct {
            u8 old, container, ip, op;
            u32 mid, dst;
        } plan[] = {
            {3,0,10,1,0x07001010,0x411a}, /* SAL */
            {1,0,1,7,0x07001011,0x6050}, /* splitter */
            {0,0,1,1,0x0700101a,0x6052}, /* RX logger */
            {6,0,1,0,0x07001023,0},      /* RX sink */
            {4,0,1,1,0x070010e2,0x6051}, /* SP RX */
            {7,1,0,1,0x07001024,0x6054}, /* VI source */
            {2,1,1,1,0x0700101a,0x4121}, /* VI logger */
            {8,1,1,0,0x070010e3,0},      /* VI */
            {9,2,0,1,0x07001024,0x411f}, /* CPS source */
            {10,2,1,1,0x0700101a,0x4122},
            {11,3,2,1,0x07001098,0x4123},
            {12,3,1,0,0x070010e4,0}
        };
        static_assert(ARRAY_SIZE(plan) == ARRAY_SIZE(b->modules));
        for (j = 0; j < ARRAY_SIZE(plan); j++) {
            const typeof(plan[0]) *p = &plan[j];
            nm = &b->modules[j];
            *nm = *original[p->old];
            if (nm->module_id != p->mid) {
                /* New modules must not reuse private data from MFC or EQ. */
                nm->data = NULL;
                nm->widget = NULL;
            }
            nm->module_id = p->mid;
            nm->max_ip_port = p->ip;
            nm->max_op_port = p->op;
            nm->num_connections = !!p->dst;
            memset(nm->src_mod_op_port_id, 0, sizeof(nm->src_mod_op_port_id));
            memset(nm->dst_mod_inst_id, 0, sizeof(nm->dst_mod_inst_id));
            memset(nm->dst_mod_ip_port_id, 0, sizeof(nm->dst_mod_ip_port_id));
            if (p->dst) {
                nm->src_mod_op_port_id[0] = 1;
                nm->dst_mod_inst_id[0] = p->dst;
                nm->dst_mod_ip_port_id[0] = 2;
            }
            nc = &b->containers[p->container];
            nm->container = nc;
            append_node(&nc->modules_list, &nm->node);
            nc->num_modules++;
        }
    }
    return 0;
}

static struct audioreach_graph *a14_oem_graph_storage(u32 id)
{
	struct cal_bundle *b;

	if (id != CAL_GRAPH_ID)
		return kzalloc_obj(struct audioreach_graph);
	b = kzalloc_obj(struct cal_bundle);
	if (!b)
		return NULL;
	b->magic = CAL_MAGIC;
	return &b->ar;
}

static void *a14_oem_graph_packet(struct q6apm *apm,
				 const struct audioreach_graph_info *info,
				 struct audioreach_graph *ar)
{
	struct cal_bundle *b;
	struct gpr_pkt *pkt;
	int ret;

	if (ar->id != CAL_GRAPH_ID ||
	    audioreach_get_sp_operation_mode() != CAL_MODE)
		return audioreach_alloc_graph_pkt(apm, info);
	b = container_of(ar, struct cal_bundle, ar);
	if (b->magic != CAL_MAGIC || ar->info != info || ar->apm != apm)
		return ERR_PTR(-EINVAL);
	ret = a14_r63_clone_endpoint(b, info);
	if (ret)
		return ERR_PTR(ret);
	pkt = audioreach_alloc_apm_cmd_pkt(sizeof(oem_graph_payload),
					  APM_CMD_GRAPH_OPEN, 0);
	if (IS_ERR_OR_NULL(pkt))
		return pkt ? pkt : ERR_PTR(-ENOMEM);
	memcpy((char *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE,
	       oem_graph_payload, sizeof(oem_graph_payload));
	ar->info = &b->info;
	return pkt;
}

static int a14_oem_media_format(struct q6apm_graph *graph,
			       const struct audioreach_module *module,
			       const struct audioreach_module_config *cfg)
{
	const unsigned char *data;
	size_t len;
	struct gpr_pkt *pkt;
	int ret;

	if (graph->id != CAL_GRAPH_ID ||
	    audioreach_get_sp_operation_mode() != CAL_MODE)
		return audioreach_set_media_format(graph, module, cfg);
#define CFG(i, m) case 0x##i: if (module->module_id != m) return -EINVAL; \
		  data = oem_cfg_##i; len = sizeof(oem_cfg_##i); break
	switch (module->instance_id) {
	CFG(6055, 0x07001010);
	CFG(6051, 0x07001011);
	CFG(6050, 0x0700101a);
	CFG(6054, 0x0700101a);
	CFG(411f, 0x0700101a);
	default:
		return audioreach_set_media_format(graph, module, cfg);
	}
#undef CFG
	if (!graph->apm)
		return -EINVAL;
	pkt = audioreach_alloc_apm_cmd_pkt(len, APM_CMD_SET_CFG, 0);
	if (IS_ERR_OR_NULL(pkt))
		return pkt ? PTR_ERR(pkt) : -ENOMEM;
	memcpy((char *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE, data, len);
	ret = q6apm_send_cmd_sync(graph->apm, pkt, 0);
	kfree(pkt);
	return ret;
}
