/* Between the USB transport (AnathemaUSBTrackpad.cpp) and the format of the pad (pad_format.h): only these types. The transport
 * knows nothing of the protocol, the format nothing of USB transfers, time or macOS. No kernel dependencies.
 *
 * pad_format.h includes this file and defines three functions. They keep no state, take any bytes, and read nothing outside
 * the length they are given:
 *
 *   static bool pad_takes(uint16_t vendor, uint16_t product, const PadInterface &i, PadAbout *about);
 *       Is this interface the trackpad of a device it knows? false leaves the interface to macOS's own drivers (the keyboard!).
 *   static PadStep pad_mode(const PadAbout &about, bool fingers, unsigned step, const uint8_t *answer, size_t n, PadRequest *r);
 *       The switch to finger reports (fingers) and back to a mouse, one control request after the other: step 0, 1, 2...
 *       answer, n: what the request of the step before brought, for a request with in = true (n may be shorter than asked).
 *       kPadSend: send r, then ask for the next step. kPadDone: that was all. kPadBad: the answer makes no sense.
 *   static bool pad_decode(const PadAbout &about, const uint8_t *report, size_t n, PadFrame *f);
 *       One report. false: not a whole, sensible finger report (too short, odd length, another kind); f doesn't count then.
 *       A report that says "no finger" is a good one with count 0. */
#pragma once
#include <stdint.h>
#include <stddef.h>

struct PadInterface { uint8_t number, cls, subclass, protocol; };

struct PadAbout {
    uint16_t vendor, product;
    uint8_t interface;                  // as in PadInterface.number, for requests that name it
    uint16_t longest;                   // bytes of the longest report
    int32_t minX, maxX, minY, maxY;     // of PadFrame's places: x grows to the right, y towards the user (turn it round if need be)
    uint32_t width, height;             // of that range on the glass, 0.01 mm
    bool numbered;                      // the reports number their fingers. false: PadFrame.id is not used, the transport follows them
    bool timed;                         // PadFrame.time is the pad's own clock
};

enum PadStep : uint8_t { kPadSend, kPadDone, kPadBad };
struct PadRequest {
    enum { kMost = 64 };
    uint8_t type, request;              // bmRequestType with its direction bit, bRequest
    uint16_t value, index, length;      // length <= kMost
    uint8_t bytes[kMost];               // for a request to the device
};

struct PadFrame {
    enum { kMost = 16 };
    unsigned count;                     // <= kMost: fingers on the glass
    bool button;
    uint16_t time;                      // 100 us, may go round
    struct Finger {
        uint32_t id;                    // the same as long as this finger is down
        int32_t x, y;                   // may lie a little outside the ranges
        uint16_t major, minor;          // the ellipse it touches, larger and smaller axis: the pad's raw numbers, of no known unit; 0: not known
        uint16_t pressure;              // as the pad gives it; 0: not known
        bool palm;                      // the pad itself says so
        bool near;                      // it is coming but hasn't landed, says the pad: some never do. Not known: false
    } finger[kMost];
};
