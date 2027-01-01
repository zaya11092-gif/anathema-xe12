/*
 * sending_card.c: the card of test_sending.cpp, below Realtek's own code. It keeps the frames it is given until the test lets it send,
 * and looks at each one only then: is it encrypted, and does the card still have the key at that moment.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#define main test_rtw89_main
#include "test_rtw89.c"
#undef main

void rtw_firmware_spoke(struct rtw89_dev *dev, const struct sk_buff *c2h);	/* rtw89_watch.c */
#define ROOM 512
static struct { struct sk_buff *s; bool enc; } has[2 * ROOM]; static unsigned from, to;
struct card_counts { unsigned long data, clear, keyless, eapol, bye, early, lost, back, thrown, orphans, open; } card_seen;	/* EARLY: new keys before the old one was told gone */
int card_lose, card_dumb;	/* LOSE: one report in so many gets lost, -1: the last before the card has nothing left. DUMB: it always says it has some */
unsigned card_lazy, card_tuned(void);		/* the frames stay in the card for as long as it is on this channel */
int card_stuck, card_has_key, card_slow;		/* SLOW: so many rounds of card_time() until a change of keys is done and told */
static struct { int left; bool key, gone; u8 number; } change;
unsigned card_changes, card_soon;		/* changes of keys done; answers to the access point that left before one, or while one was under way */

static void take(struct sk_buff *s, bool enc)
{
	if (to - from >= ARRAY_SIZE(has)) { printf("FAIL: the card's ring runs over\n"); exit(1); }
	has[to % ARRAY_SIZE(has)].s = s; has[to++ % ARRAY_SIZE(has)].enc = enc;
}
static struct sk_buff *gone[4 * ROOM]; static unsigned ngone;	/* sent, but never reported */
static u32 room_left(void) { return to - from + ngone < ROOM ? ROOM - (to - from) - ngone : 0; }	/* (a lost report frees no place) */

/* the memory of addresses: which of the station's keys count */
static void told(const u8 *b, u8 cls, u8 func, u8 number)
{
	if (cls == H2C_CL_MAC_SEC_CAM && change.left && change.gone)
		card_seen.early++;
	if (cls == H2C_CL_MAC_SEC_CAM || cls == H2C_CL_MAC_ADDR_CAM_UPDATE)
		card_seen.orphans += to - from;				/* frames in the card while its keys change */
	if (cls != H2C_CL_MAC_ADDR_CAM_UPDATE || func != H2C_FUNC_MAC_ADDR_CAM_UPD)
		return;
	change.key = (b[8] & 1) && (b[40] & 3);				/* (places 0 and 1 are for pairwise keys) */
	change.number = number;
	change.left = card_slow + 1;
	change.gone = card_has_key && !change.key;
	if (!change.key)
		card_has_key = 0;					/* a key goes at once, and comes when the change is done */
}
static void changed(void)
{
	struct { __le32 w[3]; } a = { { cpu_to_le32(RTW89_C2H_CAT_MAC | RTW89_MAC_C2H_CLASS_INFO << 2 | RTW89_MAC_C2H_FUNC_DONE_ACK << 8), 0,
		cpu_to_le32(1u | H2C_CL_MAC_ADDR_CAM_UPDATE << 2 | H2C_FUNC_MAC_ADDR_CAM_UPD << 8 | (u32)change.number << 24) } };
	struct sk_buff c2h = { .data = (u8 *)&a, .len = sizeof a };
	card_has_key = change.key;
	card_changes++;
	rtw_firmware_spoke(dev, &c2h);
}

static unsigned dice(void) { static unsigned x = 1; return (x = x * 1103515245 + 12345) >> 16; }
unsigned card_asked, card_answers;		/* questions to the access point; the one it answers, 0: none */
static bool answer;
void (*card_on_mgmt)(void);			/* a question went out: called without the lock */
void (*card_answer)(const uint8_t *f, unsigned len);	/* what the access point says to it */
void card_pull(bool out) { rtw_os_lock(); S.dead = out; rtw_os_unlock(); }
static bool asked;
void (*card_sent)(const u8 *f, unsigned len, bool enc);	/* sees every frame that goes out (the card's lock is held); ENC: the card puts the key on it */
/* up to N frames go out, or are thrown away unsent */
static void out(unsigned n, bool sent)
{
	if (sent && !(regs[TXEN / 4] & TXEN_ALL))
		return;							/* it was told to send nothing */
	for (; n && from != to; n--, from++) {
		struct sk_buff *s = has[from % ARRAY_SIZE(has)].s;
		bool enc = has[from % ARRAY_SIZE(has)].enc;
		if (sent && card_sent)
			card_sent(s->data, s->len, enc);
		const struct ieee80211_hdr *h = (const void *)s->data;
		unsigned at = ieee80211_is_data_qos(h->frame_control) ? 26 : 24;
		if (IV && enc && ieee80211_is_data(h->frame_control)) {		/* without its header nobody can decrypt it */
			card_seen.clear += s->data[at + 3] != 0x20 || s->data[at + 2];
			at += IV;
		}
		if (sent && (h->frame_control & 0xfc) == 0xc0)
			card_seen.bye++;
		if (sent && (h->frame_control & 0xfc) == 0x40) {
			asked = true;
			if (++card_asked == card_answers)
				answer = true;
		}
		if (sent && ieee80211_is_data(h->frame_control)) {
			if (s->len > at + 8 && s->data[at + 6] == 0x88 && s->data[at + 7] == 0x8e) {
				card_seen.eapol++;
				card_soon += !card_changes || change.left;
				card_seen.open += !enc && !(h->frame_control & IEEE80211_FCTL_PROTECTED);	/* readable without the key */
			} else {
				card_seen.data++;
				card_seen.clear += !enc || !(h->frame_control & IEEE80211_FCTL_PROTECTED);
				card_seen.keyless += enc && !card_has_key;
			}
		}
		if (sent)
			IEEE80211_SKB_CB(s)->flags |= IEEE80211_TX_STAT_ACK;
		card_seen.thrown += !sent;
		if (sent && (card_lose > 0 ? !(dice() % (unsigned)card_lose) : card_lose < 0 && from + 1 == to)) {
			if (ngone == ARRAY_SIZE(gone)) { printf("FAIL: too many lost\n"); exit(1); }
			gone[ngone++] = s; card_seen.lost++;
			continue;
		}
		ieee80211_tx_status_ni(S.hw, s);
	}
}
static void flushed(bool drop) { if (!card_stuck && drop) out(~0u, false); }
static bool idle_now(void) { return from == to && !card_dumb; }
static u32 back(void)
{
	u32 n = ngone;
	while (ngone)
		ieee80211_tx_status_ni(S.hw, gone[--ngone]);
	card_seen.back += n;
	return n;
}

/* the card's own time: called while the driver waits */
void card_time(unsigned n)
{
	rtw_os_lock();
	if (!card_stuck && (!card_lazy || card_tuned() != card_lazy))
		out(n, true);
	if (change.left && !--change.left)
		changed();
	bool say = answer, tell = asked;
	answer = asked = false;
	rtw_os_unlock();
	if (tell && card_on_mgmt)
		card_on_mgmt();
	if (say && card_answer) {
		u8 f[24 + 12 + sizeof ies80] = { 0x50 };		/* a probe response, to us, from the access point */
		memcpy(f + 4, "\x00\xe0\x4c\x12\x34\x56", 6); memcpy(f + 10, ap, 6); memcpy(f + 16, ap, 6);
		memcpy(f + 36, ies80, sizeof ies80);
		card_answer(f, sizeof f);
	}
}
/* N commands that have nothing to do with keys: a real driver sends some ten a second */
void card_commands(unsigned n) { rtw_os_lock(); dev->fw.h2c_seq += n; rtw_os_unlock(); }
/* the card reports the error ERR; true once its reset has begun to take the keys away and hasn't ended */
int rtw89_ser_notify(struct rtw89_dev *rtwdev, u32 err);
void card_error(u32 err) { rtw_os_lock(); rtw89_ser_notify(dev, err); rtw_os_unlock(); }
/* the work that hands data over, run in the gap as if neither the one thread it shares with the reset nor RTW89_FLAG_RUNNING kept it out: shows that this test would see data */
void card_other_thread(void) { rtw_os_lock(); bool r = test_and_set_bit(RTW89_FLAG_RUNNING, dev->flags); for (int t = 0; t < NTIDS; t++) if (S.sta && !skb_queue_empty(&S.sta->txq[t]->q)) ieee80211_schedule_txq(S.hw, S.sta->txq[t]); dev->txq_work.func(&dev->txq_work); if (!r) clear_bit(RTW89_FLAG_RUNNING, dev->flags); rtw_os_unlock(); }
bool card_between(void) { bool b; rtw_os_lock(); b = S.ptk && !S.dead && !dev->cam_info.sec_entries[S.ptk->hw_key_idx]; rtw_os_unlock(); return b; }
unsigned card_unreported(void) { unsigned n; rtw_os_lock(); n = ngone; rtw_os_unlock(); return n; }
unsigned card_keeps(void) { unsigned n; rtw_os_lock(); n = to - from; rtw_os_unlock(); return n; }
unsigned card_waiting(void) { unsigned n; rtw_os_lock(); n = S.queued + to - from; rtw_os_unlock(); return n; }	/* in the driver and in the card */
void card_on_sleep(void (*f)(void)) { host_on_sleep = f; }
void card_second(void) { rtw_sta_poll(); }
bool card_given_up(void) { return S.dead; }
unsigned card_limit(unsigned set) { return set ? S.meter.limit = set : S.meter.limit; }
/* off the bus or without power: the register every look reads is ones. FATAL: who hears that the card is given up; NULL: it is back */
static void (*on_fatal)(void);
static void says_fatal(void *c) { on_fatal(); }
void card_ones(void (*fatal)(void))
{
	static u32 was; u32 *r = &regs[R_AX_SYS_CFG1 / 4];
	rtw_os_lock();
	if (fatal) on_fatal = fatal, was = *r;
	*r = fatal ? ~0u : was; S.ev.fatal = fatal ? says_fatal : NULL;
	rtw_os_unlock();
	/* the scan that was given up ends in the driver's own thread, on a busy PC later than the next join; only a start anew forgets it at once */
	for (int i = 0; !fatal && i < 5000; i++) {
		rtw_os_lock(); bool scanning = S.scanning; rtw_os_unlock();
		if (!scanning) break;
		usleep(1000);
	}
}
/* power off and on */
int card_scanning(void) { return S.scanning; }
void card_anew(void) { rtw_os_lock(); out(~0u, false); back(); card_stuck = card_lose = card_dumb = 0; card_lazy = 0; regs[TXEN / 4] = ~0u; S.dead = false; rtw_os_unlock(); }

int card_begin(void)
{
	if (!begin())
		return 0;
	card_take = take; card_told = told; card_flush = flushed; card_room = room_left; card_idle = idle_now; card_back = back;
	card_anew();
	return 1;
}

/* a network in channel 36, up to the association */
int card_associate(uint8_t bssid[6])
{
	struct rtw_sta_bss b = { .channel = 36, .beacon_int = 100, .capability = 0x11, .ies = ies80, .ies_len = sizeof ies80 };
	u8 beacon[12 + sizeof ies80] = { 0 };
	int r;
	memcpy(b.bssid, ap, 6); memcpy(bssid, ap, 6); memcpy(beacon + 12, ies80, sizeof ies80);
	rx(air(0x0080, (const u8 *)"\xff\xff\xff\xff\xff\xff", ap, ap, 1, beacon, sizeof beacon, 0, 5180));
	if ((r = rtw_sta_join(&b)) || (r = rtw_sta_authenticated()))
		return r;
	return rtw_sta_associated(0xc005, ies80, sizeof ies80);
}

/* a whole frame from the air, without its check sum; DEC: the card has decrypted it */
void card_hears(const u8 *f, unsigned len, bool dec)
{
	struct sk_buff *s;
	if (len < 24)
		return;
	s = air((u16)(f[0] | f[1] << 8), f + 4, f + 10, f + 16, (u16)((f[22] | f[23] << 8) >> 4), f + 24, len - 24, dec ? RX_FLAG_DECRYPTED : 0, S.ctx && S.ctx->def.chan ? S.ctx->def.chan->center_freq : 5180);
	s->data[22] = f[22];
	rx(s);
}
unsigned card_ies(const u8 **p) { *p = ies80; return sizeof ies80; }
void card_events(const struct rtw_sta_events *e, void *ctx) { rtw_os_lock(); S.ev = *e; S.evctx = ctx; rtw_os_unlock(); }
/* A data frame from the air, body as it is (with SEALED behind the CCMP header the card leaves on it, packet number PN); what it brings
 * goes to card_data */
void (*card_data)(const u8 *eth, unsigned len);
static void ev_told(void *c, const u8 eth[14], const u8 *p, size_t n)
{
	u8 b[2048];
	memcpy(b, eth, 14); memcpy(b + 14, p, n);
	card_data(b, (unsigned)(14 + n));
}
void card_airs(const u8 *to, const u8 *from_, const u8 *net, unsigned qos, bool sealed, unsigned pn, const u8 *body, unsigned n)
{
	static u16 sn = 100;
	u8 b[600] = { (u8)qos, (u8)(qos >> 8) };
	unsigned at = 2;
	if (sealed) {
		b[at] = (u8)pn; b[at + 1] = (u8)(pn >> 8); b[at + 3] = 0x20;
		at += 8;
	}
	memcpy(b + at, body, n);
	at += n + (sealed ? 8 : 0);					/* (and its MIC) */
	S.ev.data = ev_told;
	rx(air(sealed ? 0x4288 : 0x0288, to, from_, net, sn++, b, at, sealed ? RX_FLAG_DECRYPTED : 0, 5180));
}
/* the pairwise key: which one it is, and how far its packet numbers are, ours and the access point's */
void card_numbers(const void **key, unsigned long long *ours, unsigned long long *its, bool set)
{
	rtw_os_lock();
	if (set) { atomic64_set(&S.ptk->tx_pn, 1000); S.rx_ptk.last[0] = *its; }
	*key = S.ptk; *ours = (unsigned long long)READ_ONCE(S.ptk->tx_pn.v); *its = S.rx_ptk.last[0];
	rtw_os_unlock();
}
void card_hold(bool on) { rtw_os_lock(); S.hold = on; if (!on) send_held(); rtw_os_unlock(); }
/* where the card listens and sends, 0: nowhere in particular; and how wide */
/* the card's scheduler starts no frame */
bool card_mute(void) { return !(rtw89_read32((struct rtw89_dev *)S.hw->priv, TXEN) & TXEN_ALL); }
unsigned card_tuned(void) { return S.ctx && S.ctx->def.chan ? S.ctx->def.chan->hw_value : 0; }
unsigned card_wide(void)
{
	return !S.ctx ? 0 : S.ctx->def.width == NL80211_CHAN_WIDTH_160 ? 160 : S.ctx->def.width == NL80211_CHAN_WIDTH_80 ? 80 : S.ctx->def.width == NL80211_CHAN_WIDTH_40 ? 40 : 20;
}
