// host test: g++ -std=gnu++17 -Wall -Werror -o "$TMPDIR/t" tests/gpu_name_test.cpp && "$TMPDIR/t"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../gpu_name.h"

static const char *name(uint16_t v, uint16_t d, uint8_t r = 0) {
    static char out[96];
    anGPUName(v, d, r, out, sizeof out);
    return out;
}

int main() {
    const size_t n = sizeof anGPUNames / sizeof *anGPUNames;
    for (size_t i = 1; i < n; i++)          // the search needs the order
        assert(anGPUNames[i - 1].id < anGPUNames[i].id ||
               (anGPUNames[i - 1].id == anGPUNames[i].id && anGPUNames[i - 1].rev < anGPUNames[i].rev));
    // Read each device's rows in order, independently of the binary search.
    for (size_t i = 0; i < n;) {
        const uint32_t id = anGPUNames[i].id;
        const char *names[256] = {};
        const char *family = nullptr;
        while (i < n && anGPUNames[i].id == id) {
            const AnGPUName &e = anGPUNames[i++];
            const char *s = anGPUNameText + e.name;
            assert(*s && strlen(s) < 96);
            if (e.rev == AN_GPU_NAME_ANY_REV) family = s;
            else { assert(e.rev < 256); names[e.rev] = s; }
        }
        for (unsigned r = 0; r < 256; r++) {
            const char *want = names[r] ? names[r] : family;
            if (!want) continue;
            const char *got = name(uint16_t(id >> 16), uint16_t(id), uint8_t(r));
            if (strcmp(got, want)) {
                fprintf(stderr, "%08x rev %02x: got '%s', expected '%s'\n", id, r, got, want);
                return 1;
            }
        }
    }
    // Same device ID, different cards.
    assert(!strcmp(name(0x1002, 0x744c, 0xc8), "AMD Radeon RX 7900 XTX"));
    assert(!strcmp(name(0x1002, 0x744c, 0xcc), "AMD Radeon RX 7900 XT"));
    // This ID has revision-specific names but no family name.
    assert(!strcmp(name(0x1002, 0x731e, 0), "AMD Graphics (1002:731e)"));
    assert(!strcmp(name(0x1002, 0x13c0, 0xc2), "AMD Radeon 610M"));
    assert(!strcmp(name(0x8086, 0x0412), "Intel HD Graphics 4600"));
    assert(!strcmp(name(0x8086, 0x1912), "Intel HD Graphics 530"));
    assert(!strcmp(name(0x10de, 0x2484), "NVIDIA GeForce RTX 3070"));
    assert(!strcmp(name(0x1af4, 0x1050, 1), "Virtio GPU"));
    assert(!strcmp(name(0x8086, 0xfffe), "Intel Graphics (8086:fffe)"));
    assert(!strcmp(name(0x10de, 0xfffe), "NVIDIA Graphics (10de:fffe)"));
    assert(!strcmp(name(0x1002, 0xfffe), "AMD Graphics (1002:fffe)"));
    assert(!strcmp(name(0xabcd, 0x0001), "Graphics (abcd:0001)"));
    char small[8];
    anGPUName(0x8086, 0x0412, 0, small, sizeof small);
    assert(!strcmp(small, "Intel H"));
    printf("gpu names: %zu entries, %zu bytes of text, ok\n", n, sizeof anGPUNameText);
    return 0;
}
