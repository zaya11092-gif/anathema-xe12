/* SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause */
/* Copyright(c) 2018-2019  Realtek Corporation
 */
/* ANX: from Linux 7.3.8; the parts that hold Linux' URBs are replaced, see usb.c */

#ifndef __RTW_USB_H_
#define __RTW_USB_H_

#include "../rtw88_usb_os.h"

#define RTW_USB_CMD_READ		0xc0
#define RTW_USB_CMD_WRITE		0x40
#define RTW_USB_CMD_REQ			0x05

#define RTW_USB_MAX_XMITBUF_SZ		RTW_USB_BYTES_OUT
#define RTW_USB_MAX_RECVBUF_SZ		RTW_USB_BYTES_IN

#define RTW_USB_EP_MAX			4

#define TX_DESC_QSEL_MAX		20

#define RTW_USB_VENDOR_ID_REALTEK	0x0bda

/* ANX */
#define RTW_USB_TRIES			3	/* a control request that fails so often in a row: the device is dead */
#define RTW_USB_CTRL_MS			500	/* as long as the USB specification lets a data stage take */
#define RTW_USB_QUEUE_STOP		64	/* frames waiting for an endpoint: no more of them */
#define RTW_USB_QUEUE_WAKE		32
#define RTW_USB_SLOT_WAIT_MS		500	/* a command waits so long for a place */
#define RTW_USB_AGAIN_MS		3000	/* an error this long after the last one is a new one, not the same again */
#define RTW_USB_STUCK_MS		8000	/* nothing got through for so long: start the card anew */

static inline struct rtw_usb *rtw_get_usb_priv(struct rtw_dev *rtwdev)
{
	return (struct rtw_usb *)rtwdev->priv;
}

struct rtw_usb_tx_data {
	u8 sn;
};

/* ANX: one transfer to the card and the frames in it */
enum usb_device_speed { USB_SPEED_HIGH = 2, USB_SPEED_SUPER = 3 };	/* as rtw_usb_info.speed */

struct rtw_usb_tx_slot {
	bool busy;
	unsigned long since;
	struct sk_buff_head frames;
};

/* ANX: an endpoint that stopped after an error */
struct rtw_usb_trouble {
	bool broken;
	u32 delay;		/* ms before the next try */
	unsigned long since;	/* of the first error with nothing good after it */
	unsigned long last;	/* of the latest one */
	bool bad;		/* since is set */
};

struct rtw_usb {
	struct rtw_dev *rtwdev;
	void *os;
	struct rtw_usb_info info;

	int qsel_to_ep[TX_DESC_QSEL_MAX];

	struct sk_buff_head tx_queue[RTW_USB_EP_MAX];

	/* ANX */
	bool dead;		/* it doesn't answer; until the next start */
	u8 failed;		/* control requests in a row */
	bool tx_on, rx_on;
	u8 used;		/* BIT(pipe): was aborted, clear it before the next transfer */
	u8 stopped[RTW_USB_EP_MAX];	/* BIT(ac) */
	struct rtw_usb_tx_slot tx_slot[RTW_USB_EP_MAX][RTW_USB_SLOTS_OUT];
	struct rtw_usb_trouble trouble[RTW_USB_PIPES];
	struct delayed_work mend;
	struct net_device *netdev;
	struct napi_struct napi;
	u32 rx_slot, rx_len, rx_pos;	/* the slot that ends next; how far it is read */
	struct { u32 rx, rx_bad, rx_errors, tx_errors, mended; } count;
};

static inline struct rtw_usb_tx_data *rtw_usb_get_tx_data(struct sk_buff *skb)
{
	struct ieee80211_tx_info *info = IEEE80211_SKB_CB(skb);

	return (struct rtw_usb_tx_data *)RTW88_TX_NOTE(info);	/* ANX */
}

int rtw_usb_probe(struct pci_dev *dev, const struct pci_device_id *id);	/* ANX */
void rtw_usb_disconnect(struct pci_dev *dev);

#endif
