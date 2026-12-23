/* SPDX-License-Identifier: GPL-2.0-only */
#define A14_GAIN_TOKEN BIT(31)
#define A14_GAIN_PARAM 0x08001021
#define A14_GAIN_UNITY 0x08000000U
#define A14_GAIN_LIMIT 0x0ff64c17U

/* APM GET returns status followed by one or more parameter records. */
static int a14_gain_decode(const void *payload, int len, u32 *gain)
{
	const u8 *p = payload;
	u32 count, size, i, mask = 0, val = 0;

	if (!p || len < 36 || get_unaligned_le32(p) ||
	    get_unaligned_le32(p + 4) != A14_SPEAKER_EQ_IID ||
	    get_unaligned_le32(p + 8) != A14_GAIN_PARAM ||
	    get_unaligned_le32(p + 16))
		return -EPROTO;
	size = get_unaligned_le32(p + 12);
	count = get_unaligned_le32(p + 20);
	if (count < 1 || count > 2 || size != 4 + 12 * count ||
	    len < 20 + size)
		return -EPROTO;
	for (i = 0; i < count; i++) {
		u32 bits = get_unaligned_le32(p + 24 + 12 * i);
		u32 q27 = get_unaligned_le32(p + 32 + 12 * i);

		if (!bits || (bits & ~6U) || (bits & mask) ||
		    get_unaligned_le32(p + 28 + 12 * i) ||
		    (i && val != q27))
			return -EPROTO;
		mask |= bits;
		val = q27;
	}
	if (mask != 6 || val < A14_GAIN_UNITY || val > A14_GAIN_LIMIT)
		return -ERANGE;
	*gain = val;
	return 0;
}

static int a14_gain_callback(struct q6apm *apm, const struct gpr_resp_pkt *data)
{
	const struct gpr_hdr *h = &data->hdr;
	const u8 *p = data->payload;
	unsigned long flags;
	u32 val = 0;
	int err;

	spin_lock_irqsave(&apm->a14_gain_reply_lock, flags);
	if (h->token != apm->a14_gain_pending ||
	    h->token == apm->a14_gain_done)
		goto out;
	if (h->opcode == GPR_BASIC_RSP_RESULT) {
		if (!p || data->payload_size < 8 ||
		    get_unaligned_le32(p) != apm->a14_gain_opcode)
			goto out;
		err = get_unaligned_le32(p + 4) ? -EIO : 0;
		if (!err && apm->a14_gain_opcode == APM_CMD_GET_CFG)
			goto out;
	} else if (h->opcode == APM_CMD_RSP_GET_CFG &&
		   apm->a14_gain_opcode == APM_CMD_GET_CFG) {
		err = a14_gain_decode(p, data->payload_size, &val);
	} else {
		goto out;
	}
	apm->a14_gain_reply = val;
	apm->a14_gain_error = err;
	WRITE_ONCE(apm->a14_gain_done, h->token);
	wake_up(&apm->wait);
out:
	spin_unlock_irqrestore(&apm->a14_gain_reply_lock, flags);
	return 0;
}

int q6apm_a14_pregain_cmd(struct q6apm *apm, bool set, u32 *gain)
{
	struct gpr_pkt *pkt __free(kfree) = NULL;
	u32 op = set ? APM_CMD_SET_CFG : APM_CMD_GET_CFG;
	unsigned int bytes = set ? 16 : 28;
	unsigned long flags;
	u32 token;
	u8 *p;
	int ret;

	if (set && (*gain < A14_GAIN_UNITY || *gain > A14_GAIN_LIMIT))
		return -ERANGE;
	guard(mutex)(&apm->lock);
	token = A14_GAIN_TOKEN | (++apm->a14_gain_seq & ~A14_GAIN_TOKEN);
	pkt = audioreach_alloc_apm_cmd_pkt(16 + ALIGN(bytes, 8), op, token);
	if (IS_ERR(pkt)) {
		ret = PTR_ERR(pkt);
		pkt = NULL;
		return ret;
	}
	p = (u8 *)pkt + GPR_HDR_SIZE + APM_CMD_HDR_SIZE;
	put_unaligned_le32(A14_SPEAKER_EQ_IID, p);
	put_unaligned_le32(A14_GAIN_PARAM, p + 4);
	put_unaligned_le32(bytes, p + 8);
	if (set) {
		put_unaligned_le32(1, p + 16);
		put_unaligned_le32(6, p + 20);
		put_unaligned_le32(*gain, p + 28);
	}
	pkt->hdr.dest_domain = audioreach_gpr_dest_domain(apm->gdev);
	spin_lock_irqsave(&apm->a14_gain_reply_lock, flags);
	apm->a14_gain_opcode = op;
	WRITE_ONCE(apm->a14_gain_done, 0);
	apm->a14_gain_pending = token;
	spin_unlock_irqrestore(&apm->a14_gain_reply_lock, flags);

	ret = gpr_send_pkt(apm->gdev, pkt);
	if (ret >= 0) {
		ret = wait_event_timeout(apm->wait,
			READ_ONCE(apm->a14_gain_done) == token,
			msecs_to_jiffies(1500)) ? 0 : -ETIMEDOUT;
	}
	spin_lock_irqsave(&apm->a14_gain_reply_lock, flags);
	if (!ret) {
		ret = apm->a14_gain_error;
		if (!ret && !set)
			*gain = apm->a14_gain_reply;
	}
	apm->a14_gain_pending = 0;
	spin_unlock_irqrestore(&apm->a14_gain_reply_lock, flags);
	return ret;
}

int q6apm_a14_gain_set(long q4)
{
	guard(mutex)(&q6apm_graph_lock);
	return audioreach_a14_gain_set(q4);
}

void q6apm_a14_gain_status(long *values)
{
	guard(mutex)(&q6apm_graph_lock);
	audioreach_a14_gain_status(values);
}
