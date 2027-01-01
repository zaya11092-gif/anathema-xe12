/* When an access point whose beacons stay away is given up.
 *
 * Beacons get one try each, data frames several: on a poor link nine of ten beacons are lost, and questions and their answers often enough,
 * while data still arrives. So a frame that only our access point can have sent counts as a sign of life beside its beacons and its answers:
 *   - counted: a data frame or a protected management frame to us alone, decrypted, with a new packet number;
 *   - not counted: group addressed frames (everybody on the network has that key), frames in clear on a network with keys, frames that
 *     could not be decrypted, replayed ones, and acknowledgements (they name no sender).
 * A network without keys proves nothing: there data to us alone counts. Who forges that can forge a beacon as well, which always counted.
 *
 * It is given up when nothing showed life for kApSilentMs AND a whole round of questions since then stayed without an answer. As long as
 * only data shows life the questions go on: the firmware reports missing beacons once, and nobody else would notice that it died later.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause */
#pragma once
#include <stdint.h>

namespace anxwifi {

static const int kApAsks = 3;
static const uint32_t kApAnswerMs = 300;
/* less than what a card waits before it reports missing beacons (5 to 6 s), and the round: a dead one is left as early as without this rule */
static const uint32_t kApSilentMs = 5800;

/* LIFE: when the last such frame came, 0 for none; FROM: what came before it says nothing any more */
static inline bool apAlive(uint64_t life, uint64_t from, uint64_t now)
{
	return life && life >= from && now - life < kApSilentMs;
}

/* it lives, but answered nothing: when is it asked again? In a second, and so that the last round ends when kApSilentMs are over */
static inline uint64_t apAskNext(uint64_t life, uint64_t now)
{
	uint64_t last = life + kApSilentMs - kApAsks * kApAnswerMs;
	return last <= now ? now : last < now + 1000 ? last : now + 1000;
}

/* how long the control thread may sleep, with a round due at AT and MOST ms at most */
static inline uint32_t apWait(uint64_t at, uint64_t now, uint32_t most)
{
	return at <= now ? 0 : at - now < most ? (uint32_t)(at - now) : most;
}

} /* namespace anxwifi */
