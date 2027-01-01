// SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause
/* Copyright(c) 2018-2019  Realtek Corporation
 */
/* ANX: from Linux 7.3.8's usb.c. What is Realtek's: which register is reached how, which queue has which endpoint, how frames are put
 * together and taken apart, the settings of the USB side, the move to USB 3. What is ours, and marked: everything that moves bytes.
 * Linux hands each buffer to its USB stack as an URB and hears of its end in an interrupt; here there is a fixed number of places for
 * each endpoint (../rtw88_usb_os.h), looked at from the interrupt thread, under the card lock like all the rest. That allows what the
 * original does not do:
 *  - an endpoint that stopped after an error is cleared and goes on; there, one stall ends receiving until the driver is loaded again;
 *  - a device that does not answer is asked three times, then nobody asks it again until the next start; there, each of thousands of
 *    register reads waits a second for itself;
 *  - when the card is switched off, nothing is under way to it any more.
 */

#include <linux/module.h>
#include <linux/usb.h>
#include "main.h"
#include "debug.h"
#include "mac.h"
#include "reg.h"
#include "tx.h"
#include "rx.h"
#include "fw.h"
#include "ps.h"
#include "usb.h"
#include "../rtw88_card.h"

static const bool rtw_switch_usb_mode = true;

static void rtw_usb_fill_tx_checksum(struct rtw_usb *rtwusb,
				     u8 *buf, int agg_num)
{
	struct rtw_tx_desc *tx_desc = (struct rtw_tx_desc *)buf;
	struct rtw_dev *rtwdev = rtwusb->rtwdev;
	struct rtw_tx_pkt_info pkt_info;

	le32p_replace_bits(&tx_desc->w7, agg_num, RTW_TX_DESC_W7_DMA_TXAGG_NUM);
	pkt_info.pkt_offset = le32_get_bits(tx_desc->w1, RTW_TX_DESC_W1_PKT_OFFSET);
	rtw_tx_fill_txdesc_checksum(rtwdev, &pkt_info, buf);
}

/* ---- ANX: control requests ---- */

/* Each try waits half a second at most, and after three that failed in a row nothing waits any more: whoever polls a register gets
 * through its count at once, so that no loop of the driver can hold up a stop or an unload */
static int rtw_usb_ctrl(struct rtw_usb *rtwusb, bool in, u32 addr, void *data, u16 len)
{
	int ret;

	while (!rtwusb->dead) {
		ret = rtw_os_usb_control(rtwusb->os, in, (u16)addr, data, len, RTW_USB_CTRL_MS);
		if (ret == len) {
			rtwusb->failed = 0;
			return 0;
		}
		if (ret == -ENODEV) {
			rtwusb->dead = true;
		} else if (++rtwusb->failed >= RTW_USB_TRIES) {
			rtwusb->dead = true;
			rtw_err(rtwusb->rtwdev, "the device does not answer any more (%s 0x%x: %d)\n",
				in ? "read" : "write", addr, ret);
		}
	}

	return -ENODEV;
}

static void rtw_usb_reg_sec(struct rtw_dev *rtwdev, u32 addr, __le32 *data)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	bool reg_on_section = false;
	u16 t_reg = 0x4e0;
	u8 t_len = 1;

	/* There are three sections:
	 * 1. on (0x00~0xFF; 0x1000~0x10FF): this section is always powered on
	 * 2. off (< 0xFE00, excluding "on" section): this section could be
	 *    powered off
	 * 3. local (>= 0xFE00): usb specific registers section
	 */
	if (addr <= 0xff || (addr >= 0x1000 && addr <= 0x10ff))
		reg_on_section = true;

	if (!reg_on_section)
		return;

	rtw_usb_ctrl(rtwusb, false, t_reg, data, t_len);	/* ANX */
}

static u32 rtw_usb_read(struct rtw_dev *rtwdev, u32 addr, u16 len)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	__le32 data = 0;

	/* ANX: all ones when there is no answer, as from a PCI card that is gone: the rest of the driver knows that */
	if (rtw_usb_ctrl(rtwusb, true, addr, &data, len))
		return ~0u;

	if (rtwdev->chip->id == RTW_CHIP_TYPE_8822C ||
	    rtwdev->chip->id == RTW_CHIP_TYPE_8822B ||
	    rtwdev->chip->id == RTW_CHIP_TYPE_8821C)
		rtw_usb_reg_sec(rtwdev, addr, &data);

	return le32_to_cpu(data);
}

static u8 rtw_usb_read8(struct rtw_dev *rtwdev, u32 addr)
{
	return (u8)rtw_usb_read(rtwdev, addr, 1);
}

static u16 rtw_usb_read16(struct rtw_dev *rtwdev, u32 addr)
{
	return (u16)rtw_usb_read(rtwdev, addr, 2);
}

static u32 rtw_usb_read32(struct rtw_dev *rtwdev, u32 addr)
{
	return (u32)rtw_usb_read(rtwdev, addr, 4);
}

static void rtw_usb_write(struct rtw_dev *rtwdev, u32 addr, u32 val, int len)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	__le32 data = cpu_to_le32(val);

	if (rtw_usb_ctrl(rtwusb, false, addr, &data, len))	/* ANX */
		return;

	if (rtwdev->chip->id == RTW_CHIP_TYPE_8822C ||
	    rtwdev->chip->id == RTW_CHIP_TYPE_8822B ||
	    rtwdev->chip->id == RTW_CHIP_TYPE_8821C)
		rtw_usb_reg_sec(rtwdev, addr, &data);
}

static void rtw_usb_write8(struct rtw_dev *rtwdev, u32 addr, u8 val)
{
	rtw_usb_write(rtwdev, addr, val, 1);
}

static void rtw_usb_write16(struct rtw_dev *rtwdev, u32 addr, u16 val)
{
	rtw_usb_write(rtwdev, addr, val, 2);
}

static void rtw_usb_write32(struct rtw_dev *rtwdev, u32 addr, u32 val)
{
	rtw_usb_write(rtwdev, addr, val, 4);
}

static int dma_mapping_to_ep(enum rtw_dma_mapping dma_mapping)
{
	switch (dma_mapping) {
	case RTW_DMA_MAPPING_HIGH:
		return 0;
	case RTW_DMA_MAPPING_NORMAL:
		return 1;
	case RTW_DMA_MAPPING_LOW:
		return 2;
	case RTW_DMA_MAPPING_EXTRA:
		return 3;
	default:
		return -EINVAL;
	}
}

static int rtw_usb_parse(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	const struct rtw_chip_info *chip = rtwdev->chip;
	const struct rtw_rqpn *rqpn;
	int num_out_pipes;

	/* ANX: the system has looked through the descriptors */
	if (rtw_os_usb_info(rtwusb->os, &rtwusb->info) || rtwusb->info.ins != 1) {
		rtw_err(rtwdev, "invalid number of IN endpoints %d\n", rtwusb->info.ins);
		return -EINVAL;
	}
	num_out_pipes = rtwusb->info.outs;

	rtwdev->hci.bulkout_num = num_out_pipes;

	if (num_out_pipes < 1 || num_out_pipes > 4) {
		rtw_err(rtwdev, "invalid number of endpoints %d\n", num_out_pipes);
		return -EINVAL;
	}

	rqpn = &chip->rqpn_table[num_out_pipes];

	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID0] = dma_mapping_to_ep(rqpn->dma_map_be);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID1] = dma_mapping_to_ep(rqpn->dma_map_bk);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID2] = dma_mapping_to_ep(rqpn->dma_map_bk);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID3] = dma_mapping_to_ep(rqpn->dma_map_be);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID4] = dma_mapping_to_ep(rqpn->dma_map_vi);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID5] = dma_mapping_to_ep(rqpn->dma_map_vi);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID6] = dma_mapping_to_ep(rqpn->dma_map_vo);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID7] = dma_mapping_to_ep(rqpn->dma_map_vo);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID8] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID9] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID10] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID11] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID12] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID13] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID14] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_TID15] = -EINVAL;
	rtwusb->qsel_to_ep[TX_DESC_QSEL_BEACON] = dma_mapping_to_ep(rqpn->dma_map_hi);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_HIGH] = dma_mapping_to_ep(rqpn->dma_map_hi);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_MGMT] = dma_mapping_to_ep(rqpn->dma_map_mg);
	rtwusb->qsel_to_ep[TX_DESC_QSEL_H2C] = dma_mapping_to_ep(rqpn->dma_map_hi);

	return 0;
}

static int qsel_to_ep(struct rtw_usb *rtwusb, unsigned int qsel)
{
	int ep;

	if (qsel >= ARRAY_SIZE(rtwusb->qsel_to_ep))
		return -EINVAL;

	ep = rtwusb->qsel_to_ep[qsel];
	return ep < rtwusb->info.outs ? ep : -EINVAL;	/* ANX: only one that is there */
}

/* ---- ANX: transfers ---- */

static void rtw_usb_trouble_in(struct rtw_usb *rtwusb, int pipe, int ret)
{
	struct rtw_usb_trouble *t = &rtwusb->trouble[pipe];

	if (pipe == RTW_USB_IN)
		rtwusb->count.rx_errors++;
	else
		rtwusb->count.tx_errors++;
	if (ret == -ENODEV)
		rtwusb->dead = true;
	if (!t->bad && rtw88_may_say())
		rtw_warn(rtwusb->rtwdev, "endpoint %d stopped (%d)\n", pipe, ret);
	if (!t->bad || (!t->broken && jiffies - t->last > RTW_USB_AGAIN_MS))
		t->since = jiffies;
	t->last = jiffies;
	t->bad = t->broken = true;
	if (!rtwusb->dead)
		ieee80211_queue_delayed_work(rtwusb->rtwdev->hw, &rtwusb->mend, t->delay);
	t->delay = t->delay ? min(t->delay * 5, 1000u) : 20;
}

static void rtw_usb_good(struct rtw_usb *rtwusb, int pipe)
{
	rtwusb->trouble[pipe].bad = false;
	rtwusb->trouble[pipe].delay = 0;
}

/* a pipe that was aborted may take a transfer and never end it: it is cleared before the next one */
static int rtw_usb_submit(struct rtw_usb *rtwusb, int pipe, int slot, u32 len)
{
	int ret;

	if (rtwusb->dead)
		return -ENODEV;
	if (rtwusb->used & BIT(pipe)) {
		ret = rtw_os_usb_clear(rtwusb->os, pipe);
		if (ret)
			return ret;
		rtwusb->used &= ~BIT(pipe);
	}
	return rtw_os_usb_submit(rtwusb->os, pipe, slot, len);
}

static void rtw_usb_frame_done(struct rtw_dev *rtwdev, struct sk_buff *skb, bool sent)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(skb);
	struct rtw_usb_tx_data *tx_data = rtw_usb_get_tx_data(skb);

	skb_pull(skb, rtwdev->chip->tx_pkt_desc_sz);

	/* enqueue to wait for tx report */
	if (sent && info->flags & IEEE80211_TX_CTL_REQ_TX_STATUS) {
		rtw_tx_report_enqueue(rtwdev, skb, tx_data->sn);
		return;
	}

	/* always ACK for others, then they won't be marked as drop */
	ieee80211_tx_info_clear_status(info);
	if (!sent)
		info->flags &= ~IEEE80211_TX_STAT_ACK;
	else if (info->flags & IEEE80211_TX_CTL_NO_ACK)
		info->flags |= IEEE80211_TX_STAT_NOACK_TRANSMITTED;
	else
		info->flags |= IEEE80211_TX_STAT_ACK;

	ieee80211_tx_status_irqsafe(rtwdev->hw, skb);
}

/* what has reached the card; how many frames */
static u32 rtw_usb_tx_reclaim(struct rtw_usb *rtwusb)
{
	u32 len, n = 0;

	for (int ep = 0; ep < rtwusb->info.outs; ep++)
		for (int i = 0; i < RTW_USB_SLOTS_OUT; i++) {
			struct rtw_usb_tx_slot *slot = &rtwusb->tx_slot[ep][i];
			struct sk_buff *skb;
			int ret;

			if (!slot->busy)
				continue;
			ret = rtw_os_usb_done(rtwusb->os, 1 + ep, i, &len);
			if (ret == -EINPROGRESS)
				continue;
			slot->busy = false;
			if (!ret)
				rtw_usb_good(rtwusb, 1 + ep);
			else if (ret != -ECANCELED && !rtwusb->trouble[1 + ep].broken)
				rtw_usb_trouble_in(rtwusb, 1 + ep, ret);
			while ((skb = skb_dequeue(&slot->frames))) {
				rtw_usb_frame_done(rtwusb->rtwdev, skb, !ret);
				n++;
			}
		}

	return n;
}

/* the last place is kept for commands and pages, which wait for one */
static int rtw_usb_free_slot(struct rtw_usb *rtwusb, int ep, bool command)
{
	for (int i = 0; i < RTW_USB_SLOTS_OUT - !command; i++) {
		int slot = command ? RTW_USB_SLOTS_OUT - 1 - i : i;

		if (!rtwusb->tx_slot[ep][slot].busy)
			return slot;
	}
	return -1;
}

static int rtw_usb_send(struct rtw_usb *rtwusb, int ep, int i, u32 len)
{
	struct rtw_usb_tx_slot *slot = &rtwusb->tx_slot[ep][i];
	int ret = rtw_usb_submit(rtwusb, 1 + ep, i, len);

	if (ret) {
		if (!rtwusb->trouble[1 + ep].broken)
			rtw_usb_trouble_in(rtwusb, 1 + ep, ret);
		return ret;
	}
	slot->busy = true;
	slot->since = jiffies;
	return 0;
}

static bool rtw_usb_tx_agg_skb(struct rtw_usb *rtwusb, int ep)
{
	struct rtw_dev *rtwdev = rtwusb->rtwdev;
	struct sk_buff_head *list = &rtwusb->tx_queue[ep];
	int i = rtw_usb_free_slot(rtwusb, ep, false), agg_num = 0;
	struct sk_buff *skb = skb_peek(list);
	u32 len = 0;
	u8 *buf;

	if (!skb || i < 0 || !rtwusb->tx_on || rtwusb->trouble[1 + ep].broken || rtwusb->dead)
		return false;

	buf = rtw_os_usb_buffer(rtwusb->os, 1 + ep, i);
	while (skb && len + skb->len <= RTW_USB_MAX_XMITBUF_SZ &&
	       agg_num < max_t(int, rtwdev->chip->usb_tx_agg_desc_num, 1)) {
		u32 next = ALIGN(skb->len, 8) - skb->len;

		__skb_unlink(skb, list);
		memcpy(buf + len, skb->data, skb->len);
		len += skb->len;
		skb_queue_tail(&rtwusb->tx_slot[ep][i].frames, skb);
		agg_num++;
		skb = skb_peek(list);
		if (!skb || len + next + skb->len > RTW_USB_MAX_XMITBUF_SZ ||
		    agg_num >= rtwdev->chip->usb_tx_agg_desc_num)
			break;
		memset(buf + len, 0, next);
		len += next;
	}

	if (agg_num > 1)
		rtw_usb_fill_tx_checksum(rtwusb, buf, agg_num);

	if (rtw_usb_send(rtwusb, ep, i, len))
		while ((skb = skb_dequeue(&rtwusb->tx_slot[ep][i].frames)))
			rtw_usb_frame_done(rtwdev, skb, false);

	return true;
}

static void rtw_usb_tx_handler(struct rtw_usb *rtwusb)
{
	for (int ep = rtwusb->info.outs - 1; ep >= 0; ep--) {
		while (rtw_usb_tx_agg_skb(rtwusb, ep))
			;
		if (skb_queue_len(&rtwusb->tx_queue[ep]) > RTW_USB_QUEUE_WAKE)
			continue;
		for (int ac = 0; rtwusb->stopped[ep] && ac < IEEE80211_NUM_ACS; ac++)
			if (rtwusb->stopped[ep] & BIT(ac))
				ieee80211_wake_queue(rtwusb->rtwdev->hw, ac);
		rtwusb->stopped[ep] = 0;
	}
}

static u32 rtw_usb_purge(struct rtw_usb *rtwusb)
{
	struct sk_buff *skb;
	u32 n = 0;

	for (int ep = 0; ep < RTW_USB_EP_MAX; ep++)
		while ((skb = skb_dequeue(&rtwusb->tx_queue[ep]))) {
			ieee80211_free_txskb(rtwusb->rtwdev->hw, skb);
			n++;
		}
	return n;
}

static void rtw_usb_abort(struct rtw_usb *rtwusb, int pipe)
{
	rtw_os_usb_abort(rtwusb->os, pipe);
	rtwusb->used |= BIT(pipe);
}

/* before the card is switched off: none of the old frames may reach it after that */
static void rtw_usb_quiet(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	for (int ep = 0; ep < rtwusb->info.outs; ep++)
		rtw_usb_abort(rtwusb, 1 + ep);
	rtw_usb_tx_reclaim(rtwusb);
}

static void rtw_usb_post_rx(struct rtw_usb *rtwusb)
{
	int ret = 0;

	rtwusb->rx_slot = rtwusb->rx_len = rtwusb->rx_pos = 0;
	for (int i = 0; i < RTW_USB_SLOTS_IN && !ret; i++)
		ret = rtw_usb_submit(rtwusb, RTW_USB_IN, i, RTW_USB_MAX_RECVBUF_SZ);
	if (ret)
		rtw_usb_trouble_in(rtwusb, RTW_USB_IN, ret);
}

/* does the device answer at all? Clearing an endpoint of a silent one takes long */
static bool rtw_usb_answers(struct rtw_usb *rtwusb)
{
	rtw_usb_read(rtwusb->rtwdev, REG_SYS_CFG1, 4);
	return !rtwusb->dead;
}

static void rtw_usb_mend_pipe(struct rtw_usb *rtwusb, int pipe)
{
	struct rtw_usb_trouble *t = &rtwusb->trouble[pipe];
	int ret;

	if (!t->broken || !rtw_usb_answers(rtwusb))
		return;
	ret = rtw_os_usb_clear(rtwusb->os, pipe);
	if (ret) {
		rtw_usb_trouble_in(rtwusb, pipe, ret);
		return;
	}
	rtwusb->used &= ~BIT(pipe);
	rtwusb->count.mended++;
	if (pipe != RTW_USB_IN)			/* (what came back is noted as broken, not as new trouble) */
		rtw_usb_tx_reclaim(rtwusb);
	t->broken = false;
	if (pipe == RTW_USB_IN && rtwusb->rx_on)
		rtw_usb_post_rx(rtwusb);
}

static void rtw_usb_mend_work(struct work_struct *work)
{
	struct rtw_usb *rtwusb = container_of(work, struct rtw_usb, mend.work);

	for (int pipe = 0; pipe <= rtwusb->info.outs; pipe++)
		if (pipe == RTW_USB_IN ? rtwusb->rx_on : rtwusb->tx_on)
			rtw_usb_mend_pipe(rtwusb, pipe);
	if (rtwusb->tx_on)
		rtw_usb_tx_handler(rtwusb);
}

/* rtw88_card.c: nothing gets through any more, the card has to be started anew */
bool rtw_usb_silent(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	if (!rtwusb->tx_on)
		return false;
	if (rtwusb->dead)
		return true;
	for (int pipe = 0; pipe <= rtwusb->info.outs; pipe++) {
		const struct rtw_usb_trouble *t = &rtwusb->trouble[pipe];

		/* (one that is mended and stops again counts too, also when this look falls into a moment in which it's mended) */
		if (t->bad && (t->broken ? jiffies : t->last) - t->since > RTW_USB_STUCK_MS)
			return true;
		for (int i = 0; pipe && i < RTW_USB_SLOTS_OUT; i++)
			if (rtwusb->tx_slot[pipe - 1][i].busy &&
			    jiffies - rtwusb->tx_slot[pipe - 1][i].since > RTW_USB_STUCK_MS)
				return true;
	}
	return false;
}

bool rtw_usb_all_sent(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	for (int ep = 0; ep < rtwusb->info.outs; ep++) {
		if (skb_peek(&rtwusb->tx_queue[ep]))
			return false;
		for (int i = 0; i < RTW_USB_SLOTS_OUT; i++)
			if (rtwusb->tx_slot[ep][i].busy)
				return false;
	}
	return true;
}

u32 rtw_usb_look(struct rtw_dev *rtwdev)
{
	return rtw_usb_tx_reclaim(rtw_get_usb_priv(rtwdev));
}

static int rtw_usb_write_data(struct rtw_dev *rtwdev,
			      struct rtw_tx_pkt_info *pkt_info,
			      u8 *buf)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	const struct rtw_chip_info *chip = rtwdev->chip;
	unsigned long end = jiffies + RTW_USB_SLOT_WAIT_MS;
	struct sk_buff *skb;
	unsigned int size;
	int ret, ep, slot;

	size = pkt_info->tx_pkt_size;
	ep = qsel_to_ep(rtwusb, pkt_info->qsel);
	if (ep < 0 || chip->tx_pkt_desc_sz + size > RTW_USB_MAX_XMITBUF_SZ)	/* ANX */
		return -EINVAL;

	skb = dev_alloc_skb(chip->tx_pkt_desc_sz + size);
	if (unlikely(!skb))
		return -ENOMEM;

	skb_reserve(skb, chip->tx_pkt_desc_sz);
	skb_put_data(skb, buf, size);
	skb_push(skb, chip->tx_pkt_desc_sz);
	memset(skb->data, 0, chip->tx_pkt_desc_sz);
	rtw_tx_fill_tx_desc(rtwdev, pkt_info, skb);
	rtw_tx_fill_txdesc_checksum(rtwdev, pkt_info, skb->data);

	/* ANX: the rest */
	for (;;) {
		ret = -ENETDOWN;
		if (!rtwusb->tx_on || rtwusb->dead)
			break;
		rtw_usb_tx_reclaim(rtwusb);
		rtw_usb_mend_pipe(rtwusb, 1 + ep);
		slot = rtw_usb_free_slot(rtwusb, ep, true);
		if (slot >= 0 && !rtwusb->trouble[1 + ep].broken) {
			memcpy(rtw_os_usb_buffer(rtwusb->os, 1 + ep, slot), skb->data, skb->len);
			ret = rtw_usb_send(rtwusb, ep, slot, skb->len);
			if (!ret)
				break;
		}
		ret = -ETIMEDOUT;
		if (time_after(jiffies, end))
			break;
		usleep_range(200, 300);
	}
	if (unlikely(ret) && rtw88_may_say())
		rtw_err(rtwdev, "failed to do USB write, ret=%d\n", ret);
	dev_kfree_skb_any(skb);

	return ret;
}

static int rtw_usb_write_data_rsvd_page(struct rtw_dev *rtwdev, u8 *buf,
					u32 size)
{
	const struct rtw_chip_info *chip = rtwdev->chip;
	struct rtw_tx_pkt_info pkt_info = {0};

	pkt_info.tx_pkt_size = size;
	pkt_info.qsel = TX_DESC_QSEL_BEACON;
	pkt_info.offset = chip->tx_pkt_desc_sz;
	pkt_info.ls = true;

	return rtw_usb_write_data(rtwdev, &pkt_info, buf);
}

static int rtw_usb_write_data_h2c(struct rtw_dev *rtwdev, u8 *buf, u32 size)
{
	struct rtw_tx_pkt_info pkt_info = {0};

	pkt_info.tx_pkt_size = size;
	pkt_info.qsel = TX_DESC_QSEL_H2C;

	return rtw_usb_write_data(rtwdev, &pkt_info, buf);
}

/* ANX: without the parts for an access point */
static u8 rtw_usb_tx_queue_mapping_to_qsel(struct sk_buff *skb)
{
	struct ieee80211_hdr *hdr = (struct ieee80211_hdr *)skb->data;
	__le16 fc = hdr->frame_control;

	if (unlikely(ieee80211_is_mgmt(fc) || ieee80211_is_ctl(fc)))
		return TX_DESC_QSEL_MGMT;
	return skb->priority & 7;
}

static int rtw_usb_tx_write(struct rtw_dev *rtwdev,
			    struct rtw_tx_pkt_info *pkt_info,
			    struct sk_buff *skb)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	const struct rtw_chip_info *chip = rtwdev->chip;
	struct rtw_usb_tx_data *tx_data;
	u8 *pkt_desc;
	int ep, ac = skb_get_queue_mapping(skb);

	pkt_info->qsel = rtw_usb_tx_queue_mapping_to_qsel(skb);
	ep = qsel_to_ep(rtwusb, pkt_info->qsel);
	/* ANX: nothing for a card that is off, nor what fits in no transfer */
	if (ep < 0 || !rtwusb->tx_on || rtwusb->dead ||
	    chip->tx_pkt_desc_sz + skb->len > RTW_USB_MAX_XMITBUF_SZ)
		return -EIO;
	pkt_desc = skb_push(skb, chip->tx_pkt_desc_sz);
	memset(pkt_desc, 0, chip->tx_pkt_desc_sz);
	rtw_tx_fill_tx_desc(rtwdev, pkt_info, skb);
	rtw_tx_fill_txdesc_checksum(rtwdev, pkt_info, skb->data);
	tx_data = rtw_usb_get_tx_data(skb);
	tx_data->sn = pkt_info->sn;

	skb_queue_tail(&rtwusb->tx_queue[ep], skb);
	if (skb_queue_len(&rtwusb->tx_queue[ep]) >= RTW_USB_QUEUE_STOP &&	/* ANX */
	    !(rtwusb->stopped[ep] & BIT(ac))) {
		rtwusb->stopped[ep] |= BIT(ac);
		ieee80211_stop_queue(rtwdev->hw, ac);
	}

	return 0;
}

static void rtw_usb_tx_kick_off(struct rtw_dev *rtwdev)
{
	rtw_usb_tx_handler(rtw_get_usb_priv(rtwdev));	/* ANX */
}

/* One frame at rx_pos of the slot in hand; false if nothing after it can be trusted */
static bool rtw_usb_rx_frame(struct rtw_usb *rtwusb, u8 *buf)
{
	struct rtw_dev *rtwdev = rtwusb->rtwdev;
	struct ieee80211_rx_status rx_status;
	struct rtw_rx_pkt_stat pkt_stat;
	struct sk_buff *skb;
	u32 pkt_desc_sz = rtwdev->chip->rx_pkt_desc_sz;
	u32 max_skb_len = pkt_desc_sz + PHY_STATUS_SIZE * 8 +
			  IEEE80211_MAX_MPDU_LEN_VHT_11454;
	u8 *rx_desc = buf + rtwusb->rx_pos;
	__le32 w0 = ((struct rtw_rx_desc *)rx_desc)->w0;
	u32 pkt_offset, skb_len, left = rtwusb->rx_len - rtwusb->rx_pos;

	/* ANX: the lengths first, against what really came */
	pkt_offset = pkt_desc_sz + le32_get_bits(w0, RTW_RX_DESC_W0_DRV_INFO_SIZE) * 8 +
		     le32_get_bits(w0, RTW_RX_DESC_W0_SHIFT);
	skb_len = pkt_offset + le32_get_bits(w0, RTW_RX_DESC_W0_PKT_LEN);
	if (skb_len > left) {
		rtwusb->count.rx_bad++;
		return false;
	}
	rtwusb->rx_pos += round_up(skb_len, 8);
	rtwusb->count.rx++;

	if (skb_len > max_skb_len ||
	    rtw_rx_query_rx_desc(rtwdev, rx_desc, &pkt_stat, &rx_status) ||
	    (pkt_stat.is_c2h && pkt_stat.pkt_len < 2)) {
		rtwusb->count.rx_bad++;
		return true;
	}

	skb = dev_alloc_skb(skb_len);
	if (!skb)
		return true;

	skb_put_data(skb, rx_desc, skb_len);

	if (pkt_stat.is_c2h) {
		rtw_fw_c2h_cmd_rx_irqsafe(rtwdev, pkt_offset, skb);
	} else {
		skb_pull(skb, pkt_offset);
		rtw_update_rx_freq_for_invalid(rtwdev, skb, &rx_status, &pkt_stat);
		rtw_rx_stats(rtwdev, pkt_stat.vif, skb);
		memcpy(skb->cb, &rx_status, sizeof(rx_status));
		ieee80211_rx_napi(rtwdev->hw, NULL, skb, &rtwusb->napi);
	}
	return true;
}

/* ANX: the places in the order in which they were handed over, each to its end */
static int rtw_usb_rx_handler(struct rtw_usb *rtwusb, int budget)
{
	u32 pkt_desc_sz = rtwusb->rtwdev->chip->rx_pkt_desc_sz, len;
	int done = 0, ret;

	while (done < budget && rtwusb->rx_on && !rtwusb->trouble[RTW_USB_IN].broken) {
		int slot = rtwusb->rx_slot;

		if (!rtwusb->rx_len) {
			ret = rtw_os_usb_done(rtwusb->os, RTW_USB_IN, slot, &len);
			if (ret == -EINPROGRESS)
				break;
			if (ret) {
				rtw_usb_trouble_in(rtwusb, RTW_USB_IN, ret);
				break;
			}
			rtw_usb_good(rtwusb, RTW_USB_IN);
			rtwusb->rx_pos = 0;
			if (len < pkt_desc_sz || len >= RTW_USB_MAX_RECVBUF_SZ)
				rtwusb->count.rx_bad++;
			else
				rtwusb->rx_len = len;
		}
		done++;
		if (rtwusb->rx_len &&
		    rtw_usb_rx_frame(rtwusb, rtw_os_usb_buffer(rtwusb->os, RTW_USB_IN, slot)) &&
		    rtwusb->rx_pos + pkt_desc_sz < rtwusb->rx_len)
			continue;
		if (!rtwusb->rx_on || rtwusb->trouble[RTW_USB_IN].broken)
			break;
		rtwusb->rx_len = rtwusb->rx_pos = 0;
		rtwusb->rx_slot = (slot + 1) % RTW_USB_SLOTS_IN;
		ret = rtw_usb_submit(rtwusb, RTW_USB_IN, slot, RTW_USB_MAX_RECVBUF_SZ);
		if (ret)
			rtw_usb_trouble_in(rtwusb, RTW_USB_IN, ret);
	}
	return done;
}

static int rtw_usb_napi_poll(struct napi_struct *napi, int budget)
{
	struct rtw_usb *rtwusb = container_of(napi, struct rtw_usb, napi);
	int done;
	u32 len;

	if (rtw_usb_tx_reclaim(rtwusb) || rtwusb->tx_on)
		rtw_usb_tx_handler(rtwusb);
	done = rtw_usb_rx_handler(rtwusb, budget);
	if (done < budget) {
		napi_complete_done(napi, done);
		if (rtwusb->rx_on && !rtwusb->trouble[RTW_USB_IN].broken &&
		    rtw_os_usb_done(rtwusb->os, RTW_USB_IN, rtwusb->rx_slot, &len) != -EINPROGRESS)
			napi_schedule(napi);
	}
	return done;
}

/* ANX: "a transfer has ended", or just a look from time to time */
static irqreturn_t rtw_usb_isr(int irq, void *dev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(dev);

	if (rtwusb->tx_on || rtwusb->rx_on)
		napi_schedule(&rtwusb->napi);
	return IRQ_HANDLED;
}

static void rtw_usb_stop(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	if (!rtwusb->tx_on)
		return;
	rtwusb->tx_on = rtwusb->rx_on = false;
	napi_disable(&rtwusb->napi);
	cancel_delayed_work_sync(&rtwusb->mend);
	rtw_usb_quiet(rtwdev);
	rtw_usb_abort(rtwusb, RTW_USB_IN);
	rtw_usb_purge(rtwusb);
	memset(rtwusb->stopped, 0, sizeof(rtwusb->stopped));
}

/* ANX: before the card gets power: its firmware goes through a bulk endpoint */
static int rtw_usb_setup(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	rtw_usb_stop(rtwdev);
	memset(rtwusb->trouble, 0, sizeof(rtwusb->trouble));
	rtwusb->dead = false;
	rtwusb->failed = 0;
	if (!rtw_usb_answers(rtwusb))
		return -ENODEV;
	rtwusb->tx_on = true;
	napi_enable(&rtwusb->napi);
	return 0;
}

static int rtw_usb_start(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	rtwusb->rx_on = true;
	rtw_usb_post_rx(rtwusb);
	return rtwusb->dead ? -ENODEV : 0;
}

static void rtw_usb_deep_ps(struct rtw_dev *rtwdev, bool enter)
{
	/* empty function for rtw_hci_ops */
}

static void rtw_usb_link_ps(struct rtw_dev *rtwdev, bool enter)
{
	/* empty function for rtw_hci_ops */
}

static void rtw_usb_init_burst_pkt_len(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	u8 rxdma, burst_size;

	rxdma = BIT_DMA_BURST_CNT | BIT_DMA_MODE;

	if (rtwusb->info.speed >= 3)
		burst_size = BIT_DMA_BURST_SIZE_1024;
	else if (rtwusb->info.speed == 2)
		burst_size = BIT_DMA_BURST_SIZE_512;
	else
		burst_size = BIT_DMA_BURST_SIZE_64;

	u8p_replace_bits(&rxdma, burst_size, BIT_DMA_BURST_SIZE);

	rtw_write8(rtwdev, REG_RXDMA_MODE, rxdma);
	rtw_write16_set(rtwdev, REG_TXDMA_OFFSET_CHK, BIT_DROP_DATA_EN);
}

static void rtw_usb_interface_cfg(struct rtw_dev *rtwdev)
{
	rtw_usb_init_burst_pkt_len(rtwdev);
}

static void rtw_usb_dynamic_rx_agg_v1(struct rtw_dev *rtwdev, bool enable)
{
	u8 size, timeout;
	u16 val16;

	rtw_write8_set(rtwdev, REG_TXDMA_PQ_MAP, BIT_RXDMA_AGG_EN);
	rtw_write8_clr(rtwdev, REG_RXDMA_AGG_PG_TH + 3, BIT(7));

	if (enable) {
		size = 0x5;
		timeout = 0x20;
	} else {
		size = 0x0;
		timeout = 0x1;
	}
	val16 = u16_encode_bits(size, BIT_RXDMA_AGG_PG_TH) |
		u16_encode_bits(timeout, BIT_DMA_AGG_TO_V1);

	rtw_write16(rtwdev, REG_RXDMA_AGG_PG_TH, val16);
}

static void rtw_usb_dynamic_rx_agg_v2(struct rtw_dev *rtwdev, bool enable)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	u8 size, timeout;
	u16 val16;

	if (!enable) {
		size = 0x0;
		timeout = 0x1;
	} else if (rtwusb->info.speed >= 3) {
		size = 0x6;
		timeout = 0x1a;
	} else {
		size = 0x5;
		timeout = 0x20;
	}

	val16 = u16_encode_bits(size, BIT_RXDMA_AGG_PG_TH) |
		u16_encode_bits(timeout, BIT_DMA_AGG_TO_V1);

	rtw_write16(rtwdev, REG_RXDMA_AGG_PG_TH, val16);
	rtw_write8_set(rtwdev, REG_TXDMA_PQ_MAP, BIT_RXDMA_AGG_EN);
}

static void rtw_usb_dynamic_rx_agg(struct rtw_dev *rtwdev, bool enable)
{
	switch (rtwdev->chip->id) {
	case RTW_CHIP_TYPE_8822C:
	case RTW_CHIP_TYPE_8822B:
	case RTW_CHIP_TYPE_8821C:
	case RTW_CHIP_TYPE_8814A:
		rtw_usb_dynamic_rx_agg_v1(rtwdev, enable);
		break;
	case RTW_CHIP_TYPE_8821A:
	case RTW_CHIP_TYPE_8812A:
		rtw_usb_dynamic_rx_agg_v2(rtwdev, enable);
		break;
	case RTW_CHIP_TYPE_8723D:
		/* Doesn't like aggregation. */
		break;
	case RTW_CHIP_TYPE_8703B:
		/* Likely not found in USB devices. */
		break;
	}
}

static const struct rtw_hci_ops rtw_usb_ops = {
	.tx_write = rtw_usb_tx_write,
	.tx_kick_off = rtw_usb_tx_kick_off,
	.setup = rtw_usb_setup,
	.start = rtw_usb_start,
	.stop = rtw_usb_stop,
	.deep_ps = rtw_usb_deep_ps,
	.link_ps = rtw_usb_link_ps,
	.interface_cfg = rtw_usb_interface_cfg,
	.dynamic_rx_agg = rtw_usb_dynamic_rx_agg,
	.quiet = rtw_usb_quiet,		/* ANX */

	.write8  = rtw_usb_write8,
	.write16 = rtw_usb_write16,
	.write32 = rtw_usb_write32,
	.read8	= rtw_usb_read8,
	.read16 = rtw_usb_read16,
	.read32 = rtw_usb_read32,

	.write_data_rsvd_page = rtw_usb_write_data_rsvd_page,
	.write_data_h2c = rtw_usb_write_data_h2c,
};

static int rtw_usb_switch_mode_new(struct rtw_dev *rtwdev)
{
	enum usb_device_speed cur_speed;
	u8 id = rtwdev->chip->id;
	bool can_switch;
	u32 pad_ctrl2;

	if (rtw_read8(rtwdev, REG_SYS_CFG2 + 3) == 0x20)
		cur_speed = USB_SPEED_SUPER;
	else
		cur_speed = USB_SPEED_HIGH;

	if (cur_speed == USB_SPEED_SUPER)
		return 0;

	pad_ctrl2 = rtw_read32(rtwdev, REG_PAD_CTRL2);

	can_switch = !!(pad_ctrl2 & (BIT_MASK_USB23_SW_MODE_V1 |
				     BIT_USB3_USB2_TRANSITION));

	if (!can_switch) {
		rtw_dbg(rtwdev, RTW_DBG_USB,
			"Switching to USB 3 mode unsupported by the chip\n");
		return 0;
	}

	/* At this point cur_speed is USB_SPEED_HIGH. If we already tried
	 * to switch don't try again - it's a USB 2 port.
	 */
	if (u32_get_bits(pad_ctrl2, BIT_MASK_USB23_SW_MODE_V1) == BIT_USB_MODE_U3)
		return 0;

	/* Enable IO wrapper timeout */
	if (id == RTW_CHIP_TYPE_8822B || id == RTW_CHIP_TYPE_8821C)
		rtw_write8_clr(rtwdev, REG_SW_MDIO + 3, BIT(0));

	u32p_replace_bits(&pad_ctrl2, BIT_USB_MODE_U3, BIT_MASK_USB23_SW_MODE_V1);
	pad_ctrl2 |= BIT_RSM_EN_V1;

	rtw_write32(rtwdev, REG_PAD_CTRL2, pad_ctrl2);
	rtw_write8(rtwdev, REG_PAD_CTRL2 + 1, 4);

	rtw_write16_set(rtwdev, REG_SYS_PW_CTRL, BIT_APFM_OFFMAC);
	usleep_range(1000, 1001);
	rtw_write32_set(rtwdev, REG_PAD_CTRL2, BIT_NO_PDN_CHIPOFF_V1);

	return 1;
}

static bool rtw_usb3_chip_new(u8 chip_id)
{
	return chip_id == RTW_CHIP_TYPE_8822C ||
	       chip_id == RTW_CHIP_TYPE_8822B;
}

static int rtw_usb_switch_mode(struct rtw_dev *rtwdev)
{
	u8 id = rtwdev->chip->id;

	if (!rtw_usb3_chip_new(id))
		return 0;

	if (!rtwdev->efuse.usb_mode_switch) {
		rtw_dbg(rtwdev, RTW_DBG_USB,
			"Switching to USB 3 mode disabled by chip's efuse\n");
		return 0;
	}

	if (!rtw_switch_usb_mode)
		return 0;

	return rtw_usb_switch_mode_new(rtwdev);
}

#define USB_REG_PAGE	0xf4
#define USB_PHY_PAGE0	0x9b
#define USB_PHY_PAGE1	0xbb

static void rtw_usb_phy_write(struct rtw_dev *rtwdev, u8 addr, u16 data,
			      enum usb_device_speed speed)
{
	if (speed == USB_SPEED_SUPER) {
		rtw_write8(rtwdev, REG_USB3_PHY_DAT_L, data & 0xff);
		rtw_write8(rtwdev, REG_USB3_PHY_DAT_H, data >> 8);
		rtw_write8(rtwdev, REG_USB3_PHY_ADR, addr | BIT_USB3_PHY_ADR_WR);
	} else if (speed == USB_SPEED_HIGH) {
		rtw_write8(rtwdev, REG_USB2_PHY_DAT, data);
		rtw_write8(rtwdev, REG_USB2_PHY_ADR, addr);
		rtw_write8(rtwdev, REG_USB2_PHY_CMD, BIT_USB2_PHY_CMD_TRG);
	}
}

static void rtw_usb_page_switch(struct rtw_dev *rtwdev,
				enum usb_device_speed speed, u8 page)
{
	if (speed == USB_SPEED_SUPER)
		return;

	rtw_usb_phy_write(rtwdev, USB_REG_PAGE, page, speed);
}

static void rtw_usb_phy_cfg(struct rtw_dev *rtwdev,
			    enum usb_device_speed speed)
{
	const struct rtw_intf_phy_para *para = NULL;
	u16 offset;

	if (!rtwdev->chip->intf_table)
		return;

	if (speed == USB_SPEED_SUPER)
		para = rtwdev->chip->intf_table->usb3_para;
	else if (speed == USB_SPEED_HIGH)
		para = rtwdev->chip->intf_table->usb2_para;

	if (!para)
		return;

	for ( ; para->offset != 0xffff; para++) {
		if (!(para->cut_mask & BIT(rtwdev->hal.cut_version)))
			continue;

		offset = para->offset;

		if (para->ip_sel == RTW_IP_SEL_MAC) {
			rtw_write8(rtwdev, offset, para->value);
		} else {
			if (offset > 0x100)
				rtw_usb_page_switch(rtwdev, speed, USB_PHY_PAGE1);
			else
				rtw_usb_page_switch(rtwdev, speed, USB_PHY_PAGE0);

			offset &= 0xff;

			rtw_usb_phy_write(rtwdev, offset, para->value, speed);
		}
	}
}

static void rtw_usb_deinit(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);

	rtw_usb_stop(rtwdev);
	devm_free_irq(rtwdev->dev, 0, rtwdev);
	netif_napi_del(&rtwusb->napi);
	free_netdev(rtwusb->netdev);
}

static int rtw_usb_init(struct rtw_dev *rtwdev)
{
	struct rtw_usb *rtwusb = rtw_get_usb_priv(rtwdev);
	int ret = rtw_usb_parse(rtwdev);

	if (ret)
		return ret;
	for (int ep = 0; ep < RTW_USB_EP_MAX; ep++) {
		skb_queue_head_init(&rtwusb->tx_queue[ep]);
		for (int i = 0; i < RTW_USB_SLOTS_OUT; i++)
			skb_queue_head_init(&rtwusb->tx_slot[ep][i].frames);
	}
	INIT_DELAYED_WORK(&rtwusb->mend, rtw_usb_mend_work);
	rtwusb->used = 0xff;		/* whoever had the device before us */
	rtwusb->netdev = alloc_netdev_dummy(0);
	if (!rtwusb->netdev)
		return -ENOMEM;
	netif_napi_add(rtwusb->netdev, &rtwusb->napi, rtw_usb_napi_poll);
	return devm_request_threaded_irq(rtwdev->dev, 0, rtw_usb_isr, NULL, 0, KBUILD_MODNAME, rtwdev);
}

/* ANX: DEV stands for the USB interface, its table is in ../rtw88_card.c. -EAGAIN: the device goes away and comes back at USB 3 */
int rtw_usb_probe(struct pci_dev *dev, const struct pci_device_id *id)
{
	struct rtw_dev *rtwdev;
	struct ieee80211_hw *hw;
	struct rtw_usb *rtwusb;
	int drv_data_size;
	int ret;

	drv_data_size = sizeof(struct rtw_dev) + sizeof(struct rtw_usb);
	hw = ieee80211_alloc_hw(drv_data_size, &rtw_ops);
	if (!hw)
		return -ENOMEM;

	rtwdev = hw->priv;
	rtwdev->hw = hw;
	rtwdev->dev = &dev->dev;
	rtwdev->chip = (struct rtw_chip_info *)id->driver_data;
	rtwdev->hci.ops = &rtw_usb_ops;
	rtwdev->hci.type = RTW_HCI_TYPE_USB;

	rtwusb = rtw_get_usb_priv(rtwdev);
	rtwusb->rtwdev = rtwdev;
	rtwusb->os = dev->os;

	ret = rtw_core_init(rtwdev);
	if (ret)
		goto err_release_hw;

	pci_set_drvdata(dev, rtwdev->hw);
	SET_IEEE80211_DEV(rtwdev->hw, &dev->dev);

	ret = rtw_usb_init(rtwdev);
	if (ret) {
		rtw_err(rtwdev, "failed to init USB interface\n");
		goto err_deinit_core;
	}

	ret = rtw_chip_info_setup(rtwdev);
	if (ret) {
		rtw_err(rtwdev, "failed to setup chip information\n");
		goto err_destroy_usb;
	}

	rtw_usb_phy_cfg(rtwdev, USB_SPEED_HIGH);
	rtw_usb_phy_cfg(rtwdev, USB_SPEED_SUPER);

	ret = rtw_usb_switch_mode(rtwdev);
	if (ret) {
		/* Not a fail, but we do need to skip rtw_register_hw. */
		dev_info(rtwdev->dev, "the card moves to USB 3\n");
		ret = -EAGAIN;
		goto err_destroy_usb;
	}

	ret = rtw_register_hw(rtwdev, rtwdev->hw);
	if (ret) {
		rtw_err(rtwdev, "failed to register hw\n");
		goto err_destroy_usb;
	}

	return 0;

err_destroy_usb:
	rtw_usb_deinit(rtwdev);

err_deinit_core:
	rtw_core_deinit(rtwdev);

err_release_hw:
	ieee80211_free_hw(hw);

	return ret;
}

void rtw_usb_disconnect(struct pci_dev *dev)
{
	struct ieee80211_hw *hw = pci_get_drvdata(dev);
	struct rtw_dev *rtwdev;

	if (!hw)
		return;

	rtwdev = hw->priv;

	rtw_unregister_hw(rtwdev, hw);
	rtw_usb_deinit(rtwdev);
	rtw_core_deinit(rtwdev);
	ieee80211_free_hw(hw);
}
