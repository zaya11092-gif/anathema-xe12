/*
 * A Qualcomm card that is first seen when macOS has no large piece of memory left: every request over a limit is refused, for good.
 * The card must start all the same, with the whole firmware image where its table says (-DIMAGE: through if_qwx_pci.c itself)
 * and every link descriptor in a bank of its own (without: through qwx.c itself), start again, and leave nothing behind.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/queue.h>
#include <unistd.h>
#define PAGE_SIZE 4096
#ifndef TAILQ_FOREACH_SAFE
#define TAILQ_FOREACH_SAFE(v, h, f, t) for ((v) = TAILQ_FIRST(h); (v) && ((t) = TAILQ_NEXT(v, f), 1); (v) = (t))
#endif
#ifdef IMAGE
#include "../../src/qwx/if_qwx_pci.c"
#else
#include "../../src/qwx/qwx.c"
#endif
#undef printf
#undef free
#undef malloc

static size_t limit, largest; static long live, asked, refuse; static int bad, checks; static bool room;
#define T(c, ...) do { checks++; if (!(c)) { bad++; printf("FAIL pieces, limit %zu, request %ld: ", limit, refuse); printf(__VA_ARGS__); puts(""); } } while (0)
void qwx_os_printf(const char *f, ...) { }
void qwx_os_pool_lock(void) { }
void qwx_os_pool_unlock(void) { }
uint64_t qwx_os_uptime_ns(void) { return 1000000000; }
void qwx_os_timer_kick(void *c, uint64_t ms) { }
void *qwx_os_malloc(size_t n, int zero) { live++; return calloc(1, n); }
void qwx_os_free(void *p, size_t n) { if (p) { live--; free(p); } }
static struct qwx_dmamem *all[256];
static bool ours(uint64_t pa, size_t n) { for (int i = 0; i < 256; i++) if (all[i] && pa >= (uintptr_t)all[i]->kva && pa + n <= (uintptr_t)all[i]->kva + all[i]->size) return true; return false; }
/* the card's addresses are ours here, all 64 bits of them where the chip code takes them */
struct qwx_dmamem *qwx_dmamem_alloc(bus_dma_tag_t t, bus_size_t size, bus_size_t align)
{
	if (++asked == refuse || (limit && size > limit)) return NULL;
	if (size > largest) largest = size;
	struct qwx_dmamem *m = calloc(1, sizeof *m); m->map = &m->map_storage; m->size = size;
	m->handle = aligned_alloc(4096, (size + 8191) & ~4095ul); m->kva = m->handle; memset(m->kva, 0, size);
	m->map->dm_segs[0].ds_addr = (uintptr_t)m->kva; live++;
	for (int i = 0; i < 256; i++) if (!all[i]) { all[i] = m; break; }
	return m;
}
void qwx_dmamem_free(bus_dma_tag_t t, struct qwx_dmamem *m) { if (!m) return; for (int i = 0; i < 256; i++) if (all[i] == m) all[i] = NULL; live--; free(m->handle); free(m); }
bool qwx_os_dma_room(size_t n) { return room; }

void qwx_os_wakeup(void *chan) { }

#ifdef IMAGE
void qwx_os_delay(uint32_t us) { }
uint32_t qwx_os_random(void) { return 5; }
void qwx_detach(struct qwx_softc *s) { }
void qwx_ce_free_pipes(struct qwx_softc *s) { }
void qwx_vif_free(struct qwx_softc *s) { }
void qwx_hal_free_cont_rdp(struct qwx_softc *s) { }
void qwx_hal_free_cont_wrp(struct qwx_softc *s) { }
static struct qwx_pci_softc *psc;
static uint32_t regs[0x8000];
static uint8_t image[4988928], card[sizeof image];
static size_t took; static uint32_t entries, biggest; static bool gone; static uint64_t sbl;
static uint32_t *at(uint32_t off) { return &regs[off / 4]; }
/* the card: when the driver waits it fetches the boot loader from its one address, or the image by the table */
int qwx_os_tsleep(void *o, void *chan, const char *w, uint64_t ns)
{
	if (gone) return EWOULDBLOCK;
	if (chan == &psc->bhi_ee) {
		sbl = (uint64_t)*at(psc->bhi_off + MHI_BHI_IMGADDR_HIGH) << 32 | *at(psc->bhi_off + MHI_BHI_IMGADDR_LOW);
		T(*at(psc->bhi_off + MHI_BHI_IMGSIZE) == 524288 && !memcmp((void *)sbl, image, 524288), "the boot loader isn't at its address");
		*at(psc->bhi_off + MHI_BHI_STATUS) = (uint32_t)MHI_BHI_STATUS_SUCCESS << MHI_BHI_STATUS_SHFT;
		return 0;
	}
	struct qwx_dma_vec_entry *v = (void *)((uint64_t)*at(psc->bhie_off + MHI_BHIE_TXVECADDR_HIGH_OFFS) << 32 | *at(psc->bhie_off + MHI_BHIE_TXVECADDR_LOW_OFFS));
	entries = *at(psc->bhie_off + MHI_BHIE_TXVECSIZE_OFFS) / sizeof *v; took = biggest = 0; memset(card, 0, sizeof card);
	for (uint32_t i = 0; i < entries; i++) {
		if (!v[i].size || took + v[i].size > sizeof card || !ours(v[i].paddr, v[i].size)) { T(0, "entry %u of the table: %llu bytes after %zu, not all in one piece of ours", i, (unsigned long long)v[i].size, took); break; }
		memcpy(card + took, (void *)v[i].paddr, v[i].size); took += v[i].size; if (v[i].size > biggest) biggest = v[i].size;
	}
	*at(psc->bhie_off + MHI_BHIE_TXVECSTATUS_OFFS) = (uint32_t)MHI_BHIE_TXVECSTATUS_STATUS_XFER_COMPL << MHI_BHIE_TXVECSTATUS_STATUS_SHFT;
	return 0;
}
static int load(size_t len)
{
	memset(regs, 0, sizeof regs); *at(MHI_BHI_OFFSET) = 0; psc->bhi_off = 0x1000; psc->bhie_off = 0x2000; psc->bhi_ee = 0;
	took = 0; int r = qwx_mhi_fw_load_bhi(psc, image, 524288);
	if (!r) r = qwx_mhi_fw_load_bhie(psc, image, len);
	if (!r) T(took == len && !memcmp(card, image, len), "the card got %zu of %zu bytes, or others", took, len);
	return r;
}
static void begin(void) { psc = calloc(1, sizeof *psc); live++; psc->sc_regs = (void *)regs; psc->sc_mapsize = sizeof regs; }
static void end(void) { qwx_card_detach(&psc->sc_sc); T(live == 0, "%ld pieces left behind", live); live = 0; }

int main(void)
{
	alarm(120);
	for (size_t i = 0; i < sizeof image; i++) image[i] = (i * 2654435761u) >> 13;
	/* 512 KB is the least: the boot loader has one address */
	limit = 524288; largest = 0; begin();
	T(!load(sizeof image), "not started"); T(entries == 10 && biggest == 524288, "%u entries, the largest %u", entries, biggest);
	uint64_t was = sbl; asked = 0;
	for (int i = 0; i < 5; i++) T(!load(sizeof image), "start %d failed", i + 2);
	T(asked == 0 && sbl == was, "%ld requests by the next five starts", asked);
	T(!load(700000) && entries == 2, "a shorter image: %u entries", entries);
	T(!load(sizeof image), "and the long one again");
	end();
	/* a longer image than last time */
	begin(); T(!load(700000) && !load(sizeof image), "a longer image"); end();
	/* no limit: no larger pieces than ath11k's */
	limit = 0; largest = 0; begin(); T(!load(sizeof image) && largest == 524288 && entries == 10, "%u entries, %zu asked", entries, largest); end();
	/* the boot loader is there, and then macOS has only smaller pieces */
	for (size_t l = 262144; l >= 65536; l /= 2) {
		limit = 0; begin(); load(524288); limit = l;
		T(!load(sizeof image), "not started"); T(biggest == l, "the largest entry %u", biggest); T(!load(sizeof image), "not started again"); end();
	}
	limit = 0; begin(); load(524288); limit = 32768;
	T(load(sizeof image), "started without its image"); limit = 0; T(!load(sizeof image), "not started once there was memory"); end();
	/* a card that doesn't answer, then one that does */
	limit = 524288; begin(); gone = true; T(load(sizeof image), "no answer taken for a start"); gone = false; T(!load(sizeof image), "not started after no answer"); end();
	/* each request refused once: smaller pieces or no start, and the next start has all */
	for (refuse = 1; refuse < 40; refuse++) {
		limit = 524288; asked = 0; begin(); load(sizeof image); long all = asked; long k = refuse; refuse = 0;
		T(!load(sizeof image), "not started after request %ld was refused", k); end(); refuse = k; if (all < k) break;
	}
	T(refuse == 13, "%ld requests in a start", refuse - 1); refuse = 0;
	/* the crash dump: only out of the card's own memory */
	limit = 0; begin(); load(1000000); asked = 0; room = false; qwx_rddm_prepare(psc);
	T(!asked && !psc->rddm_data && !*at(psc->bhie_off + MHI_BHIE_RXVECSIZE_OFFS), "the crash dump took from the last memory");
	room = true; qwx_rddm_prepare(psc); T(psc->rddm_data && *at(psc->bhie_off + MHI_BHIE_RXVECSIZE_OFFS), "no crash dump with room for one"); end();
	printf("test_pieces_qwx image: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
#else
void qwx_timeout_set(struct qwx_softc *s, struct timeout *t, void (*fn)(void *), void *arg) { }
void qwx_timeout_add_msec(struct timeout *t, uint64_t ms) { }
void qwx_m_freem(struct mbuf *m) { }
static uint32_t rd(struct qwx_softc *sc, uint32_t a) { return 0; }
static void wr(struct qwx_softc *sc, uint32_t a, uint32_t v) { }
static int vec(struct qwx_softc *sc, char *u, int *n, uint32_t *d, uint32_t *b) { return ENODEV; }
static struct qwx_softc *sc;
static int take(void) { return qwx_hal_alloc_cont_rdp(sc) || qwx_hal_alloc_cont_wrp(sc) || qwx_hal_srng_init(sc) || qwx_ce_alloc_pipes(sc); }
static void give(void) { qwx_ce_free_pipes(sc); qwx_hal_free_cont_rdp(sc); qwx_hal_free_cont_wrp(sc); }
static int by_place(const void *a, const void *b) { uint64_t x = *(uint64_t *)a, y = *(uint64_t *)b; return x < y ? -1 : x > y; }

/* what the card reads in the ring of link descriptors: every one there is, each once, and the driver finds each by its bank */
static void descriptors(void)
{
	struct hal_srng *r = &sc->hal.srng_list[sc->dp.wbm_idle_ring.ring_id];
	uint32_t n = r->u.src_ring.hp / r->entry_size, wrong = 0; static uint64_t pa[40000];
	T(n == r->ring_size / r->entry_size - 1 && n > 30000, "%u link descriptors of %u", n, r->ring_size / r->entry_size);
	for (uint32_t i = 0; i < n && i < 40000; i++) {
		struct hal_wbm_link_desc *d = (void *)(r->ring_base_vaddr + i * r->entry_size);
		uint32_t bank = FIELD_GET(BUFFER_ADDR_INFO1_SW_COOKIE, d->buf_addr_info.info1);
		uint64_t low = d->buf_addr_info.info0 | (uint64_t)FIELD_GET(BUFFER_ADDR_INFO1_ADDR, d->buf_addr_info.info1) << 32;
		struct dp_link_desc_bank *b = bank < DP_LINK_DESC_BANKS_MAX ? &sc->dp.link_desc_banks[bank] : NULL;
		if (!b || !b->mem) { wrong++; continue; }
		pa[i] = (b->paddr & ~0xffffffffffull) | low;		/* the ring has 40 bits of an address */
		if (qwx_dp_link_desc_va(sc, bank, pa[i]) != (caddr_t)pa[i]) wrong++;
	}
	T(!wrong, "%u link descriptors that the driver doesn't find", wrong);
	qsort(pa, n, sizeof *pa, by_place); wrong = 0;
	for (uint32_t i = 1; i < n; i++) wrong += pa[i] - pa[i - 1] < HAL_LINK_DESC_SIZE;
	T(!wrong, "%u link descriptors on top of others", wrong);
}

int main(void)
{
	alarm(300);
	/* 256 KB is the least: the ring of idle link descriptors, one piece in every driver for these cards */
	static const size_t of[] = { 0, 2097152, 1048576, 524288, 262144 };
	for (unsigned i = 0; i < nitems(of); i++) {
		limit = of[i]; largest = 0;
		sc = calloc(1, sizeof *sc); sc->sc_hw_rev = ATH11K_HW_WCN6855_HW21; sc->num_radios = 1;
		sc->ops.read32 = rd; sc->ops.write32 = wr; sc->ops.get_user_msi_vector = vec;
		T(!qwx_init_hw_params(sc) && !take(), "no card");
		long base = 0;
		for (int k = 0; k < 5; k++) {
			int r = qwx_dp_alloc(sc);
			T(!r, "start %d: %d", k + 1, r);
			if (r) break;
			descriptors();
			struct hal_srng *c = &sc->hal.srng_list[sc->dp.tx_ring[0].tcl_comp_ring.ring_id]; uint32_t n = c->ring_size / c->entry_size;
			T(n >= 4 * sc->hw_params.tx_ring_size && (n == DP_TX_COMP_RING_SIZE) == (!limit || limit >= 2097152), "%u places for reports", n);
			if (!limit) T(largest == 2097152 && sc->dp.link_desc_banks[0].size + sc->dp.link_desc_banks[1].size == 4194304, "other pieces than before with memory enough");
			qwx_dp_free(sc);
			if (!k) base = live; else T(live == base, "%ld pieces left behind by start %d", live - base, k + 1);
		}
		give();
	}
	/* too little for the ring: refused, nothing left behind, and it starts once there is memory */
	limit = 131072; sc = calloc(1, sizeof *sc); sc->sc_hw_rev = ATH11K_HW_WCN6855_HW21; sc->num_radios = 1;
	sc->ops.read32 = rd; sc->ops.write32 = wr; sc->ops.get_user_msi_vector = vec; qwx_init_hw_params(sc); take();
	long base = live; T(qwx_dp_alloc(sc), "started without its ring"); qwx_dp_free(sc); T(live == base, "%ld pieces left behind by a refused start", live - base);
	/* nor when the banks end in the middle */
#ifdef DP_LINK_DESC_BANK_MIN
	struct qwx_dp *dp = &sc->dp; uint32_t n = 0; limit = 65536;
	for (int k = 1; k < 80; k++) {
		asked = 0; refuse = k; base = live; int r = qwx_dp_link_desc_bank_alloc(sc, dp->link_desc_banks, 4194304, &n);
		if (!r) { uint64_t sum = 0; for (uint32_t i = 0; i < n; i++) sum += dp->link_desc_banks[i].size; T(sum == 4194304, "%llu bytes of banks", (unsigned long long)sum); qwx_dp_link_desc_bank_free(sc, dp->link_desc_banks); }
		T(live == base, "%ld banks left behind", live - base);
	}
#endif
	refuse = 0; limit = 0; T(!qwx_dp_alloc(sc), "not started once there was memory"); qwx_dp_free(sc); give();
	printf("test_pieces_qwx rings: %d checks, %d failed\n", checks, bad);
	return bad != 0;
}
#endif
