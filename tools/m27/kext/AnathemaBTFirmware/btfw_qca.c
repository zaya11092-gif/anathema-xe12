/*-
 * Copyright (c) 2013 Adrian Chadd <adrian@freebsd.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer,
 *    without modification.
 * 2. Redistributions in binary form must reproduce at minimum a disclaimer
 *    similar to the "NO WARRANTY" disclaimer below ("Disclaimer") and any
 *    redistribution must be conditioned upon including a substantially
 *    similar Disclaimer requirement for further binary redistribution.
 *
 * NO WARRANTY
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF NONINFRINGEMENT, MERCHANTIBILITY
 * AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE LIABLE FOR SPECIAL, EXEMPLARY,
 * OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
 * IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGES.
 */
/*
 * Qualcomm Atheros AR3012 and what is built alike. The requests, their order and the file names are those of FreeBSD's
 * usr.sbin/bluetooth/ath3kfw (ath3k_hw.c, main.c).
 * The chip takes two files, the patch for its ROM and the settings for its crystal: 20 bytes of each by a control transfer,
 * the rest over the bulk pipe, into memory that is empty again without power. Told to be the finished device it leaves the
 * bus and comes back with a release number above 1.
 * Unlike there: every answer is checked, and asked for until two are the same, since the wrong file for a chip is worse than none.
 *
 * QCA6174 and QCA9377 ("Rome") are asked with the same requests and tell a small number as their ROM (0x200 to 0x302). What
 * they get, and when, is that of Fuchsia's bt-hci-atheros (device.cc, commit 28998e617c60):
 *
 * Copyright 2018 The Fuchsia Authors. All rights reserved.
 * Copyright 2019 The Fuchsia Authors.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *    * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *    * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * They stay on the bus: with both files in, the chip answers HCI commands, and nobody resets it.
 *
 * WCN6855 and WCN785x: the same requests, other heads, a pause after them, and settings that go by the board and by what the
 * chip says of its memory once the patch is in. From a description of what goes over the wire (no code of others); no real one
 * was seen. Whether it answers while it loads is unknown: it is asked, and if it is silent, given time instead.
 */
#include "btfw.h"
#ifdef KERNEL
#include <libkern/libkern.h>
#else
#include <stdio.h>
#endif
#include <string.h>

enum {
	REQ_DOWNLOAD = 1, REQ_STATE = 5, REQ_NORMAL = 7, REQ_VERSION = 9, REQ_FINISH = 10,
	STATE_MODE = 0x3f, STATE_NORMAL = 0x0e, STATE_PATCHED = 0x80, STATE_SETTINGS = 0x40,
	ROME_LAST = 0xffff, ROME_PATCH_HEAD = 28, ROME_SETTINGS_HEAD = 4,
	WCN_PATCH_HEAD = 40, WCN_SETTINGS_HEAD = 4, WCN_SWITCH_MS = 20, WCN_RESTARTS = 0x00130201,
	WCN_HEAD_MS = 5000, WCN_PIECE_MS = 3000, WCN_ASK_MS = 500, WCN_BLIND_MS = 500,
	HEAD = 20, PIECE = 4096, VERSION = 20, VERSION_CLOCK = 12, MS = 1000, LATE_MS = 2000,
};

static int ask(struct btfw *b, uint8_t request, uint8_t *to, uint32_t len)
{
	uint8_t last[VERSION];
	bool have = false;
	for (int i = 0; i < 4; i++) {
		int n = b->ops->setup(b->ctx, 0xc0, request, 0, 0, to, len, b->patience ? b->patience : MS);
		if (n != (int)len) {
			if (n == BTFW_TIMEOUT && !b->patience)
				b->patience = LATE_MS;
			btfw_say(b, "request %u answered with %d instead of %u bytes", request, n, len);
			return -1;
		}
		if (have && !memcmp(last, to, len))
			return 0;
		memcpy(last, to, len);
		have = true;
	}
	btfw_say(b, "request %u: never the same answer twice", request);
	return -1;
}

static int tell(struct btfw *b, uint8_t request)
{
	return b->ops->setup(b->ctx, 0x40, request, 0, 0, 0, 0, MS);
}

static bool is_wcn(uint32_t chip)
{
	return chip == 0x00130100 || chip == 0x00130200 || chip == 0x00130201 || chip == 0x00190200;
}

/* the settings for the memory it tells of, or for the other one; `patch`: that file instead. Is there such a file? */
static bool wcn_name(struct btfw *b, const uint8_t v[VERSION], bool patch, bool other, char to[BTFW_NAME_MAX])
{
	uint32_t memory = btfw_le32(v + 8);
	unsigned board = v[15] == 0x80 ? v[12] * 256u + v[13] : 0;
	bool own = b->chip == 0x00130201 && (board == 0x030a || board == 0x030b);
	bool gf = (memory == 0x400c1200 || memory == 0x400c1211) != other;
	char n[BTFW_NAME_MAX], suffix[8] = "";
	if (board && board != 0xffff && !patch)
		snprintf(suffix, sizeof suffix, "_%04x", board);
	snprintf(n, sizeof n, "%s%s_usb_%08x%s%s.bin", own ? "qca2066-" : "", patch ? "rampatch" : "nvm", (unsigned)b->chip, gf && !patch ? "_gf" : "", suffix);
	snprintf(to, BTFW_NAME_MAX, "%s", btfw_real_name(n));
	return b->ops->known(b->ctx, to);
}

/* macOS's service sends its commands to the interface (type 0x21), we send ours to the device (0x20). An adapter that takes only
 * ours never goes On, and the service notes it down as broken and then uses no USB adapter any more, not even a good one
 * (26C62, 2026-12-30). So it is asked here, and one that refuses stays with us. Only seen with a simulated one: what a real
 * chip does is not known. No answer in time is no refusal */
static bool wcn_hears(struct btfw *b)
{
	uint8_t reset[3] = { 0x03, 0x0c, 0 };
	int n = b->ops->setup(b->ctx, 0x21, 0, 0, 0, reset, sizeof reset, BTFW_CMD_MS);
	if (n < 0 && n != BTFW_TIMEOUT) {
		btfw_say(b, "Qualcomm %08x: refuses commands sent the way macOS does it, not handed over", (unsigned)b->chip);
		return false;
	}
	n = b->ops->event(b->ctx, b->evt, sizeof b->evt, 250);  /* the next reader must not get its answer */
	return n >= 0 || n == BTFW_TIMEOUT;                     /* else it was pulled out */
}

static enum btfw_state wcn_identify(struct btfw *b, const uint8_t v[VERSION], uint8_t state)
{
	const uint8_t both = STATE_PATCHED | STATE_SETTINGS;
	b->stays = b->anew = true;
	/* it may say so though nothing is in, and be mute: then it is asked once more, and a mute one is nobody's adapter */
	if ((state & both) == both) {
		if (!btfw_settle_soon(b))
			return wcn_hears(b) ? BTFW_RUNNING : BTFW_REFUSED;
		if (ask(b, REQ_STATE, &state, 1) || (state & both) == both)
			return BTFW_FAILED;
	}
	bool all = (state & STATE_PATCHED) || wcn_name(b, v, true, false, b->files[b->nfiles++]);
	if (!all)
		btfw_say(b, "Qualcomm %08x: there is no %s", (unsigned)b->chip, b->files[0]);
	/* which settings it wants is only certain once the patch is in: until then both kinds are asked for */
	unsigned have = b->nfiles;
	if (!(state & STATE_SETTINGS))
		for (int other = 0; other < (state & STATE_PATCHED ? 1 : 2); other++)
			b->nfiles += wcn_name(b, v, false, other, b->files[b->nfiles]);
	if (!(state & STATE_SETTINGS) && b->nfiles == have) {
		wcn_name(b, v, false, false, b->files[have]);
		btfw_say(b, "Qualcomm %08x: there is no %s, and others are not for this board", (unsigned)b->chip, b->files[have]);
		all = false;
	}
	if (all)
		return BTFW_NEEDS;
	b->nfiles = 0;
	return BTFW_REFUSED;
}

enum btfw_state btfw_qca_identify(struct btfw *b)
{
	static const uint8_t mhz[] = { 26, 40, 19 };
	uint8_t v[VERSION], state;
	if (b->release > 1)
		return BTFW_RUNNING;
	if (ask(b, REQ_STATE, &state, 1) || ask(b, REQ_VERSION, v, sizeof v))
		return BTFW_FAILED;
	uint8_t clock = v[VERSION_CLOCK] < sizeof mhz ? mhz[v[VERSION_CLOCK]] : 0;
	b->chip = btfw_le32(v);
	b->build = btfw_le32(v + 4);
	if (is_wcn(b->chip))
		return wcn_identify(b, v, state);
	b->stays = b->chip && b->chip <= ROME_LAST;
	if (b->stays) {
		if ((state & (STATE_PATCHED | STATE_SETTINGS)) == (STATE_PATCHED | STATE_SETTINGS))
			return BTFW_RUNNING;
		char n[BTFW_NAME_MAX];
		for (int i = 0; i < 2; i++) {
			snprintf(n, sizeof n, "%s_usb_%08X.bin", i ? "nvm" : "rampatch", (unsigned)b->chip);
			snprintf(b->files[i], BTFW_NAME_MAX, "%s", btfw_real_name(n));
		}
	} else {
		snprintf(b->files[0], BTFW_NAME_MAX, "AthrBT_0x%08x.dfu", (unsigned)b->chip);
		snprintf(b->files[1], BTFW_NAME_MAX, "ramps_0x%08x_%u.dfu", (unsigned)b->chip, clock);
	}
	b->nfiles = 2;
	if (b->ops->known(b->ctx, b->files[0]) && b->ops->known(b->ctx, b->files[1]))
		return BTFW_NEEDS;
	btfw_say(b, "Qualcomm ROM %08x, build %x, %u MHz, state %02x: no firmware for it", (unsigned)b->chip, (unsigned)b->build, clock, state);
	b->nfiles = 0;
	return BTFW_REFUSED;
}

static int send(struct btfw *b, const char *name, const uint8_t *p, size_t len, uint32_t first)
{
	uint8_t head[WCN_PATCH_HEAD];
	bool wcn = is_wcn(b->chip);
	memcpy(head, p, first);
	size_t at = first, l = 0;
	int n = b->ops->setup(b->ctx, 0x40, REQ_DOWNLOAD, 0, 0, head, first, wcn ? WCN_HEAD_MS : MS);
	if (wcn)
		b->ops->sleep(b->ctx, WCN_SWITCH_MS);   /* its bulk pipe turns from data to firmware */
	if (n == (int)first)
		do {
			l = len - at < PIECE ? len - at : PIECE;
			n = b->ops->bulk_out(b->ctx, p + at, (uint32_t)l, wcn ? WCN_PIECE_MS : MS);
			at += l;
		} while (n == (int)l && at < len);
	if (l && n == (int)l)
		return 0;
	btfw_say(b, "%s not taken (%d at %zu)", name, n, at);
	return -1;
}

static int rome_load(struct btfw *b)
{
	const uint8_t *patch, *settings;
	size_t plen, slen;
	uint8_t state;
	if (!b->ops->file(b->ctx, b->files[0], &patch, &plen) || !b->ops->file(b->ctx, b->files[1], &settings, &slen) || plen <= ROME_PATCH_HEAD || slen <= ROME_SETTINGS_HEAD) {
		btfw_say(b, "%s or %s is no firmware", b->files[0], b->files[1]);
		return -1;
	}
	if (ask(b, REQ_STATE, &state, 1))
		return -1;
	if (!(state & STATE_PATCHED) && send(b, b->files[0], patch, plen, ROME_PATCH_HEAD))
		return -1;
	if (!(state & STATE_SETTINGS) && send(b, b->files[1], settings, slen, ROME_SETTINGS_HEAD))
		return -1;
	/* It has no request for "done": that it answers as a controller is the only sign */
	if (btfw_settle(b)) {
		btfw_say(b, "no answer to a reset after %s", b->files[1]);
		return -1;
	}
	return 0;
}

/* the file is out: waits until the chip says it has it. If it says no, or nothing at all, the next step has to show it: a
 * driver that never asks is known to work, so an answer nobody expected must not be the end */
static void wcn_wait(struct btfw *b, const char *name, uint8_t bit, uint32_t rest)
{
	uint64_t end = b->ops->now_ms(b->ctx) + WCN_PIECE_MS;
	uint8_t state = 0;
	for (unsigned mute = 0;;) {
		bool heard = b->ops->setup(b->ctx, 0xc0, REQ_STATE, 0, 0, &state, 1, WCN_ASK_MS) == 1;
		if (heard && state & bit)
			break;
		mute = heard ? 0 : mute + 1;
		if (mute == 3) {
			btfw_say(b, "no answer after %s, it gets time instead", name);
			b->ops->sleep(b->ctx, WCN_BLIND_MS);
			break;
		}
		if (b->ops->now_ms(b->ctx) >= end) {
			btfw_say(b, "state %02x: the chip doesn't say that it took %s", state, name);
			break;
		}
		b->ops->sleep(b->ctx, 5);
	}
	b->ops->sleep(b->ctx, rest);
}

/* a file begins with its kind and its length without these four bytes */
static bool wcn_file(struct btfw *b, const char *name, uint8_t kind, size_t head, const uint8_t **p, size_t *len)
{
	if (b->ops->file(b->ctx, name, p, len) && *len > head && btfw_le32(*p) == (kind | (uint32_t)(*len - 4) << 8))
		return true;
	btfw_say(b, "%s is not there, or no firmware", name);
	return false;
}

static int wcn_load(struct btfw *b)
{
	const uint8_t *p;
	size_t len;
	uint8_t state, v[VERSION];
	char name[BTFW_NAME_MAX];
	b->patience = WCN_HEAD_MS;
	if (ask(b, REQ_STATE, &state, 1) || ask(b, REQ_VERSION, v, sizeof v))
		return -1;
	if (!(state & STATE_PATCHED)) {
		wcn_name(b, v, true, false, name);
		if (!wcn_file(b, name, 1, WCN_PATCH_HEAD, &p, &len))
			return -1;
		uint32_t chip = (uint32_t)btfw_le16(p + 16) << 16 | btfw_le16(p + 18);
		if (chip != b->chip || btfw_le16(p + 20) < btfw_le32(v + 4)) {
			btfw_say(b, "%s is for %08x, version %x; the chip has %x", name, (unsigned)chip, btfw_le16(p + 20), (unsigned)btfw_le32(v + 4));
			return -1;
		}
		if (send(b, name, p, len, WCN_PATCH_HEAD))
			return -1;
		wcn_wait(b, name, STATE_PATCHED, 10);
		if (ask(b, REQ_VERSION, v, sizeof v))
			return -1;
		if (btfw_le32(v) != b->chip) {
			btfw_say(b, "it was %08x and is %08x with its patch", (unsigned)b->chip, (unsigned)btfw_le32(v));
			return -1;
		}
	}
	if (!(state & STATE_SETTINGS)) {
		if (wcn_name(b, v, false, false, name) && !b->ops->file(b->ctx, name, &p, &len)) {
			btfw_say(b, "it wants %s, which isn't there yet", name);
			memcpy(b->files[0], name, sizeof name);
			b->nfiles = 1;
			return BTFW_WAIT;
		}
		if (!wcn_file(b, name, 2, WCN_SETTINGS_HEAD, &p, &len) || send(b, name, p, len, WCN_SETTINGS_HEAD))
			return -1;
		wcn_wait(b, name, STATE_SETTINGS, b->chip >= WCN_RESTARTS ? 100 : 40);
	}
	/* it starts anew by itself, and may need longer for it than others were seen to */
	uint64_t end = b->ops->now_ms(b->ctx) + 5000;
	for (int i = 0; i < 4 && b->ops->now_ms(b->ctx) < end; i++) {
		if (!btfw_settle(b))
			return wcn_hears(b) ? 0 : -1;
		b->ops->sleep(b->ctx, 250);
	}
	btfw_say(b, "no answer to a reset with both files in");
	return -1;
}

int btfw_qca_load(struct btfw *b)
{
	if (is_wcn(b->chip))
		return wcn_load(b);
	if (b->stays)
		return rome_load(b);
	const uint8_t *patch, *settings;
	size_t plen, slen;
	uint8_t state;
	if (!b->ops->file(b->ctx, b->files[0], &patch, &plen) || !b->ops->file(b->ctx, b->files[1], &settings, &slen) || plen <= HEAD + 8 || slen <= HEAD) {
		btfw_say(b, "%s or %s is no firmware", b->files[0], b->files[1]);
		return -1;
	}
	uint32_t rom = btfw_le32(patch + plen - 8), build = btfw_le32(patch + plen - 4);
	if (rom != b->chip) {
		btfw_say(b, "%s is for %08x", b->files[0], (unsigned)rom);
		return -1;
	}
	if (ask(b, REQ_STATE, &state, 1))
		return -1;
	if (!(state & STATE_PATCHED)) {
		if (build <= b->build) {
			btfw_say(b, "the chip's own build %x is not older than build %x of %s", (unsigned)b->build, (unsigned)build, b->files[0]);
			return BTFW_NOT_NEEDED;
		}
		if (send(b, b->files[0], patch, plen, HEAD))
			return -1;
	}
	if (send(b, b->files[1], settings, slen, HEAD))
		return -1;
	/* From here on it has all it needs, and may leave the bus at any time: no answer is no fault any more. If it does not
	 * come back as the finished device, it is asked, and counted, from the beginning. */
	bool ready = false;
	for (int i = 0; !ready && i < 3; i++)
		if (!ask(b, REQ_STATE, &state, 1))
			ready = (state & STATE_MODE) == STATE_NORMAL || tell(b, REQ_NORMAL) >= 0;
	if (!ready) {
		btfw_say(b, "normal mode: no answer");
		return 0;
	}
	if (tell(b, REQ_FINISH) < 0)
		btfw_say(b, "last request: no answer");
	return 0;
}
