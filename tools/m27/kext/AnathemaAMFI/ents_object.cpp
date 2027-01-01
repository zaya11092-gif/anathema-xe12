// The object amfi_rules.c puts on a trust cache program's signature (its rights tccd asks about, nothing else), and the
// copies the kernel hands on. Also built on the host (tests/ents_object_test.cpp, tests/oskern.h in place of these headers).
#include "amfi_rules.h"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>

extern "C" void *anx_rights_new(void) {
    return OSDictionary::withCapacity(1);
}

extern "C" void *anx_rights_list(void *dict, const char *key) {
    OSArray *list = OSArray::withCapacity(4);
    if (!list) {
        return nullptr;
    }
    const bool in = ((OSDictionary *)dict)->setObject(key, list);
    list->release(); // the dictionary's now, or gone
    return in ? list : nullptr;
}

extern "C" int anx_right_true(void *dict, const char *key) {
    return ((OSDictionary *)dict)->setObject(key, kOSBooleanTrue) ? 0 : -1;
}

extern "C" int anx_right_add(void *list, const char *s, size_t len) {
    char text[ANX_RIGHT_MAX + 1];
    if (len > ANX_RIGHT_MAX) {
        return -1;
    }
    memcpy(text, s, len);
    text[len] = 0;
    OSString *o = OSString::withCString(text);
    if (!o) {
        return -1;
    }
    const bool in = ((OSArray *)list)->setObject(o);
    o->release();
    return in ? 0 : -1;
}

extern "C" void anx_object_release(void *object) {
    ((OSObject *)object)->release();
}

// Interface slot 0x8. Every caller gets its own copy, nested collections too, because callers write into it: xnu's
// IOUserServer::serviceNewUserClient adds the "administrator" key, and Quarantine takes an element out of the array of
// com.apple.private.tcc.allow for the system installer. With the blob's own object handed out, one such write would stay
// with the program for every later reader.
extern "C" void *anx_ents_asdict(void *object) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, (OSObject *)object);
    OSCollection *copy = dict ? dict->copyCollection() : nullptr;
    OSDictionary *own = OSDynamicCast(OSDictionary, copy);
    if (copy && !own) {
        copy->release();
    }
    return own;
}
