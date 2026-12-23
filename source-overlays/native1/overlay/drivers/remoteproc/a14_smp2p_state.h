// SPDX-License-Identifier: GPL-2.0-only
#ifndef A14_SMP2P_STATE_H
#define A14_SMP2P_STATE_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/compiler.h>
#include <asm/barrier.h>
#include <linux/string.h>
#else
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#endif

#define A14_SMP2P_MAGIC 0x504d5324U
#define A14_SMP2P_MAX 16U
#define A14_SMP2P_SSR_ACK 1U
#define A14_SMP2P_RESTART_DONE 1U
#define A14_SMP2P_RESTART_ACK 2U

struct a14_smp2p_header {
	u32 magic;
	u8 version;
	u8 features[3];
	u16 local_pid;
	u16 remote_pid;
	u16 total_entries;
	u16 valid_entries;
	u32 flags;
} __attribute__((packed));

struct a14_smp2p_entry {
	u8 name[16];
	u32 value;
} __attribute__((packed));

struct a14_smp2p_item {
	struct a14_smp2p_header header;
	struct a14_smp2p_entry entry[A14_SMP2P_MAX];
} __attribute__((packed));

struct a14_smp2p_snapshot {
	u32 features;
	u32 flags;
	u32 value;
	u8 version;
	u16 count;
	int index;
};

static inline bool a14_smp2p_header_valid(const struct a14_smp2p_header *h,
					 u16 local, u16 remote)
{
	return h->magic == A14_SMP2P_MAGIC &&
	       (h->version == 1 || h->version == 2) &&
	       h->local_pid == local && h->remote_pid == remote &&
	       h->total_entries == A14_SMP2P_MAX &&
	       h->valid_entries <= A14_SMP2P_MAX;
}

static inline bool a14_smp2p_decode(const struct a14_smp2p_item *item,
				    u16 local, u16 remote, const char *name,
				    size_t len, struct a14_smp2p_snapshot *out)
{
	const struct a14_smp2p_header *h = &item->header;
	unsigned int i;
	int found = -1;

	if (len >= sizeof(item->entry[0].name) ||
	    !a14_smp2p_header_valid(h, local, remote))
		return false;
	for (i = 0; i < h->valid_entries; i++) {
		if (memcmp(item->entry[i].name, name, len + 1))
			continue;
		if (found >= 0)
			return false;
		found = i;
	}
	if (found < 0)
		return false;
	out->index = found;
	out->version = h->version;
	out->count = h->valid_entries;
	out->features = (u32)h->features[0] |
			((u32)h->features[1] << 8) |
			((u32)h->features[2] << 16);
	out->flags = h->flags;
	out->value = item->entry[found].value;
	return true;
}

static inline bool a14_smp2p_equal(const struct a14_smp2p_snapshot *a,
				   const struct a14_smp2p_snapshot *b)
{
	return a->index == b->index && a->version == b->version &&
	       a->count == b->count && a->features == b->features &&
	       a->flags == b->flags && a->value == b->value;
}

static inline bool a14_smp2p_restart_pending(const struct a14_smp2p_snapshot *in,
					      const struct a14_smp2p_snapshot *out)
{
	return in->version == out->version &&
	       (in->features & out->features & A14_SMP2P_SSR_ACK) &&
	       !!(in->flags & A14_SMP2P_RESTART_DONE) !=
	       !!(out->flags & A14_SMP2P_RESTART_ACK);
}

static inline u32 a14_smp2p_ack_flags(u32 in_flags, u32 out_flags)
{
	return (out_flags & ~A14_SMP2P_RESTART_ACK) |
	       ((in_flags & A14_SMP2P_RESTART_DONE) ?
		 A14_SMP2P_RESTART_ACK : 0);
}

#ifdef __KERNEL__
static inline bool a14_smp2p_read(const struct a14_smp2p_item *item,
				  u16 local, u16 remote, const char *name,
				  size_t len, struct a14_smp2p_snapshot *out)
{
	struct a14_smp2p_item image;
	struct a14_smp2p_snapshot a, b;
	unsigned int attempt;

	if (!item)
		return false;
	for (attempt = 0; attempt < 3; attempt++) {
		memcpy(&image, item, sizeof(image));
		rmb();
		if (!a14_smp2p_decode(&image, local, remote, name, len, &a))
			continue;
		memcpy(&image, item, sizeof(image));
		rmb();
		if (!a14_smp2p_decode(&image, local, remote, name, len, &b) ||
		    !a14_smp2p_equal(&a, &b))
			continue;
		*out = b;
		return true;
	}
	return false;
}
#endif

#endif
