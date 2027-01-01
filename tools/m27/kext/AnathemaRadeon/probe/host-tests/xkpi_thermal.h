/* SPDX-License-Identifier: MIT */
/* Host model of the shutdown threshold and fan failure offset.
 * smu_v13_0_set_irq_state caps alerts at 255 C. A zero shutdown limit
 * skips the temperature comparison in smu_swctf_delayed_work_handler.
 * Check the sum before conversion to an unsigned value. Passing these
 * arithmetic checks alone says nothing about safe limits for a board. */
#ifndef XKPI_THERMAL_H
#define XKPI_THERMAL_H

#define XKPI_THERMAL_ALERT_MAX 255	/* SMU_THERMAL_MAXIMUM_ALERT_TEMP */

enum xkpi_thermal {
	XKPI_THERMAL_OK,
	XKPI_THERMAL_NO_SHUTDOWN,	/* 0 or less */
	XKPI_THERMAL_NEVER,		/* the alert can't be set that high */
	XKPI_THERMAL_NO_HOTSPOT,	/* the hotspot has no limit of its own to compare with */
	XKPI_THERMAL_BELOW_HOTSPOT,	/* off before the card has even begun to slow down */
	XKPI_THERMAL_OFFSET		/* the alert would be out of reach, or at 0, after a fan has failed */
};

/* shutdown and offset in degrees, hotspot in thousandths, as struct smu_temperature_range has them */
static inline enum xkpi_thermal
xkpi_thermal_verdict(int shutdown, int offset, int hotspot)
{
	if (shutdown <= 0)
		return (XKPI_THERMAL_NO_SHUTDOWN);
	if (shutdown >= XKPI_THERMAL_ALERT_MAX)
		return (XKPI_THERMAL_NEVER);
	if (hotspot <= 0)
		return (XKPI_THERMAL_NO_HOTSPOT);
	if (shutdown * 1000 < hotspot)
		return (XKPI_THERMAL_BELOW_HOTSPOT);
	if (offset <= -shutdown || offset >= XKPI_THERMAL_ALERT_MAX - shutdown)
		return (XKPI_THERMAL_OFFSET);
	return (XKPI_THERMAL_OK);
}

static inline const char *
xkpi_thermal_text(enum xkpi_thermal v)
{
	switch (v) {
	case XKPI_THERMAL_OK: return ("ok");
	case XKPI_THERMAL_NO_SHUTDOWN: return ("no shutdown temperature");
	case XKPI_THERMAL_NEVER: return ("a shutdown temperature that is never reached");
	case XKPI_THERMAL_NO_HOTSPOT: return ("no hotspot limit");
	case XKPI_THERMAL_BELOW_HOTSPOT: return ("a shutdown temperature below the hotspot limit");
	case XKPI_THERMAL_OFFSET: return ("a fan failure offset that puts the shutdown temperature out of reach");
	}
	return ("?");
}
#endif
