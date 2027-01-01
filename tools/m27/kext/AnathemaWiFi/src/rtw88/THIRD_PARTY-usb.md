<!-- For the repository's THIRD_PARTY.md, next to the other Wi-Fi drivers. -->
## Linux rtw88, USB part (Wi-Fi driver, Realtek RTL8822BU, RTL8821CU, RTL8822CU)

`tools/m27/kext/AnathemaWiFi/src/rtw88/linux/usb.c` and `usb.h` are from Linux 7.3.8, `drivers/net/wireless/realtek/rtw88`. Both files say
`SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause` and are used under BSD-3-Clause (`linux/LICENSE.BSD-3-Clause`).
Copyright (c) 2018-2019 Realtek Corporation. Changed: everything that held Linux' own USB requests is replaced by this project's code
(`rtw88_usb_os.h`, `rtw88_usb_xnu.cpp`); each file says so at its top. The USB ids come from `rtw8822bu.c`, `rtw8821cu.c` and `rtw8822cu.c`
of the same folder, same licence.

The firmware (`rtw8822b_fw.bin`, `rtw8821c_fw.bin`, `rtw8822c_fw.bin`) is the one the PCIe cards use: linux-firmware, unchanged, Realtek's
licence for redistribution, fetched by its hash at build time and not in this repository.
