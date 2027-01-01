/*
 * rtw88_card.c: what the station code asks a card (../rtw89/rtw89_watch.c has the same for rtw89): does its firmware still live, has it
 * sent everything, is a key gone; and the list of cards this backend takes.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include "linux/main.h"
#include "linux/pci.h"
#include "linux/ps.h"
#include "linux/reg.h"
#include "linux/tx.h"
#include "rtw88_card.h"

/* (their headers can't be read together) */
extern const struct rtw_chip_info rtw8723b_hw_spec, rtw8723d_hw_spec, rtw8821c_hw_spec, rtw8822b_hw_spec, rtw8822c_hw_spec;

/* ---- complaints: so many at once, then one in a while ---- */
#define SAY_MOST 20
#define SAY_AGAIN_NS (30 * NSEC_PER_SEC)
bool rtw88_may_say(void)
{
	static u32 said, unsaid; static u64 since;		/* (counts, nothing hangs on them) */
	u64 now = rtw_os_now_ns(), more = (now - since) / SAY_AGAIN_NS;
	if (more) {
		said -= min_t(u64, said, more);
		since = now;
	}
	if (said >= SAY_MOST) {
		unsaid++;
		return false;
	}
	said++;
	if (unsaid)
		rtw_os_log(RTW_LOG_NAME ": %u more complaints were left out\n", unsaid);
	unsaid = 0;
	return true;
}

/* ---- the firmware ----
 * It takes each command out of a mailbox of four and clears its bit, and Realtek's code waits for that. While associated there is one every
 * two seconds at least (the signal strength): a firmware that takes none for this long is dead */
#define SILENT_NS (8 * NSEC_PER_SEC)
#define COMMANDS_MIN 4
static struct { u32 failed; u64 since; } W;

void rtw_watch_start(struct ieee80211_hw *hw) { (void)hw; memset(&W, 0, sizeof W); }

/* fw.c, after each command */
void rtw88_command_taken(bool taken)
{
	if (taken)
		W.failed = 0;
	else if (!W.failed++)
		W.since = rtw_os_now_ns();
}
/* From here on the station code only throws things away: it frees the station without a word to the driver, whose list of queues with
 * something to send and whose work every two seconds would go on with it */
void rtw88_given_up(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	mutex_lock(&dev->mutex);
	rtw88_lose_station(dev);
	mutex_unlock(&dev->mutex);
}
#ifdef RTW88_USB
#define IS_USB(dev) (rtw_hci_type(dev) == RTW_HCI_TYPE_USB)
#else
#define IS_USB(dev) false
#endif
/* A card that lost its power, or that was pulled, answers every read with ones. This register lies in the part that is never switched
 * off, so a card that sleeps answers too */
bool rtw88_gone(struct rtw_dev *dev) { return rtw_hci_type(dev) == RTW_HCI_TYPE_PCIE && rtw_read32(dev, REG_SYS_CFG1) == ~0u; }
/* every second. Such a card shows long before four commands have failed; the caller believes nothing it hears only once (as rtw89_watch.c) */
bool rtw_firmware_silent(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	if (IS_USB(dev) && rtw_usb_silent(dev))
		return true;
	if (rtw88_gone(dev)) {
		rtw_os_log(RTW_LOG_NAME ": it answers nothing but ones: the card is gone or has no power\n");
		return true;
	}
	return W.failed >= COMMANDS_MIN && rtw_os_now_ns() - W.since >= SILENT_NS;
}

/* ---- the machine's radio switch: a pin of the RTL8723BE (the others are not known to have one here). High: the radio may be on ---- */
#define SWITCH_LEVEL 0x60
#define SWITCH_OUTPUT 0x62
#define SWITCH_PIN BIT(1)
void rtw88_radio_switch(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	u8 pins;
	if (dev->chip->id != RTW_CHIP_TYPE_8723B || rtw_hci_type(dev) != RTW_HCI_TYPE_PCIE)
		return;
	if (rtw_read32(dev, SWITCH_LEVEL) == ~0u)
		return;					/* the card is gone */
	if (rtw_read8(dev, SWITCH_OUTPUT) & SWITCH_PIN)
		rtw_write8_clr(dev, SWITCH_OUTPUT, SWITCH_PIN);
	pins = rtw_read8(dev, SWITCH_LEVEL);
	/* one wrong answer must not end the connection */
	for (int i = 0; i < 4; i++) {
		udelay(10);
		if ((rtw_read8(dev, SWITCH_LEVEL) ^ pins) & SWITCH_PIN)
			return;
	}
	wiphy_rfkill_set_hw_state(hw->wiphy, !(pins & SWITCH_PIN));
}

/* ---- keys: this card has them in a memory the host writes itself, no command of the firmware ---- */
#define CAM_CMD 0x670			/* reg.h: RTW_SEC_CMD_REG; bit 31 is set until the card has done it */
static struct rtw_dev *asked;
u8 rtw_command_number(struct ieee80211_hw *hw) { asked = hw->priv; return 0; }
bool rtw_address_speaks(void) { return true; }
bool rtw_firmware_scans(struct ieee80211_hw *hw) { return hw->ops->hw_scan != NULL; }
bool rtw_address_told(u8 since) { (void)since; return asked && !(rtw_read32(asked, CAM_CMD) & BIT(31)); }

/* ---- sending ---- */
/* Only used before the card is started anew, which lets it send again. False if it can't be told */
bool rtw_mute(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	bool there;
	mutex_lock(&dev->mutex);
	rtw_leave_lps_deep(dev);
	rtw_write8(dev, REG_TXPAUSE, 0xff);
	there = rtw_read8(dev, REG_TXPAUSE) == 0xff && rtw_read32(dev, REG_SYS_CFG1) != 0xffffffff;
	mutex_unlock(&dev->mutex);
	if (!there)
		rtw88_given_up(hw);
	return there;
}

/* has the card nothing left to send? Its rings and then the packet memory behind them */
bool rtw_tx_idle(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	const struct rtw_prioq_addrs *a = dev->chip->prioq_addrs;
	bool idle;
	mutex_lock(&dev->mutex);
	rtw_leave_lps_deep(dev);
	idle = IS_USB(dev) ? rtw_usb_all_sent(dev) : rtw_pci_rings_sent(dev);
	for (int q = 0; q < RTW_DMA_MAPPING_MAX && idle; q++) {
		if (!a->prio[q].rsvd)
			continue;
		if (a->wsize)
			idle = rtw_read16(dev, a->prio[q].rsvd) == rtw_read16(dev, a->prio[q].avail);
		else
			idle = rtw_read8(dev, a->prio[q].rsvd) == rtw_read8(dev, a->prio[q].avail);
	}
	mutex_unlock(&dev->mutex);
	return idle;
}
u32 rtw_take_back(struct ieee80211_hw *hw)
{
	struct rtw_dev *dev = hw->priv;
	u32 n;
	mutex_lock(&dev->mutex);
	rtw_leave_lps_deep(dev);
	n = IS_USB(dev) ? rtw_usb_look(dev) : rtw_pci_look_at_rings(dev);
	mutex_unlock(&dev->mutex);
	return n + rtw_tx_report_give_back(dev);
}

/* ---- the cards ---- */
#define CARD(id, chip) { PCI_DEVICE(PCI_VENDOR_ID_REALTEK, id), .driver_data = (kernel_ulong_t)&chip }
static const struct pci_device_id cards[] = {
	CARD(0xb821, rtw8821c_hw_spec), CARD(0xc821, rtw8821c_hw_spec), CARD(0xb822, rtw8822b_hw_spec),
	CARD(0xc822, rtw8822c_hw_spec), CARD(0xc82f, rtw8822c_hw_spec), CARD(0xd723, rtw8723d_hw_spec), CARD(0xb723, rtw8723b_hw_spec), {}
};
static const struct pci_driver driver = {
	.name = "rtw88", .id_table = cards, .probe = rtw_pci_probe, .remove = rtw_pci_remove, .driver.pm = &rtw_pm_ops, .shutdown = rtw_pci_shutdown,
};
const struct pci_driver *const rtw88_pci_driver_any = &driver;

/* USB sticks: "vendor" and "device" are their USB ids. From Realtek's rtw8822bu.c, rtw8821cu.c and rtw8822cu.c. (13b1:0043 is in the lists of
 * the 8822B and the 8822C: it is taken for the one that has been seen working) */
#ifdef RTW88_USB
#include "linux/usb.h"
#define B(v, d) { PCI_DEVICE(v, d), .driver_data = (kernel_ulong_t)&rtw8822b_hw_spec }
#define G(v, d) { PCI_DEVICE(v, d), .driver_data = (kernel_ulong_t)&rtw8821c_hw_spec }
#define C(v, d) { PCI_DEVICE(v, d), .driver_data = (kernel_ulong_t)&rtw8822c_hw_spec }
static const struct pci_device_id sticks[] = {
	B(0x0bda, 0xb812), B(0x0bda, 0xb82c), B(0x0bda, 0x2102), B(0x0bda, 0xb81a), B(0x7392, 0xb822), B(0x7392, 0xc822), B(0x7392, 0xd822),
	B(0x7392, 0xe822), B(0x7392, 0xf822), B(0x0b05, 0x1841), B(0x0b05, 0x184c), B(0x0b05, 0x19aa), B(0x0b05, 0x1870), B(0x0b05, 0x1874),
	B(0x2001, 0x331e), B(0x2001, 0x331c), B(0x2001, 0x331f), B(0x2001, 0x3322), B(0x13b1, 0x0043), B(0x13b1, 0x0045), B(0x2357, 0x012d),
	B(0x2357, 0x0138), B(0x2357, 0x0115), B(0x2357, 0x012e), B(0x2357, 0x0116), B(0x2357, 0x0117), B(0x0846, 0x9055), B(0x0e66, 0x0025),
	B(0x04ca, 0x8602), B(0x20f4, 0x808a), B(0x20f4, 0x805a), B(0x056e, 0x4011), B(0x2c4e, 0x0107), B(0x2c4e, 0x010a), B(0x0411, 0x03d1),
	B(0x0411, 0x03d0),
	G(0x0bda, 0x2006), G(0x0bda, 0x8731), G(0x0bda, 0x8811), G(0x0bda, 0xb820), G(0x0bda, 0xb82b), G(0x0bda, 0xc80c), G(0x0bda, 0xc811),
	G(0x0bda, 0xc820), G(0x0bda, 0xc821), G(0x0bda, 0xc82a), G(0x0bda, 0xc82b), G(0x2001, 0x331d), G(0x7392, 0xc811), G(0x7392, 0xd811),
	G(0x2c4e, 0x0105),
	C(0x0bda, 0xc82c), C(0x0bda, 0xc812), C(0x0bda, 0xc82e), C(0x0bda, 0xd820), C(0x0bda, 0xd82b), C(0x2001, 0x3329), {}
};
static const struct pci_driver usb = { .name = "rtw88", .id_table = sticks, .probe = rtw_usb_probe, .remove = rtw_usb_disconnect };
#else
static const struct pci_device_id sticks[] = { {} };
static const struct pci_driver usb = { .name = "rtw88", .id_table = sticks };
#endif
const struct pci_driver *const rtw88_usb_driver_any = &usb;

/* the firmware's name for a stick, or NULL: not one of ours */
const char *rtw88_usb_firmware(u16 vendor, u16 device)
{
	for (const struct pci_device_id *i = sticks; i->vendor; i++)
		if (i->vendor == vendor && i->device == device)
			return ((const struct rtw_chip_info *)i->driver_data)->fw_name;
	return NULL;
}
