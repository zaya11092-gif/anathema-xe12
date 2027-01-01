/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "xkpi_thermal.h"

int
main(void)
{
	int s, h;

	for (s = -300; s <= 70000; s++)
		for (h = -1000; h <= 200000; h += 500) {
			enum xkpi_thermal v = xkpi_thermal_verdict(s, 0, h);

			assert((v == XKPI_THERMAL_OK) == (s >= 1 && s <= 254 && h > 0 && s * 1000 >= h));
			if (s > 300 && s < 69990)
				break;
		}
	assert(xkpi_thermal_verdict(0, 0, 110000) == XKPI_THERMAL_NO_SHUTDOWN);
	assert(xkpi_thermal_verdict(INT_MIN, 0, 110000) == XKPI_THERMAL_NO_SHUTDOWN);
	assert(xkpi_thermal_verdict(0, 0, 0) == XKPI_THERMAL_NO_SHUTDOWN);
	assert(xkpi_thermal_verdict(255, 0, 110000) == XKPI_THERMAL_NEVER);
	assert(xkpi_thermal_verdict(65535, 0, 110000) == XKPI_THERMAL_NEVER);
	assert(xkpi_thermal_verdict(INT_MAX, 0, INT_MAX) == XKPI_THERMAL_NEVER);
	assert(xkpi_thermal_verdict(118, 0, 0) == XKPI_THERMAL_NO_HOTSPOT);
	assert(xkpi_thermal_verdict(109, 0, 110000) == XKPI_THERMAL_BELOW_HOTSPOT);
	assert(xkpi_thermal_verdict(110, 0, 110000) == XKPI_THERMAL_OK);
	for (h = -40000; h <= 40000; h++)	/* every offset there is (int16) */
		assert((xkpi_thermal_verdict(118, h, 110000) == XKPI_THERMAL_OK) == (118 + h >= 1 && 118 + h <= 254));
	assert(xkpi_thermal_verdict(118, INT_MIN, 110000) == XKPI_THERMAL_OFFSET && xkpi_thermal_verdict(118, INT_MAX, 110000) == XKPI_THERMAL_OFFSET);
	for (s = XKPI_THERMAL_OK; s <= XKPI_THERMAL_OFFSET; s++)
		assert(strcmp(xkpi_thermal_text((enum xkpi_thermal)s), "?"));
	puts("shutdown temperature: zero, missing, out of reach and too low are refused");
	return 0;
}
