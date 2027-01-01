// The part of libkern's object classes ents_object.cpp uses, for the host: reference counts are checked, a collection is
// copied as xnu does it (copyCollection: nested collections are copied, other objects are shared).
#pragma once
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

inline int noMemory; // the call that fails: 1 dictionary, 2 array, 3 string, 4 into the array, 5 into the dictionary

struct OSObject {
    static inline int live;
    int refs = 1;
    OSObject() { live++; }
    virtual ~OSObject() { live--; }
    void retain() { refs++; }
    void release() {
        if (refs <= 0) abort();
        if (--refs == 0) delete this;
    }
};
struct OSCollection : OSObject {
    virtual OSCollection *copyCollection() = 0;
    static OSObject *copyMember(OSObject *o) {
        if (auto *c = dynamic_cast<OSCollection *>(o)) return c->copyCollection();
        o->retain();
        return o;
    }
};
struct OSString : OSObject {
    std::string s;
    explicit OSString(const char *v) : s(v) {}
    static OSString *withCString(const char *v) { return noMemory == 3 ? nullptr : new OSString(v); }
};
struct OSBoolean : OSObject {
    OSBoolean() { live--; } // the kernel's own, never freed
};
inline OSBoolean trueObject;
#define kOSBooleanTrue (&trueObject)
struct OSArray : OSCollection {
    std::vector<OSObject *> v;
    ~OSArray() override { for (auto *o : v) o->release(); }
    void add(OSObject *o) { v.push_back(o); } // takes the caller's reference
    static OSArray *withCapacity(unsigned) { return noMemory == 2 ? nullptr : new OSArray; }
    bool setObject(OSObject *o) { if (noMemory == 4) return false; o->retain(); add(o); return true; }
    void removeObject(unsigned i) { v[i]->release(); v.erase(v.begin() + i); }
    OSCollection *copyCollection() override {
        auto *c = new OSArray;
        for (auto *o : v) c->add(copyMember(o));
        return c;
    }
};
struct OSDictionary : OSCollection {
    static inline bool copyFails;
    std::map<std::string, OSObject *> m;
    ~OSDictionary() override { for (auto &e : m) e.second->release(); }
    static OSDictionary *withCapacity(unsigned) { return noMemory == 1 ? nullptr : new OSDictionary; }
    bool setObject(const char *k, OSObject *o) { if (noMemory == 5) return false; o->retain(); add(k, o); return true; }
    OSObject *getObject(const char *k) const { auto i = m.find(k); return i == m.end() ? nullptr : i->second; }
    void add(const char *k, OSObject *o) { if (auto *old = getObject(k)) old->release(); m[k] = o; }
    OSCollection *copyCollection() override {
        if (copyFails) return nullptr;
        auto *c = new OSDictionary;
        for (auto &e : m) c->add(e.first.c_str(), copyMember(e.second));
        return c;
    }
};
#define OSDynamicCast(type, inst) (dynamic_cast<type *>(static_cast<OSObject *>(inst)))
