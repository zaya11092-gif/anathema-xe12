/*
 * The memory set aside for the Qualcomm card (QwxBackend.cpp) outlives the kext: a load after an unload gets the same piece
 * though there is no second one, only one piece ever exists, and what a card may still write to is not handed on.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#define main lost_main
#include "test_lost_qwx.cpp"
#undef main
static int checks;
#define R(c, ...) do { checks++; if (!(c)) { bad++; printf("FAIL reserve: "); printf(__VA_ARGS__); putchar('\n'); } } while (0)

/* the kext goes and its successor comes with empty variables */
static void unload() { reserve = nullptr; reserveN = 0; poolLock = nullptr; keptDma = nullptr; leftLoose = false; }

int main()
{
	kitQuiet = !getenv("LOUD");
	IOService *pl = IOService::getPlatform();
	const size_t all = kitDmaMax;
	uint64_t pa = 0, first = 0; void *h = nullptr;
	for (int load = 0; load < 6; load++) {
		if (load) kitDmaMax = 65536;                            /* minutes after the start: nothing large is left */
		takeReserve();
		R(reserve, "load %d: no memory", load);
		if (!reserve) break;
		if (!load) first = reserve->pa;
		R(reserve->pa == first && reserve->size == 32u << 20, "load %d: another piece", load);
		uint8_t *va = (uint8_t *)qwx_os_dma_alloc(4988928, 4096, &pa, &h);
		R(va && pa >= first && pa + 4988928 <= first + (32u << 20) && kitDma(pa, 4988928) == va, "load %d: the image has no place", load);
		if (va) { R(!va[0] && !va[4988927], "load %d: the last load's bytes are in it", load); memset(va, 0xa5, 4988928); qwx_os_dma_free(h); }
		R(kitDmaLive == 1, "load %d: %d pieces", load, (int)kitDmaLive);
		FakeClient cl; IOPCIDevice pci; pci.cfg[0] = 0xcb; pci.cfg[1] = 0x17;
		QwxBackend *b = new QwxBackend(nullptr, &pci, &cl);
		delete b;                                               /* the card confirms that it is off the bus */
		R(pl->props.size() == 1, "load %d: the memory isn't left for the next one", load);
		unload();
	}
	/* a card that ran and is taken out of its slot: ones for an answer, and macOS has ended its device */
	takeReserve();
	{
		FakeClient cl; IOPCIDevice pci;
		QwxBackend *b = new QwxBackend(nullptr, &pci, &cl); b->ran = true;
		kitCfg = [](int, UInt16) -> UInt16 { return 0xffff; }; pci.inactive = true;
		delete b; kitCfg = nullptr;
		R(pl->props.size() == 1 && leftLoose, "taken out: %d left, loose %d", (int)pl->props.size(), leftLoose);
		unload();
	}
	/* a card that ran and doesn't confirm */
	takeReserve();
	{
		FakeClient cl; IOPCIDevice pci;
		kitCfg = [](int, UInt16) -> UInt16 { return 0xffff; };
		QwxBackend *b = new QwxBackend(nullptr, &pci, &cl); b->ran = true;
		delete b; kitCfg = nullptr;
		R(pl->props.empty(), "memory a card may write to is handed on");
	}
	/* something else under that name */
	unload(); kitDmaMax = all;
	OSObject *odd = new OSObject; pl->setProperty(kReserveKey, odd);
	takeReserve(); R(reserve && reserve->pa != first, "odd property: no memory of its own"); R(odd->refs == 1, "odd property: %d counts", odd->refs);
	/* room for what is good to have: only in the reserve, and asking takes none of it */
	uint32_t was = reserveN; R(qwx_os_dma_room(0x420000) && reserveN == was, "no room in %zu bytes, or taken by the question", reserve->size);
	R(!qwx_os_dma_room(reserve->size + 1), "room for more than there is");
	DmaMem *r = reserve; reserve = nullptr; R(!qwx_os_dma_room(0x420000), "room without a reserve"); reserve = r;
	/* a card that came too late for a reserve: its large pieces go to the next load, the small ones back, and it never becomes more */
	unload(); pl->removeProperty(kReserveKey);
	const long base = kitDmaLive; uint64_t was0 = 0, was1 = 0;
	auto give = [](bool ran, bool off, bool gone) {
		FakeClient cl; IOPCIDevice pci; pci.cfg[0] = 0xcb; pci.cfg[1] = 0x17; pci.inactive = gone;
		QwxBackend *b = new QwxBackend(nullptr, &pci, &cl); b->ran = ran;
		if (!off) kitCfg = [](int, UInt16) -> UInt16 { return 0xffff; };
		delete b; kitCfg = nullptr;
	};
	for (int load = 0; load < 6; load++) {
		kitDmaMax = load ? 65536 : 600000;
		takeReserve(); R(!reserve, "late %d: a reserve", load);
		uint64_t a0 = 0, a1 = 0, a2 = 0; void *h0 = nullptr, *h1 = nullptr, *h2 = nullptr;
		uint8_t *v = (uint8_t *)qwx_os_dma_alloc(524288, 4096, &a0, &h0);
		qwx_os_dma_alloc(262143, 65536, &a1, &h1); qwx_os_dma_alloc(65536, 4096, &a2, &h2);
		R(h0 && h1 && h2 && !(a1 & 65535), "late %d: no memory (%p %p %p)", load, h0, h1, h2);
		if (!load) was0 = a0, was1 = a1;
		R(a0 == was0 && a1 == was1, "late %d: other pieces", load);
		if (v) { R(!v[0] && !v[524287], "late %d: the last load's bytes are in it", load); memset(v, 0xa5, 524288); }
		qwx_os_dma_free(h0); qwx_os_dma_free(h1); qwx_os_dma_free(h2);
		give(true, true, false);
		R(kitDmaLive == base + 2 && !keptDma, "late %d: %ld pieces instead of 2", load, kitDmaLive - base);
		unload();
	}
	/* more than the largest reserve is not kept: what was given back last is */
	kitDmaMax = 9u << 20; pl->removeProperty(kPiecesKey); const long base2 = kitDmaLive; takeReserve();
	{ void *hs[6]; for (int i = 0; i < 6; i++) qwx_os_dma_alloc(8u << 20, 4096, &pa, &hs[i]); for (void *x : hs) qwx_os_dma_free(x); }
	give(true, true, false); R(kitDmaLive == base2 + 4, "%ld pieces of 8 MB kept", kitDmaLive - base2);
	unload(); kitDmaMax = 65536; takeReserve(); qwx_os_dma_alloc(8u << 20, 4096, &first, &h); R(h && first == pa, "not the last piece first"); if (h) qwx_os_dma_free(h);
	/* a card that doesn't confirm: nothing is handed on, nothing given back */
	const long all4 = kitDmaLive; give(true, false, false);
	R(!pl->copyProperty(kPiecesKey) && keptDma && kitDmaLive == all4, "pieces a card may write to are handed on, or given back");
	/* something else under that name */
	unload(); odd = new OSObject; pl->setProperty(kPiecesKey, odd); takeReserve(); R(!keptDma && odd->refs == 1 && !pl->copyProperty(kPiecesKey), "odd pieces: %d counts", odd->refs);
	/* a kept piece is given out again only where the next one may lie */
	kitDmaMax = 600000; void *hh[3]; uint64_t p3[3];
	for (int i = 0; i < 3; i++) qwx_os_dma_alloc(262143, 4096, &p3[i], &hh[i]);
	for (void *x : hh) qwx_os_dma_free(x);
	R((p3[0] | p3[1] | p3[2]) & 65535, "the pieces lie too well for this check");
	for (int i = 0; i < 4; i++) { qwx_os_dma_alloc(262143, 65536, &pa, &h); R(h && !(pa & 65535), "a piece at %llx for the ring", (unsigned long long)pa); }
	printf("test_reserve_qwx: %d checks, %d bad\n", checks, bad);
	return bad != 0;
}
