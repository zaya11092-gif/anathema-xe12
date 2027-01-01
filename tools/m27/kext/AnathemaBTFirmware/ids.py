#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The USB ids in Info.plist. ids.py makes Info.plist anew; ids.py list prints them (for crates/anathema-core/data/firmware.json),
ids.py check says whether Info.plist and the version in info.c are up to date.
Intel's, Realtek's and Qualcomm's from the tables in FreeBSD's usr.sbin/bluetooth: iwmbtfw/main.c, rtlbtfw/main.c and ath3kfw/main.c."""
import os, plistlib, sys

INTEL = {'7260': [0x07dc, 0x0a2a, 0x0aa7], '8260': [0x0a2b, 0x0aaa, 0x0025, 0x0026, 0x0029], '9260': [0x0032, 0x0033, 0x0035, 0x0036]}
REALTEK = {
    0x0489: [0xe085, 0xe08b, 0xe122, 0xe123, 0xe125, 0xe130], 0x04c5: [0x161f, 0x165c, 0x1675], 0x04ca: [0x4005, 0x4006, 0x4007],
    0x04f2: [0xb49f], 0x0930: [0x021d], 0x0b05: [0x17dc, 0x185c, 0x18ef, 0x190e], 0x0cb5: [0xc547], 0x0cb8: [0xc549, 0xc558, 0xc559],
    0x1358: [0xc123], 0x13d3: [0x3394, 0x3410, 0x3414, 0x3416, 0x3458, 0x3459, 0x3461, 0x3462, 0x3494, 0x3526, 0x3529, 0x3548, 0x3549, 0x3553,
    0x3555, 0x3570, 0x3571, 0x3572, 0x3586, 0x3587, 0x3591, 0x3592, 0x3600, 0x3612, 0x3616, 0x3617], 0x2357: [0x0604], 0x2550: [0x8761],
    0x2b89: [0x8761], 0x2c4e: [0x0115], 0x2ff8: [0x3051, 0xb011], 0x6655: [0x8771], 0x7392: [0xa611, 0xc611]}
ID = 'net.summyt.anathema.btfirmware'
VERSION = '1.6.9'     # info.c has it too (ids.py check)

# usb.ids 2026.12.25 (GPL-2+ or BSD-3-Clause) and FreeBSD's ng_ubt.c (BSD-2-Clause); MediaTek's own vendor number goes by the Bluetooth class
MEDIATEK = {'0489:e0c8': 'MT7921', '0489:e0cd': 'MT7921 or MT7922', '0489:e0d8': 'MT7922', '0489:e0f1': 'MT7921 or MT7922', '0489:e111': 'MT7925', '04ca:3802': 'MT7921',
            '13d3:3602': 'MT7925', '13d3:3604': 'MT7925', '13d3:3622': 'MT7921 or MT7922'}


# FreeBSD, usr.sbin/bluetooth/ath3kfw/main.c, ath3k_list, in its order; all of them marked as AR3012 there. 0489:e036 and e03c are its
# "AR5BBU22 with sflash". One each, never by the class: other Qualcomm chips take their firmware in another way
QUALCOMM = {0x0489: [0xe04e, 0xe04d, 0xe056, 0xe057, 0xe05f, 0xe036, 0xe03c], 0x04c5: [0x1330], 0x04ca: [0x3004, 0x3005, 0x3006, 0x3008, 0x300b],
    0x0930: [0x0219, 0x0220], 0x0b05: [0x17d0], 0x0cf3: [0x0036, 0x3004, 0x3005, 0x3008, 0x311d, 0x311e, 0x311f, 0x3121, 0x817a, 0xe004, 0xe005,
    0xe006, 0xe003], 0x13d3: [0x3362, 0x3375, 0x3393, 0x3402]}

# QCA6174 and QCA9377: 0cf3:e300 is Fuchsia's (bt-hci-atheros, BSD-3-Clause), 0cf3:9378, 04ca:3014, 04ca:3015 and 0b05:1825 are named in
# usb.ids. The others are Qualcomm's by number and by name only, which chip they are nobody has told us: the driver asks the chip.
# UNTESTED, no real one has been seen: taken only with the boot argument anx_btmore=1
QUALCOMM_UNTESTED = {0x04ca: [0x3014, 0x3015, 0x3016], 0x0b05: [0x1825], 0x0cf3: [0x9378, 0xe007, 0xe009, 0xe300, 0xe500]}

# Alike by what they say of themselves in the probes of linuxhw/LsUSB (CC-BY-4.0, 193,554 PCs, seen on three or more): class e0/01/01, two
# interfaces, endpoints 81 82 02, no text at all, release 0.01 or 0.02. All of our known Qualcomm ids look like that and nobody else's does.
# UNTESTED too. The first ones never show release 0.02, as the QCA6174; the second do, as the AR3012 with its firmware
QUALCOMM_ALIKE = {0x0489: [0xe092, 0xe09c, 0xe09f, 0xe0a2, 0xe0a3, 0xe0df], 0x04ca: [0x3011, 0x301a, 0x301c, 0x301f],
    0x0b05: [0x179c, 0x1868], 0x0cf3: [0xe010, 0xe301, 0xe302, 0xe303, 0xe360], 0x13d3: [0x3304, 0x3478, 0x3480, 0x3491, 0x3496, 0x3500, 0x3501, 0x3503, 0x3506]}
QUALCOMM_ALIKE_AR3012 = {0x0489: [0xe076, 0xe078, 0xe095], 0x04ca: [0x3007, 0x300d, 0x300f, 0x3010, 0x3018], 0x0930: [0x0227],
    0x13d3: [0x3408, 0x3423, 0x3472, 0x3487, 0x3490]}
# WCN6855 and WCN785x, by our own description of these chips (made by somebody else than the driver's author). UNTESTED as well. It is no
# full list, and an id says nothing about the chip: the driver asks it
QUALCOMM_WCN = {0x0489: [0xe0c7, 0xe0c9, 0xe0cc, 0xe0d0, 0xe0d6], 0x04ca: [0x3022], 0x0cf3: [0xe600, 0xe700], 0x10ab: [0x9309], 0x28de: [0x1401]}
for t in QUALCOMM_ALIKE, QUALCOMM_ALIKE_AR3012, QUALCOMM_WCN:
    for v, l in t.items():
        QUALCOMM_UNTESTED[v] = QUALCOMM_UNTESTED.get(v, []) + l


def plist():
    def row(**k):
        return {'CFBundleIdentifier': ID, 'IOClass': 'AnathemaBTFirmware', 'IOProviderClass': 'IOUSBHostDevice', 'IOProbeScore': 200000, **k}
    p = {}

    # One row for all ids of a vendor: a row costs 450 bytes of the collection's description of its kexts, and that has fixed room (512 KB in older linkers;
    # full = no collection at all). One row an id were 88 rows
    def rows(maker, table, **k):
        for v, ids in sorted(table.items()):
            assert len(ids) == len(set(ids))
            p[f'{maker} {v:04x}'] = row(idVendor=v, idProductArray=ids, **k)
    mtk = {}
    for i in MEDIATEK:
        mtk.setdefault(int(i[:4], 16), []).append(int(i[5:], 16))
    rows('Intel', {0x8087: sorted(sum(INTEL.values(), []))})
    rows('Realtek', REALTEK)
    rows('MediaTek', mtk, AnathemaMediaTek=True)
    rows('Qualcomm', QUALCOMM, AnathemaQualcomm=True)
    rows('Qualcomm untested', QUALCOMM_UNTESTED, AnathemaQualcomm=True, AnathemaUntested=True)
    p['Realtek and MediaTek Bluetooth class'] = row(bDeviceClass=0xe0, bDeviceSubClass=1, bDeviceProtocol=1, AnathemaOwnIdsOnly=True)
    # a row with idVendor and a class is never matched (26C62), so probe() looks at the vendor
    p['MediaTek, class told by the interfaces'] = row(bDeviceClass=0xef, bDeviceSubClass=2, bDeviceProtocol=1, AnathemaLookInside=True)
    # everybody else's controllers, UNTESTED, only with anx_btmore=1. After all the rows above: a chip that is on a list is that row's
    p['any Bluetooth controller, untested'] = {**row(bDeviceClass=0xe0, bDeviceSubClass=1, bDeviceProtocol=1, AnathemaAsk=True, AnathemaUntested=True), 'IOProbeScore': 190000}
    lib = {'com.apple.iokit.IOUSBHostFamily': '1.0.1'}
    lib.update({'com.apple.kpi.' + k: '9.0' for k in ('bsd', 'iokit', 'libkern', 'mach', 'private', 'unsupported')})
    return {'CFBundleDevelopmentRegion': 'en', 'CFBundleExecutable': 'AnathemaBTFirmware', 'CFBundleIdentifier': ID, 'CFBundleInfoDictionaryVersion': '6.0',
            'CFBundleName': 'AnathemaBTFirmware', 'CFBundlePackageType': 'KEXT', 'CFBundleShortVersionString': VERSION, 'CFBundleVersion': VERSION,
            'IOKitPersonalities': p, 'OSBundleLibraries': lib, 'OSBundleRequired': 'Root'}


if __name__ == '__main__':
    if sys.argv[1:] == ['list']:
        for k, v in INTEL.items():
            print(k, *(f'8087:{i:04x}' for i in v))
        print('mediatek 0e8d:0000-ffff', *MEDIATEK)
        print('qualcomm', *(f'{v:04x}:{i:04x}' for v, l in QUALCOMM.items() for i in l))
        print('qualcomm, untested', *(f'{v:04x}:{i:04x}' for v, l in sorted(QUALCOMM_UNTESTED.items()) for i in l))
        print('realtek 0bda:0000-ffff', *(f'{v:04x}:{i:04x}' for v, l in sorted(REALTEK.items()) for i in l))
    elif sys.argv[1:] == ['check']:
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, 'Info.plist'), 'rb') as f, open(os.path.join(here, 'info.c')) as g:
            if f.read() != plistlib.dumps(plist()):
                sys.exit('Info.plist is not what ids.py writes')
            if f'"{VERSION}"' not in g.read():
                sys.exit(f'info.c does not say version {VERSION}')
    else:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'Info.plist'), 'wb') as f:
            plistlib.dump(plist(), f)
