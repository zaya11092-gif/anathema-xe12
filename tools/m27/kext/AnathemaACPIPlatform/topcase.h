// The built-in keyboard and trackpad of a MacBook from 2015 on: SPI or USB. No ACPI or IOKit in here: tests/topcase_test.cpp.
#pragma once

// These keyboards can sit on SPI or on USB. macOS 27 no longer has Apple's SPI driver for them, but takes any USB keyboard.
// The Mac's own tables have methods for it on the keyboard's device (MacBookAir7,2): UIST and SIST tell whether USB and SPI
// are on, UIEN(1) turns SPI off and USB on by two GPIO lines. Nobody calls UIEN in the tables themselves, so without
// this the keyboard stays the way the firmware left it.
#define AN_TOPCASE "\\_SB.PCI0.SPI1.SPIT"

enum class Topcase { kNotHere, kOnUSB, kLeft, kSwitched, kStuck };

// read(method) is the method's number, below 0 if it is missing or failed; write(method, value) is false if it failed.
// Only a clear "USB is off" is acted on, and only if asked for: otherwise nothing is written.
template <class Read, class Write> static inline Topcase anTopcase(bool wanted, Read read, Write write) {
    int usb = read("UIST");
    if (usb < 0) return Topcase::kNotHere;
    if (usb) return Topcase::kOnUSB;
    if (!wanted) return Topcase::kLeft;
    return write("UIEN", 1) && read("UIST") > 0 ? Topcase::kSwitched : Topcase::kStuck;
}
