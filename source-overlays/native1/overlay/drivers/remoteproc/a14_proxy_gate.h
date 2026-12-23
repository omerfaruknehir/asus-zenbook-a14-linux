// SPDX-License-Identifier: GPL-2.0-only
#ifndef A14_PROXY_GATE_H
#define A14_PROXY_GATE_H
#include "a14_smp2p_state.h"

#define A14_PROXY_READY 2U
#define A14_PROXY_HANDOVER 4U
#define A14_PROXY_FATAL 1U

struct a14_proxy_gate {
	bool ack_valid;
	bool ready_seen;
	bool handover_seen;
	u32 generation;
};

static inline void a14_proxy_invalidate(struct a14_proxy_gate *g)
{
	g->ack_valid = false;
	g->ready_seen = false;
	g->handover_seen = false;
}

static inline void a14_proxy_ack(struct a14_proxy_gate *g,
				  const struct a14_smp2p_snapshot *in, int result)
{
	a14_proxy_invalidate(g);
	g->generation = in->flags & A14_SMP2P_RESTART_DONE;
	g->ack_valid = !result &&
		!(in->value & (A14_PROXY_READY | A14_PROXY_HANDOVER | A14_PROXY_FATAL));
}

static inline void a14_proxy_event(struct a14_proxy_gate *g,
				    const struct a14_smp2p_snapshot *in, u32 rose)
{
	if ((in->flags & A14_SMP2P_RESTART_DONE) != g->generation ||
	    (in->value & A14_PROXY_FATAL)) {
		a14_proxy_invalidate(g);
		return;
	}
	if (!g->ack_valid)
		return;
	if (rose & A14_PROXY_READY)
		g->ready_seen = true;
	if (rose & A14_PROXY_HANDOVER)
		g->handover_seen = true;
}

static inline bool a14_proxy_authorized(const struct a14_proxy_gate *g,
					 const struct a14_smp2p_snapshot *in,
					 const struct a14_smp2p_snapshot *out)
{
	return g->ack_valid && g->ready_seen && g->handover_seen &&
	       in->version == 1 && out->version == 1 &&
	       (in->features & out->features & A14_SMP2P_SSR_ACK) &&
	       (in->flags & A14_SMP2P_RESTART_DONE) == g->generation &&
	       !a14_smp2p_restart_pending(in, out) &&
	       (in->value & (A14_PROXY_READY | A14_PROXY_HANDOVER | A14_PROXY_FATAL)) ==
	       (A14_PROXY_READY | A14_PROXY_HANDOVER);
}
#endif
