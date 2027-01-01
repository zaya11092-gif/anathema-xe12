// Host test of ents_object.cpp against oskern.h: references, failures, and that a reader's copy is its own to the bottom.
#include "oskern.h"
#include "../amfi_rules.h"
#include <cstdio>

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; printf("FAIL ents_object_test.cpp:%d: %s\n", __LINE__, what); } } while (0)
#define ALLOW "com.apple.private.tcc.allow"

int main() {
    auto *d = (OSDictionary *)anx_rights_new();
    void *l = anx_rights_list(d, ALLOW);
    CHECK(!anx_right_add(l, "kTCCServiceScreenCapture</string>", 24) && !anx_right_add(l, "kTCCServiceSystemPolicyAllFiles", 31), "two strings");
    auto *list = (OSArray *)d->getObject(ALLOW);
    CHECK(d->refs == 1 && list == l && list->refs == 1 && list->v.size() == 2, "one owner each");
    CHECK(((OSString *)list->v[0])->s == "kTCCServiceScreenCapture" && list->v[0]->refs == 1, "exactly the bytes given");
    std::string longest(ANX_RIGHT_MAX, 'a'), over(ANX_RIGHT_MAX + 1, 'a');
    CHECK(anx_right_add(l, over.c_str(), over.size()) && list->v.size() == 2, "one byte too long");
    CHECK(!anx_right_add(l, longest.c_str(), longest.size()) && ((OSString *)list->v[2])->s == longest, "the longest");
    list->removeObject(2);

    CHECK(!anx_right_true(d, "flag") && d->getObject("flag") == kOSBooleanTrue && kOSBooleanTrue->refs == 2, "a true");
    noMemory = 5;
    CHECK(anx_right_true(d, "flag2") && !d->getObject("flag2"), "no memory for a true");

    const long live = OSObject::live;
    noMemory = 1;
    CHECK(!anx_rights_new(), "no memory for the dictionary");
    for (noMemory = 2; noMemory <= 5; noMemory += 3) CHECK(!anx_rights_list(d, "other") && !d->getObject("other"), "no memory for an array");
    for (noMemory = 3; noMemory <= 4; noMemory++) CHECK(anx_right_add(l, "x", 1) && list->v.size() == 2, "no memory for a string");
    noMemory = 0;
    CHECK(OSObject::live == live, "nothing left over from the failures");

    // slot 0x8: what a caller writes into its copy, at the top or in a nested array, reaches nobody else
    auto *a = (OSDictionary *)anx_ents_asdict(d);
    CHECK(a && a != d && a->refs == 1 && d->refs == 1, "a copy of its own");
    if (a) {
        a->add("com.apple.developer.driverkit.administrator", new OSString("true"));
        ((OSArray *)a->getObject(ALLOW))->removeObject(1);
        a->release();
    }
    auto *b = (OSDictionary *)anx_ents_asdict(d);
    CHECK(b && !b->getObject("com.apple.developer.driverkit.administrator"), "a key another reader added");
    CHECK(b && ((OSArray *)b->getObject(ALLOW))->v.size() == 2, "an element another reader removed");
    if (b) b->release();
    CHECK(list->v.size() == 2, "the program's own object");
    OSDictionary::copyFails = true;
    CHECK(!anx_ents_asdict(d) && d->refs == 1, "no memory for the copy: nothing, not the original");
    OSDictionary::copyFails = false;
    auto *s = new OSString("s");
    CHECK(!anx_ents_asdict(s) && !anx_ents_asdict(nullptr) && s->refs == 1, "no dictionary");
    s->release();
    anx_object_release(d);
    CHECK(OSObject::live == 0 && kOSBooleanTrue->refs == 1, "everything released");
    printf("ents_object_test: %d failures\n", fails);
    return fails != 0;
}
