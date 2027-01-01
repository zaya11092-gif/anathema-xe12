/* A leave while the keys are agreed on, in the MediaTek driver (host test): the card and the access point of test_wpa3_mt76.cpp, the cases
 * of leave_cases.h. Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause */
#define main wpa3_main
#include "test_wpa3_mt76.cpp"
#undef main
#define LEAVE_BACKEND Mt76Rig
#include "leave_cases.h"

/* the commands about keys and the station, read before the rig takes them from the ring */
static bool pairIn, groupIn; static uint32_t seenCmd;
static void look()
{
	if (B0->mcuCpu == mcuRd) seenCmd = mcuRd;
	for (; seenCmd != B0->mcuCpu; seenCmd = (seenCmd + 1) % kMcuRingSize) {
		const MtDesc *m = (const MtDesc *)B0->mcuDesc.va + seenCmd;
		const uint32_t len = MT_GET(MT_DMA_CTL_SD_LEN0, m->ctrl);
		const uint8_t *c = (const uint8_t *)kitDma(m->buf0, len);
		const auto *u = (const struct mt76_connac2_mcu_uni_txd *)c;
		if (u->option != MCU_CMD_UNI_EXT_ACK || u->cid != MCU_UNI_CMD_STA_REC_UPDATE) continue;
		const uint8_t *d = c + sizeof *u; const uint32_t n = len - (uint32_t)sizeof *u;
		const auto *h = (const struct mt76_sta_req_hdr *)d;
		for (uint32_t i = 0, o = sizeof *h; i < h->tlv_num && o + 4 <= n; i++) {
			const auto *t = (const struct mt76_tlv *)(d + o);
			bool &in = h->wlan_idx_lo == kApWcid ? pairIn : groupIn;
			if (t->tag == STA_REC_KEY_V2) in = !((const struct mt76_sta_rec_sec *)t)->add;
			if (t->tag == STA_REC_BASIC && h->wlan_idx_lo == kApWcid && ((const struct mt76_sta_rec_basic *)t)->conn_state == CONN_STATE_DISCONNECT) pairIn = false;
			if (!t->len) break;
			o += t->len;
		}
	}
}
#include "leave_wpa3.h"
static void rigCard() { kitOnSleep = [] { look(); tick(); }; }
static bool rigOffAir() { return BE->linkState != kLinkUp && kitNs >= onChannel; }
static bool rigKeys() { return pairIn || groupIn; }

int main()
{
	kitQuiet = !getenv("LOUD");
	allLeaves();
	printf(bad ? "test_leave_mt76: %d FAILED\n" : "test_leave_mt76: ok, the next join began after %llu ms at most\n", bad ? (unsigned long long)bad : (unsigned long long)slowest);
	fflush(stdout); _exit(bad != 0);
}
