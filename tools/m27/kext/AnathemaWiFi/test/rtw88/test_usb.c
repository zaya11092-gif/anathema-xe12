/*
 * test_usb.c: the made-up Wi-Fi 5 card of test_card.c as a USB stick: control requests, one endpoint in and three out. Joining, traffic
 * both ways, then all that a stick does wrong: endpoints that stop, silence, odd bytes, a fuse that never answers, pulling. Nothing may
 * hang, no frame may reach the stick while it has no power, and it works again afterwards. The place of what matters is written here as
 * a number, not taken from the driver. CHIP and RTW88_FW as in test_card.c; ONLY=name for one part.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#define main card_main
#include "test_card.c"
#undef main
#include "../../src/rtw88/rtw88_usb_os.h"
void *malloc(size_t); void free(void *); void abort(void) __attribute__((noreturn));

/* ---- the stick ---- */
static u8 speed = 3;
static struct slot { bool busy, zlp; int ret; u32 len, room, nr; u8 *mem; } slots[RTW_USB_PIPES][RTW_USB_SLOTS_IN];
static struct ep { u32 next, stall; bool stalled, dirty, held; int with; u32 got, clears; } eps[RTW_USB_PIPES];	/* STALL: it stops at the so many-th transfer */
static struct { u8 b[2048]; u32 len; } fifo[64]; static u32 fin, fout;
static int mute;				/* control requests time out: so many, or -1 */
static u32 requests, unmarked, unpowered, aggregated, most_together, moved; static int mark = -1;
static bool fuse_stuck, can_move, garbage, liar, again; static u32 asked_gone; static u32 pad_ctrl, rnd_ = 1;
static void bus(void);
static u32 given;
static u32 rnd(void) { rnd_ ^= rnd_ << 13; rnd_ ^= rnd_ >> 17; rnd_ ^= rnd_ << 5; return rnd_; }

int rtw_os_usb_info(void *os, struct rtw_usb_info *i)
{
	*i = (struct rtw_usb_info){ .speed = speed, .ins = 1, .outs = 3, .packet = { 512, 512, 512, 512 } };
	return 0;
}
int rtw_os_usb_control(void *os, int in, u16 reg, void *buf, u16 len, u32 ms)
{
	u32 v = 0; bool always = reg < 0x100 || (reg >= 0x1000 && reg < 0x1100);
	if (!host_locked()) FAULT("control request without the lock");
	if (absent) { asked_gone++; return -ENODEV; }
	if (mute) { if (mute > 0) mute--; rtw_os_delay_us(ms * 1000); return -ETIMEDOUT; }
	requests++; bus();				/* (the stick goes on while the driver holds the lock) */
	if (mark >= 0) { if ((in || reg != 0x4e0 || len != 1) && unmarked++ < 5) printf("  after %x came %x, not the mark\n", mark, reg); mark = -1; if (!in && reg == 0x4e0) return len; }
	if (len > 4 || !len) { FAULT("control request for %u bytes at %x", len, reg); return -EPIPE; }
	rtw_os_delay_us(100);
	if (in) {
		if (reg == 0xff && len == 1) v = speed == 3 ? 0x20 : 0;
		else if ((reg & ~3) == 0xc4) v = pad_ctrl >> (reg & 3) * 8;
		else v = host_mmio_read(host_bar + reg, len);
		if (fuse_stuck && reg == 0x30) v &= 0x7fffffff;
		memcpy(buf, &v, len);
	} else {
		memcpy(&v, buf, len);
		if ((reg & ~3) == 0xc4) {
			u32 m = (~0u >> (32 - 8 * len)) << (reg & 3) * 8;
			pad_ctrl = (pad_ctrl & ~m) | (v << (reg & 3) * 8 & m);
			if (pad_ctrl >> 17 & 1) moved++;
		} else host_mmio_write(host_bar + reg, len, v);
	}
	if (always) mark = reg;
	return len;
}
void *rtw_os_usb_buffer(void *os, int pipe, int i)
{
	struct slot *s = &slots[pipe][i];
	u32 n = pipe ? RTW_USB_BYTES_OUT : RTW_USB_BYTES_IN + RTW_USB_BYTES_AFTER;
	if (!s->mem) { s->mem = malloc(n); memset(s->mem, 0, n); }	/* (exactly so much: the sanitizer sees every byte too far) */
	return s->mem;
}
int rtw_os_usb_submit(void *os, int pipe, int i, u32 len)
{
	struct slot *s = &slots[pipe][i];
	rtw_os_usb_buffer(os, pipe, i);
	if (!host_locked() || s->busy || !len || len > (pipe ? RTW_USB_BYTES_OUT : RTW_USB_BYTES_IN)) FAULT("pipe %d: slot %d, %u bytes", pipe, i, len);
	if (eps[pipe].dirty) FAULT("pipe %d: a transfer after an abort, without clearing", pipe);
	if (absent) return -ENODEV;
	*s = (struct slot){ .busy = true, .ret = -EINPROGRESS, .room = len, .mem = s->mem, .nr = ++given, .zlp = pipe && len % 512 == 0 };
	return 0;
}
int rtw_os_usb_done(void *os, int pipe, int i, u32 *len) { *len = slots[pipe][i].len; return slots[pipe][i].ret; }
static void end(int pipe, int i, int ret, u32 len)
{
	slots[pipe][i].busy = false; slots[pipe][i].ret = ret; slots[pipe][i].len = len;
	host_kicked = 1;
}
void rtw_os_usb_abort(void *os, int pipe)
{
	for (int i = 0; i < RTW_USB_SLOTS_IN; i++) if (slots[pipe][i].busy) end(pipe, i, -ECANCELED, 0);
	eps[pipe].dirty = true; eps[pipe].next = 0;
}
int rtw_os_usb_clear(void *os, int pipe)
{
	if (absent) return -ENODEV;
	if (mute) return -ETIMEDOUT;
	rtw_os_usb_abort(os, pipe);
	eps[pipe].dirty = false; eps[pipe].stalled = again && !pipe; eps[pipe].clears++;
	return 0;
}

static void took(const u8 *d, const u8 *p, u32 len)		/* one frame, page or command */
{
	u32 w[10], at = nsent % 2048, q; u16 sum = 0;
	static const u8 tid[8] = { 1, 0, 0, 1, 2, 2, 3, 3 };
	memcpy(w, d, 40);
	for (int i = 0; i < (C->id == 0xc822 ? 24 : 16); i++) sum ^= get_unaligned_le16(d + 2 * i);
	if (sum) FAULT("a descriptor with a wrong checksum");
	q = w[1] >> 8 & 0x1f;
	if (q == 0x10) {
		u32 page = (R16(0x204) & 0xfff) * 128;
		if (page + 48 + len > sizeof txbuf) { FAULT("%u bytes to page %x", len, page / 128); return; }
		memcpy(txbuf + page, d, 48 + len); n.pages++;
		if (fw_fault != 3) R16(0x204) |= 0x8000;
		return;
	}
	if (!running) { FAULT("a frame without firmware"); return; }
	if (q == 0x13) {
		n.h2c++;
		if (len >= 8 && p[0] == 1 && p[1] == 0xff && p[2] == 0x19) fw_scan(p, len);
		if (len >= 8 && p[0] == 1 && p[1] == 0xff && p[2] == 0xe && !hung) R(C->rf[0] + 4 * 8) = 0xabcde;
		return;
	}
	if (len > sizeof sent[0].d || (q > 7 && q != 0x12 && q != 0x11)) { FAULT("queue %u: %u bytes", q, len); return; }
	sent[at].q = q < 8 ? tid[q] : 4; sent[at].len = len; sent[at].rpt = w[2] >> 19 & 1;
	memcpy(sent[at].d, p, len); memcpy(sent[at].w, w, 40);
	nsent++; n.frames++;
	if (sent[at].rpt) rep[nrep++ % 256] = (u8)w[6];
}
static void taken(struct slot *s)
{
	u32 at = 0, k = 0, together = 0;
	if (!on) { unpowered++; FAULT("a transfer of %u bytes, and the stick has no power", s->room); return; }
	for (; at + 48 <= s->room; k++) {
		const u8 *d = s->mem + at; u32 w0 = get_unaligned_le32(d), len = w0 & 0xffff, off = (w0 >> 16 & 0xff);
		if (!k) together = d[31];
		if (!off) off = 48;				/* (commands leave it at 0) */
		off += (d[7] & 0x1f) * 8;
		if (off != 48 || at + off + len > s->room) { FAULT("frame %u at %u of %u: %08x", k, at, s->room, w0); return; }
		took(d, d + off, len);
		at += off + len;
		if (at < s->room) at = (at + 7) & ~7u;
	}
	if (at != s->room || k != (together ? together : 1) || k > 3) FAULT("%u frames in %u of %u bytes, said were %u", k, at, s->room, together);
	aggregated += k > 1;
}
static bool stops(int pipe)
{
	struct ep *e = &eps[pipe];
	if (e->stall && !--e->stall) { e->stalled = true; }
	return e->stalled;
}
static void bus(void)						/* with the lock */
{
	for (int pipe = 1; pipe < 4; pipe++) {
		struct ep *e = &eps[pipe]; struct slot *s;
		if (absent) { for (int i = 0; i < RTW_USB_SLOTS_OUT; i++) if (slots[pipe][i].busy) end(pipe, i, -ENODEV, 0); continue; }
		if (((lose || stuck) && running) || e->held || mute) continue;
		for (;;) {					/* in the order they were given */
			int i = -1;
			for (int k = 0; k < RTW_USB_SLOTS_OUT; k++) if (slots[pipe][k].busy && (i < 0 || slots[pipe][k].nr < slots[pipe][i].nr)) i = k;
			if (i < 0) break;
			s = &slots[pipe][i];
			if (stops(pipe)) { end(pipe, i, e->with, 0); continue; }
			e->got++; taken(s); end(pipe, i, 0, s->room);
		}
	}
	card_report();
	struct ep *e = &eps[0]; struct slot *s = &slots[0][e->next];
	if (absent || e->stalled) { for (int i = 0; i < RTW_USB_SLOTS_IN; i++) if (slots[0][i].busy) end(0, i, absent ? -ENODEV : e->with, 0); return; }
	if (!s->busy || fin == fout || mute) return;
	if (stops(0)) return;
	u32 at = 0, k = 0, want = 1 + rnd() % 8;
	for (; k < want && fin != fout; k++, fout++) {
		u32 start = (at + 7) & ~7u;
		if (start + fifo[fout % 64].len > 24000) break;
		memset(s->mem + at, 0xee, start - at);
		memcpy(s->mem + start, fifo[fout % 64].b, fifo[fout % 64].len);
		at = start + fifo[fout % 64].len;
	}
	if (garbage) {
		at = rnd() % 4 ? 1 + rnd() % (rnd() % 2 ? 64 : 20000) : 32768;
		for (u32 i = 0; i < at; i++) s->mem[i] = rnd() >> 8;
		if (rnd() % 2) { s->mem[1] &= 0x01; s->mem[3] = 4; }		/* some with a length that could be */
		if (rnd() % 4 == 0) s->mem[11] |= 0x10;				/* or as a message of the firmware */
	}
	if (liar) {					/* three long frames that are there, and a fourth that says it goes on behind the end */
		memset(s->mem, 0, at = 32760);
		for (u32 i = 0; i < 4; i++) put_unaligned_le32(10000, s->mem + i * 10024);
	}
	if (k > most_together) most_together = k;
	e->got++; end(0, e->next, 0, at);
	e->next = (e->next + 1) % RTW_USB_SLOTS_IN;
}
static bool stick_rx(const u32 w[4], const void *p, u32 len)
{
	if (!on || !(R(0x100) & 2) || fin - fout >= 64 || 24 + len > sizeof fifo[0].b) return false;
	memset(fifo[fin % 64].b, 0, 24); memcpy(fifo[fin % 64].b, w, 16);
	memcpy(fifo[fin % 64].b + 24, p, len); fifo[fin % 64].len = 24 + len;
	fin++;
	return true;
}
static void *bus_main(void *x)
{
	for (;;) { rtw_os_lock(); if (!on) fin = fout; bus(); rtw_os_unlock(); usleep(10); }
	return x;
}

/* ---- the tests ---- */
static u64 most_ns;
#define TIMED(call) ({ u64 t0_ = rtw_os_now_ns(); __typeof__(call) r_ = (call); most_ns = rtw_os_now_ns() - t0_; r_; })
#define WITHIN(s) do { checks++; if (most_ns > (s) * NSEC_PER_SEC) { bad++; printf("FAIL %s:%d: took %u ms\n", __func__, __LINE__, (u32)(most_ns / NSEC_PER_MSEC)); } } while (0)
static bool only(const char *what) { const char *o = getenv("ONLY"); if (o && strcmp(o, what)) return false; printf(" %s\n", what); return true; }
static void quiet_end(void) { rtw_sta_leave(3); rtw_sta_stop(); lose = stuck = false; }

static bool connect(void)
{
	static const u8 key[16] = { 7, 7, 1, 2, 3 }, gtk[16] = { 9 }, rsc[6] = { 0 };
	struct rtw_sta_bss b = { .channel = 36, .beacon_int = 100, .capability = 1, .ies = beacon + 36, .ies_len = 36 };
	bool ok;
	memcpy(b.bssid, ap, 6);
	rtw_os_lock();
	struct sk_buff *s = dev_alloc_skb(500);
	skb_put_data(s, beacon, sizeof beacon); skb_put_zero(s, 4);
	memset(IEEE80211_SKB_RXCB(s), 0, sizeof(struct ieee80211_rx_status)); IEEE80211_SKB_RXCB(s)->freq = 5180; IEEE80211_SKB_RXCB(s)->band = 1;
	ieee80211_rx_napi(S.hw, NULL, s, NULL);
	rtw_os_unlock();
	ok = rtw_sta_join(&b) == 0 && rtw_sta_authenticated() == 0 && rtw_sta_associated(1, b.ies, b.ies_len) == 0 && rtw_sta_set_key(1, 0, key, NULL) == 0
	  && rtw_sta_set_key(0, 1, gtk, rsc) == 0 && rtw_sta_authorize() == 0;
	OK(ok);
	return ok;
}
static u32 more_frames(u32 count)				/* they come in; how many arrived */
{
	static u32 i;
	static const u8 key[16] = { 7, 7, 1, 2, 3 };
	u8 f[1640] = { 0x88, 0x42, 0, 0, 0x00, 0xe0, 0x4c, 0x12, 0x34, 0x56, 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 9 };
	memcpy(f + 34, "\xaa\xaa\x03\0\0\0\x08\0", 8);
	OK(rtw_sta_set_key(1, 0, key, NULL) == 0);
	u32 had = rx_got; rx_wrong = 0; i = 0;
	for (u32 full = 0; i < count && full < 20000; ) {
		u32 len = 4 + i % 1500;
		put_unaligned_le16((u16)(i << 4), f + 22); f[26] = (u8)(i + 1); f[27] = (u8)((i + 1) >> 8); f[29] = 0x20; put_unaligned_le32(0, f + 30);
		put_unaligned_le32(i, f + 42); for (u32 b = 4; b < len; b++) f[42 + b] = (u8)(i * 7 + b);
		rtw_os_lock(); bool in = card_rx(4u << 20, 0, 0, 4, f, 42 + len + 8 + 4); rtw_os_unlock();
		if (in) i++, full = 0; else { usleep(100); full++; rtw_os_lock(); rtw_os_delay_us(100); rtw_os_unlock(); }
	}
	for (int k = 0; k < 3000 && rx_got < had + count; k++) usleep(100);
	return rx_got - had;
}
static bool sends(void)						/* does a frame still go out? */
{
	u8 eth[60] = { 2, 0, 0, 0, 0, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0, 0x45 };
	u32 from = nsent;
	for (int i = 0; i < 20000 && nsent - from < 5; i++) { if (i < 50) rtw_sta_tx(eth, 60); rtw_os_lock(); rtw_os_delay_us(1000); rtw_os_unlock(); usleep(50); }
	return nsent - from >= 5;
}
static void traffic(void)
{
	if (rtw_sta_start(NULL)) { OK(!"start"); return; }
	test_scan(false);
	if (!connect()) return;
	test_transmit(); OK(aggregated > 100);
	test_scan(true);
	rx_next = 0; OK(more_frames(1200) == 1200 && !rx_wrong); OK(most_together > 3);
	printf("  %u transfers with several frames out, %u frames at once in, %u requests\n", aggregated, most_together, requests);
	quiet_end();
	OK(!unmarked && !unpowered);
}
/* an endpoint stops: it is cleared and everything goes on, whichever it is and whatever the error */
static void stalls(void)
{
	static const int errors[] = { -EPIPE, -75, -EIO, -ETIMEDOUT };
	OK(rtw_sta_start(NULL) == 0); if (!connect()) return;
	host_quiet = 1;
	for (u32 k = 0; k < ARRAY_SIZE(errors); k++) {
		u32 c = eps[0].clears;
		rtw_os_lock(); eps[0].with = errors[k]; eps[0].stall = 3; rtw_os_unlock();
		rx_next = 0; u32 got = more_frames(300);
		OK(eps[0].clears > c); OK(got >= 250);
		if (got < 250) printf("  error %d: %u of 300 frames came\n", errors[k], got);
		rx_next = 0; OK(more_frames(100) == 100 && !rx_wrong);
		for (int pipe = 1; pipe < 4; pipe++) {
			rtw_os_lock(); c = eps[pipe].clears; eps[pipe].with = errors[k]; eps[pipe].stall = 1; rtw_os_unlock();
			OK(sends()); OK(sends());
			if (eps[pipe].clears == c) eps[pipe].stall = 0;	/* (not used by these frames) */
		}
		OK(eps[1].clears + eps[2].clears + eps[3].clears > 0);
	}
	/* one that stops again and again: the card starts anew */
	died = 0;
	rtw_os_lock(); again = eps[0].stalled = true; rtw_os_unlock();
	for (int i = 0; i < 40 && !died; i++) a_second();
	OK(died == 1); again = eps[0].stalled = false;
	host_quiet = 0;
	quiet_end();
	OK(rtw_sta_start(NULL) == 0); if (connect()) OK(sends()); quiet_end();
}
/* it answers no request: neither switching off nor starting may take long, and afterwards it works again */
static void silence(void)
{
	OK(rtw_sta_start(NULL) == 0); if (!connect()) return;
	died = 0; mute = 1; OK(sends()); OK(!died); died = 0;		/* one lost request is asked again */
	host_quiet = 1;
	rtw_os_lock(); mute = -1; rtw_os_unlock();
	for (int i = 0; i < 40 && !died; i++) a_second();
	OK(died == 1); died = 0;
	(void)TIMED((rtw_sta_leave(3), rtw_sta_stop(), 0)); WITHIN(4);
	OK(TIMED(rtw_sta_start(NULL)) < 0); WITHIN(4);
	rtw_sta_stop();
	mute = 0;
	OK(rtw_sta_start(NULL) == 0); if (connect()) OK(sends());
	/* and with frames under way that it does not take */
	rtw_os_lock(); lose = true; rtw_os_unlock();
	u8 eth[60] = { 2, 0, 0, 0, 0, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0, 0x45 };
	for (int i = 0; i < 100; i++) rtw_sta_tx(eth, 60);
	usleep(2000);
	(void)TIMED((rtw_sta_leave(3), rtw_sta_stop(), 0)); WITHIN(4);
	lose = false; usleep(5000); OK(!unpowered);
	host_quiet = 0;
	OK(rtw_sta_start(NULL) == 0); if (connect()) OK(sends()); quiet_end();
}
static void frames_stay(void)
{
	OK(rtw_sta_start(NULL) == 0); if (!connect()) return;
	died = 0; (void)TIMED((test_stuck(), 0)); WITHIN(12); died = 0;	/* (without the look at the transfers: 13 s, by way of the firmware) */
	quiet_end();
	OK(rtw_sta_start(NULL) == 0); if (connect()) OK(sends()); quiet_end();
}
static void odd_bytes(void)
{
	OK(rtw_sta_start(NULL) == 0); if (!connect()) return;
	static const u8 f[40] = { 0x80 };
	host_quiet = 1; garbage = true;
	for (int i = 0; i < 3000; i++) { rtw_os_lock(); card_rx(0, 0, 0, 0, f, sizeof f); rtw_os_unlock(); usleep(30); }
	garbage = false; liar = true;
	for (int i = 0; i < 20; i++) { rtw_os_lock(); card_rx(0, 0, 0, 0, f, sizeof f); rtw_os_unlock(); usleep(300); }
	liar = false; usleep(2000); host_quiet = 0;
	quiet_end();
	OK(rtw_sta_start(NULL) == 0); if (connect()) { OK(sends()); rx_next = 0; OK(more_frames(200) == 200 && !rx_wrong); } quiet_end();
}
static void pulled(void)
{
	OK(rtw_sta_start(NULL) == 0); if (!connect()) return;
	u8 eth[60] = { 2, 0, 0, 0, 0, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0, 0x45 };
	for (int i = 0; i < 100; i++) rtw_sta_tx(eth, 60);
	host_quiet = 1;
	rtw_os_lock(); absent = true; asked_gone = 0; rtw_os_unlock();
	for (int i = 0; i < 100; i++) rtw_sta_tx(eth, 60);
	usleep(3000);
	(void)TIMED((rtw_sta_leave(3), rtw_sta_stop(), rtw_sta_remove(), 0)); WITHIN(4);
	OK(asked_gone <= 1);						/* one answer "gone" is enough */
	gone(__LINE__); asked_gone = 0;
	OK(TIMED(probe()) < 0); WITHIN(2); gone(__LINE__);
	OK(asked_gone <= 1);
	host_quiet = 0; absent = false; on = false; memset(eps, 0, sizeof eps); mark = -1;
	OK(probe() == 0);
}
static void fuses(void)
{
	rtw_sta_remove(); gone(__LINE__);
	fuse_stuck = true; host_quiet = 1;
	OK(TIMED(probe()) < 0); WITHIN(2); gone(__LINE__);
	fuse_stuck = false; host_quiet = 0;
	OK(probe() == 0);
}
/* the signal comes from the 32 bytes before a frame: their first number says which form they have, the rate doesn't */
static void levels(void)
{
	static const struct { u8 rate, form, a, b; int dbm; } t[] = {
		{ 0, 0, 70, 0, -40 }, { 1, 0, 62, 0, -48 }, { 2, 0, 43, 0, -67 }, { 3, 0, 20, 99, -90 },	/* 1, 2, 5.5, 11 Mbit/s: one antenna */
		{ 4, 1, 58, 40, -52 }, { 4, 1, 40, 58, -52 }, { 11, 1, 30, 30, -80 },
	};
	if (C->id != 0xb822) return;					/* (the others have forms of their own) */
	OK(rtw_sta_start(NULL) == 0);
	for (u32 i = 0; i < ARRAY_SIZE(t); i++) {
		u8 f[32 + sizeof beacon + 4] = { t[i].form, t[i].a, t[i].b };
		memcpy(f + 32, beacon, sizeof beacon);
		u32 seen = mgmt_seen;
		/* (the length in the first word is the frame's alone) */
		rtw_os_lock(); u32 w[4] = { (u32)(sizeof f - 32) | 4u << 16 | 1u << 26, 0, 0, t[i].rate }; bool in = stick_rx(w, f, sizeof f); rtw_os_unlock();
		for (int k = 0; k < 20000 && mgmt_seen == seen; k++) usleep(100);
		OK(in && mgmt_seen == seen + 1); OK(mgmt_signal == t[i].dbm);
		if (mgmt_signal != t[i].dbm) printf("  rate %u, form %u: %d dBm for %d\n", t[i].rate, t[i].form, mgmt_signal, t[i].dbm);
	}
	rtw_sta_stop();
}
/* at a port for USB 3 the stick starts as a USB 2 one and has to be sent there, once */
static void to_usb3(void)
{
	u8 keep[sizeof efuse]; u32 o = 0;
	if (C->id == 0xc821) return;
	rtw_sta_remove(); memcpy(keep, efuse, sizeof keep);
	while (efuse[o] != 0xff) { u8 en = efuse[o + 1]; o += 2; for (int w = 0; w < 4; w++) if (!(en >> w & 1)) o += 2; }
	efuse_put(&o, C->id == 0xc822 ? 4 : 6, (const u8[]){ 0x80 }, 1);
	speed = 2; pad_ctrl = 1u << 20; moved = 0;
	OK(probe() == -EAGAIN); OK(moved); OK((pad_ctrl >> 18 & 3) == 2); gone(__LINE__);
	moved = 0; OK(probe() == 0); OK(!moved); OK(rtw_sta_start(NULL) == 0); if (connect()) OK(sends()); quiet_end();	/* the port has only USB 2 */
	rtw_sta_remove(); speed = 3; pad_ctrl = 1u << 20;	/* (it could move, but is there) */
	OK(probe() == 0); OK(!moved); rtw_sta_remove();
	memcpy(efuse, keep, sizeof keep);
	OK(probe() == 0);
}

int main(void)
{
	unsigned long t; const char *want = getenv("CHIP");
	host_fw_dir = getenv("RTW88_FW"); C = &chips[1];
	for (unsigned i = 0; want && i < ARRAY_SIZE(chips); i++) if (!strcmp(chips[i].name, want)) C = &chips[i];
	if (!host_fw_dir || !C->usb_id || rtw_os_firmware(C->fw, &fwfile, &fwlen)) { printf("rtw88 usb: nothing tested\n"); return 2; }
	usb = true; usb_rx = stick_rx;
	setlinebuf(stdout);
	make_efuse();
	rtw_lnx_start(); host_threads();
	pthread_create(&t, NULL, irq_thread_main, NULL); pthread_create(&t, NULL, bus_main, NULL);
	host_quiet = 1;
	for (fw_fault = 1; fw_fault <= 3; fw_fault++) { OK(TIMED(probe()) < 0); WITHIN(5); gone(__LINE__); }
	fw_fault = 0; host_quiet = 0; memset(&n, 0, sizeof n);
	OK(TIMED(probe()) == 0); WITHIN(5); OK(n.downloads == 1 && n.fw_bytes == fwlen - 64);
	if (!S.hw) { printf("rtw88 %s usb: not found, last word: %s; register %x, %u times\n", C->name, host_last, polled_at, polls); exit(1); }
	printf("  firmware: %u bytes in %u pages, start %u ms\n", n.fw_bytes, n.pages, (u32)(most_ns / NSEC_PER_MSEC));
	{ u8 mac[6]; char fw[32]; unsigned bands; rtw_sta_info(mac, fw, &bands); OK(!memcmp(mac, mymac, 6) && bands == 3); }
	if (only("traffic")) traffic();
	if (only("levels")) levels();
	if (only("stalls")) stalls();
	if (only("silence")) silence();
	if (only("frames_stay")) frames_stay();
	if (only("odd_bytes")) odd_bytes();
	if (only("pulled")) pulled();
	if (only("fuses")) fuses();
	if (only("to_usb3")) to_usb3();
	rtw_sta_remove(); gone(__LINE__);
	OK(!unmarked); OK(!unpowered);
	printf("rtw88 %s usb: %d checks, %d failed, %u complaints of the stick\n", C->name, checks, bad, faults);
	exit(bad || faults);
}
