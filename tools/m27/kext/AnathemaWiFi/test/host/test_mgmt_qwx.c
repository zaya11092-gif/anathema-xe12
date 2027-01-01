/*
 * qwx.c's part in protected management frames: of the frames the firmware hands up, those it could not decrypt, whose MIC was wrong,
 * for which it had no key or which came damaged go no further (QwxBackend.cpp takes the protected bit as "the card has opened it");
 * and the firmware is told of the protection when the network has it, and only then. And what is said of message 4, on both ways a
 * report of a sent frame comes.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/queue.h>
#define PAGE_SIZE 4096
#ifndef TAILQ_FOREACH_SAFE
#define TAILQ_FOREACH_SAFE(v, h, f, t) for ((v) = TAILQ_FIRST(h); (v) && ((t) = TAILQ_NEXT(v, f), 1); (v) = (t))
#endif
#include "../../src/qwx/qwx.c"
#undef printf
#undef free
#undef malloc

static int handed, bad;
static uint32_t length;
static uint8_t first;
void qwx_m_freem(struct mbuf *m) { if (m) { free(m->m_buf); free(m); } }
void qwx_glue_mgmt_rx(void *os, struct mbuf *m, int rssi, uint32_t channel) { handed++; length = m->m_len; first = *mtod(m, uint8_t *); qwx_m_freem(m); }
static int told;
void qwx_glue_tx_watched(void *os) { told++; }
void qwx_os_printf(const char *f, ...) { }
#define T(c, ...) do { if (!(c)) { bad++; printf("FAIL: " __VA_ARGS__); puts(""); } } while (0)

static struct qwx_softc *sc;
/* a farewell of 42 bytes (header, CCMP header, reason, MIC) under STATUS */
static int event(uint32_t status)
{
	struct mbuf *m = calloc(1, sizeof *m);
	uint8_t *p = m->m_buf = m->m_data = calloc(1, 4096);
	struct wmi_mgmt_rx_hdr h = { .channel = 11, .chan_freq = 2462, .buf_len = 42, .status = status };
	uint32_t t = FIELD_PREP(WMI_TLV_TAG, WMI_TAG_MGMT_RX_HDR) | FIELD_PREP(WMI_TLV_LEN, sizeof h);
	int before = handed;
	m->m_size = 4096;
	memcpy(p, &t, 4); memcpy(p + 4, &h, sizeof h); p += 4 + sizeof h;
	t = FIELD_PREP(WMI_TLV_TAG, WMI_TAG_ARRAY_BYTE) | FIELD_PREP(WMI_TLV_LEN, 44);
	memcpy(p, &t, 4); p[4] = 0xc0; p[5] = 0x40;
	m->m_len = m->m_pkthdr.len = 4 + sizeof h + 4 + 44;
	qwx_mgmt_rx_event(sc, m);
	return handed - before;
}
static uint32_t flags(int mfp)
{
	static struct ieee80211_node ni;
	struct peer_assoc_params a;
	struct wmi_peer_assoc_complete_cmd c;
	memset(&a, 0, sizeof a); memset(&c, 0, sizeof c);
	ni.ni_flags = mfp ? IEEE80211_NODE_MFP : 0;
	qwx_peer_assoc_h_crypto(sc, &sc->sc_vif, &ni, &a);
	qwx_wmi_copy_peer_flags(&c, &a, 0);
	return c.peer_flags;
}

/* frame NTH is reported: WAY 0 by the queue manager with REASON, 1 by the firmware with REASON */
static void report(uint32_t nth, int way, uint32_t reason, uint32_t id)
{
	static struct qwx_tx_data data[4];
	struct dp_tx_ring *r = &sc->dp.tx_ring[0];
	sc->hw_params.tx_ring_size = 4;
	r->data = data; r->queued = 2;
	if (id < 4) { data[id].m = calloc(1, sizeof(struct mbuf)); data[id].nth = nth; data[id].map = calloc(1, sizeof *data[id].map); }
	if (way) {
		uint32_t d[16] = { 0 };
		struct htt_tx_wbm_completion *c = (void *)((uint8_t *)d + HTT_TX_WBM_COMP_STATUS_OFFSET);
		c->info0 = FIELD_PREP(HTT_TX_WBM_COMP_INFO0_STATUS, reason);
		qwx_dp_tx_process_htt_tx_complete(sc, d, 0, id, r);
	} else {
		struct hal_tx_status ts = { .buf_rel_source = HAL_WBM_REL_SRC_MODULE_TQM, .status = reason };
		qwx_dp_tx_complete_msdu(sc, r, id, &ts);
	}
	if (id < 4) T(!data[id].m, "the frame is still there");
}
static void reports(void)
{
	static const struct { int way; uint32_t reason; int want; } all[] = { { 0, HAL_WBM_TQM_REL_REASON_FRAME_ACKED, 1 }, { 0, 1, -1 }, { 0, 2, -1 }, { 0, 3, -1 },
	    { 1, HAL_WBM_REL_HTT_TX_COMP_STATUS_OK, 1 }, { 1, HAL_WBM_REL_HTT_TX_COMP_STATUS_DROP, -1 }, { 1, HAL_WBM_REL_HTT_TX_COMP_STATUS_TTL, -1 } };
	for (unsigned i = 0; i < sizeof all / sizeof *all; i++) {
		const int way = all[i].way, was = told;
		sc->sc_tx_watched = 10 + i; sc->sc_tx_watch = 0;       /* qwx_card_tx_watch() */
		report(9 + i, way, way ? HAL_WBM_REL_HTT_TX_COMP_STATUS_OK : HAL_WBM_TQM_REL_REASON_FRAME_ACKED, 1);
		T(!sc->sc_tx_watch && told == was, "report %u: another frame's is taken for it", i);
		report(10 + i, way, all[i].reason, 2);
		T(sc->sc_tx_watch == all[i].want && told == was + 1, "report %u: %d, not %d", i, sc->sc_tx_watch, all[i].want);
	}
	sc->sc_tx_watched = 0; sc->sc_tx_watch = 0;
	report(0, 1, HAL_WBM_REL_HTT_TX_COMP_STATUS_OK, 0xfffff);       /* a place there isn't */
	T(!sc->sc_tx_watch, "a frame there isn't was reported");
}

int main(void)
{
	sc = calloc(1, sizeof *sc);
	T(event(0) == 1 && length == 42 && first == 0xc0, "a good frame: %d handed on, %u bytes, %02x", handed, length, first);
	static const struct { uint32_t s; const char *what; } no[] = { { 0x01, "damaged" }, { 0x08, "not decrypted" }, { 0x10, "with a wrong MIC" },
	    { 0x20, "without a key" }, { 0x18, "not decrypted, with a wrong MIC" } };
	for (unsigned i = 0; i < sizeof no / sizeof *no; i++)
		T(event(no[i].s) == 0, "a frame %s was handed on", no[i].what);
	T(event(0) == 1, "a good one afterwards");
	T(flags(1) & 0x08000000, "the firmware is not told of the protection");
	T(!(flags(0) & 0x08000000), "it is told of a protection there is not");
	reports();
	printf("test_mgmt_qwx: %d failed\n", bad);
	return bad != 0;
}
