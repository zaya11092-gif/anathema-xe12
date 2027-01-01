// SPDX-License-Identifier: MIT
// How long the virtio-gpu refresh sleeps between two looks at the framebuffer. macOS draws into it with the processor
// and says nothing, so a timer looks for changes at the mode's rate (default 60 Hz). After 30 unchanged looks,
// allow at least 33 ms between the starts of two looks.
#pragma once
#include <stdint.h>

struct FBRefreshPace {
	static const uint32_t kFastUS = 16667, kStillUS = 33000, kStillAfter = 30;
	uint32_t still;         // looks in a row without a change
	uint32_t fastUS;        // one picture of the mode that runs, 0: 60 Hz
	// Use the EDID parser's 20 Hz floor here. A mode admitted at 23 Hz can read back slightly below
	// that rate after the pixel clock is stored in whole kHz.
	void rate(uint32_t milliHz) { fastUS = milliHz >= 20000 && milliHz <= 240000 ? 1000000000u / milliHz : milliHz > 240000 ? 4167 : kFastUS; }
	// Match long work with equal sleep, capped at 100 ms. A sent update resets the idle counter.
	uint32_t sleepUS(bool changed, uint64_t workUS)
	{
		still = changed ? 0 : still < kStillAfter ? still + 1 : still;
		const uint32_t period = still < kStillAfter ? (fastUS ? fastUS : kFastUS) : fastUS > kStillUS ? fastUS : kStillUS;
		if (workUS >= period) return workUS < 100000 ? (uint32_t)workUS : 100000;
		const uint32_t rest = period - (uint32_t)workUS;
		return rest > workUS ? rest : (uint32_t)workUS;
	}
};
