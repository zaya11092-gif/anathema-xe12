/* host test, built by test_late_down.sh. SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <vector>
#include "../../AnathemaWiFi/include/wifi_backend.h"
#include "../include/apple80211_types.h"
#include "../include/anx_join_trace.h"
#include "../include/anx_set_aside.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("late down: line %d: %s\n", __LINE__, #c); bad++; } } while (0)
#define ALOG(...) ((void)0)
enum { kIdle, kJoining, kAssociated, kConnected };
using namespace anxwifi;
enum { kFailed = 9999 };
typedef void *thread_call_t;
#define thread_call_allocate(f, a) nullptr
#define thread_call_enter(c) ((void)0)
static uint64_t uptimeMs() { return 0; }

struct Backend { int channel = 0; bool up = true; void abortScan() {} void getLinkInfo(WiFiLinkInfo *l) { bzero(l, sizeof *l); l->channel = (decltype(l->channel))channel; if (up) l->state = kLinkUp; } };
struct Interface { std::vector<int> got; void post(int e, const void *, size_t) { got.push_back(e); } };
struct Timer { bool on = false; void setTimeoutMS(unsigned) { on = true; } void cancelTimeout() { on = false; } };
struct Back { bool wpa3; void gone() {} template<class... A> void joined(A...) {} };
struct AnxWiFiController {
	Backend card, *be = &card; Interface i, *iface = &i; Timer t, *joinTimer = &t; Back back; void moveEnds() {} AnxJoinTrace trace; AnxSetAside aside; bool passing = false; void setAside(bool, int) {} void say(const char *) {}
	int phase = kIdle; uint8_t curChannel = 0, lastChannel = 0, joinBssid[6] = { 2 }, joinName[32] = {}; uint32_t joinNameLen = 0;
	bool moving = false, looking = false, joinSecured = false, joinSAE = false, sent211 = false, leaving = false, testJoined = false, oldLink = false;
	uint32_t backendLink = 0; thread_call_t testCall = nullptr;
	static void testLinkUpCall(void *, void *) {}
	void lqmStart() {} void postJoinFailure(uint16_t, int) { i.post(kFailed, nullptr, 0); }
	void joinBegins(); void onLink(uint32_t state, int reason); void channelNow();
	/* what reqLeave() does to these */
	void leave() { leaving = true; joinTimer->cancelTimeout(); phase = kIdle; }
	int count(int e) { int n = 0; for (int x : i.got) n += x == e; return n; }
	void up() { onLink(1, 0); if (joinSecured) onLink(kLinkKeying, 0); onLink(kLinkUp, 0); }
};
#include "late_down.inc"

int main()
{
	for (int secured = 0; secured < 2; secured++) {
		AnxWiFiController c; c.joinSecured = secured;
		c.joinBegins(); c.up(); CHECK(c.phase == kConnected);
		/* the old link's end in time, then late: joined both times, nothing failed */
		c.leave(); c.onLink(kLinkDown, 30); c.joinBegins(); c.up(); CHECK(c.phase == kConnected);
		c.leave(); c.joinBegins(); c.onLink(kLinkDown, 30); CHECK(c.phase == kJoining); CHECK(c.t.on);
		c.up(); CHECK(c.phase == kConnected); CHECK(!c.count(kFailed)); CHECK(c.count(kEvConnectComplete) == 3);
		/* late, and the new join does fail: said once */
		c.leave(); c.joinBegins(); c.onLink(kLinkDown, 30); c.onLink(kLinkDown, 1); CHECK(c.count(kFailed) == 1); CHECK(c.phase == kIdle);
		/* nothing was up: the first "down" is the join's */
		c.joinBegins(); c.onLink(kLinkDown, 1); CHECK(c.count(kFailed) == 2);
		/* the card had begun with the new one: its "down" is the join's */
		c.joinBegins(); c.up(); c.leave(); c.joinBegins(); c.onLink(1, 0); c.onLink(kLinkDown, 1); CHECK(c.count(kFailed) == 3);
		/* a link lost later is lost, also after a late one */
		c.joinBegins(); c.up(); c.leave(); c.joinBegins(); c.onLink(kLinkDown, 30); c.up(); c.onLink(kLinkDown, 7);
		CHECK(c.count(kEvDeauthReceived) == 1); CHECK(c.phase == kIdle);
	}
	/* the access point changes its channel: macOS is told the new one, and a link that has ended shows nothing new */
	{
		AnxWiFiController c; c.card.channel = 36; c.joinBegins(); c.channelNow(); CHECK(!c.curChannel);
		c.up(); CHECK(c.curChannel == 36); c.channelNow(); CHECK(c.curChannel == 36);
		c.card.channel = 44; c.channelNow(); CHECK(c.curChannel == 44); CHECK(c.lastChannel == 44);
		c.card.channel = 0; c.channelNow(); CHECK(c.curChannel == 44);
		c.card.channel = 48; c.card.up = false; c.channelNow(); CHECK(c.curChannel == 44); c.card.up = true;
		c.onLink(kLinkDown, 7); c.channelNow(); CHECK(!c.curChannel); CHECK(c.lastChannel == 44);
	}
	printf("late down: %s\n", bad ? "FAILED" : "ok");
	return bad != 0;
}
