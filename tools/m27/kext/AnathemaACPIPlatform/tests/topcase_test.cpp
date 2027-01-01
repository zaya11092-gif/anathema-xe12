// host test: g++ -std=gnu++17 -Wall -o t topcase_test.cpp && ./t
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../topcase.h"

// the two GPIO lines as the MacBookAir7,2's methods use them: in = the line is let go and reads the level on the board
struct Mac {
    bool has = true, fails = false, pulledUp = true;
    int in26 = 0, out26 = 0, in13 = 0, out13 = 1, writes = 0;
    int read(const char *m) const {
        if (!has) return -1;
        if (!strcmp(m, "UIST")) return in26 ? pulledUp : out26;
        return in13 ? 0 : out13;
    }
    bool write(const char *m, int v) {
        writes++;
        if (fails || strcmp(m, "UIEN")) return false;
        if (v) { in13 = 1; in26 = 1; } else { out26 = 0; in26 = 0; }
        return true;
    }
    Topcase run(bool wanted) {
        return anTopcase(wanted, [&](const char *m) { return read(m); }, [&](const char *m, int v) { return write(m, v); });
    }
};

int main() {
    Mac pc; pc.has = false;
    assert(pc.run(true) == Topcase::kNotHere && !pc.writes);            // every other machine
    Mac off;
    assert(off.run(false) == Topcase::kLeft && !off.writes);            // not asked for: only looked at
    Mac on;
    assert(on.run(true) == Topcase::kSwitched && on.writes == 1);
    assert(on.read("UIST") == 1 && on.read("SIST") == 0);
    assert(on.run(true) == Topcase::kOnUSB && on.writes == 1);          // the firmware had it on USB already
    Mac deaf; deaf.fails = true;
    assert(deaf.run(true) == Topcase::kStuck && deaf.writes == 1);
    Mac low; low.pulledUp = false;
    assert(low.run(true) == Topcase::kStuck);                           // the method ran, the line stayed low
    puts("ok");
}
