/* Every start in AnathemaPlatform.cpp with each of its steps refused in turn: the driver itself, on a made-up IOKit whose
 * n-th request fails. A start that fails has to leave the power tree, no timer, and nothing it took. Run: test_start.sh */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
static int failAt; static std::string failed;       // which request is refused; what it was
static bool refused(const char *what) { if (!failAt || --failAt) return false; failed = what; return true; }

typedef int IOReturn; typedef uint32_t IOOptionBits, UInt32; typedef uint8_t UInt8; typedef int32_t SInt32; typedef uint64_t UInt64; typedef size_t vm_size_t;
typedef uint64_t clock_sec_t; typedef uint32_t clock_nsec_t, clock_usec_t; typedef int IOHIDReportType;
enum { kIOReturnSuccess = 0, kIOReturnUnsupported, kIOReturnNotFound, kIOReturnNotResponding, kIOReturnTimeout, kIOReturnNoMemory, kIOReturnNotReady };
enum { kIOPMPowerStateVersion1 = 1, kIOPMDeviceUsable = 0x8000, kIOPMPowerOn = 2, IOPMAckImplied = 0, kIORegistryIterateRecursively = 1,
       kIOACPIMessageDeviceNotification = 77, kIOACPIAddressSpaceIDEmbeddedController = 3, kIODirectionOut = 2, kIOHIDReportTypeInput = 0,
       kIODisplayPowerStateOff = 0, kIODisplayPowerStateMinUsable, kIODisplayPowerStateOn, kIOPMClamshellClosed = 1, kIOPMClamshellOpened = 2,
       kIOPMMessageClamshellStateChange = 3, kIOPMSleepNow = 64, kClamshellStateBit = 1, kClamshellSleepBit = 2 };
#define kIODisplayParametersKey "IODisplayParameters"
#define iokit_vendor_specific_msg(n) (0x1000 + (n))
#define kIODisplayBrightnessKey "brightness"
#define kIODisplayLinearBrightnessKey "linear-brightness"
#define kIODisplayBrightnessProbeKey "brightness-probe"
#define kIODisplayLinearBrightnessProbeKey "linear-brightness-probe"
#define kIODisplayPowerStateKey "dsyp"
#define kIODisplayEDIDKey "IODisplayEDID"
#define kAppleClamshellStateKey "AppleClamshellState"
#define kAppleClamshellCausesSleepKey "AppleClamshellCausesSleep"

static int objects, locks;
struct OSObject {
    mutable int refs;
    void *operator new(size_t n) { return calloc(1, n); }
    void operator delete(void *p) { ::free(p); }
    OSObject() : refs(1) { objects++; }
    virtual ~OSObject() { objects--; }
    virtual void free() { delete this; }
    void retain() const { refs++; }
    void release() const { if (!--refs) const_cast<OSObject *>(this)->free(); }
    virtual const char *kind() const { return ""; }
    const OSObject *metaCast(const char *k) const { return strcmp(k, kind()) ? nullptr : this; }
};
#define OSDynamicCast(T, o) dynamic_cast<T *>((OSObject *)(o))
#define OSSafeReleaseNULL(o) do { if (o) (o)->release(); (o) = nullptr; } while (0)
#define OSTypeAlloc(T) (refused("alloc " #T) ? nullptr : new T)
#define OSDeclareDefaultStructors(T)
#define OSDeclareAbstractStructors(T)
#define OSDefineMetaClassAndStructors(T, S)
#define OSDefineMetaClassAndAbstractStructors(T, S)
static SInt32 OSIncrementAtomic(volatile SInt32 *v) { return (*v)++; }
static UInt32 OSBitOrAtomic(UInt32 m, volatile UInt32 *v) { UInt32 o = *v; *v = o | m; return o; } static UInt32 OSBitAndAtomic(UInt32 m, volatile UInt32 *v) { UInt32 o = *v; *v = o & m; return o; }
static SInt32 OSDecrementAtomic(volatile SInt32 *v) { return (*v)--; }
struct OSString : OSObject { std::string s; template <class T = OSString> static T *make(const char *c) { if (refused("string")) return nullptr; T *o = new T; o->s = c; return o; } static OSString *withCString(const char *c) { return make(c); } };
struct OSSymbol : OSString { static OSSymbol *withCString(const char *c) { return make<OSSymbol>(c); } };
struct OSNumber : OSObject { uint64_t v; static OSNumber *withNumber(uint64_t n, unsigned) { if (refused("number")) return nullptr; auto *o = new OSNumber; o->v = n; return o; } uint64_t unsigned64BitValue() { return v; } uint32_t unsigned32BitValue() { return (uint32_t)v; } };
struct OSData : OSObject { std::vector<uint8_t> b; const void *getBytesNoCopy() { return b.data(); } unsigned getLength() { return (unsigned)b.size(); } };
struct OSArray : OSObject { std::vector<OSObject *> a; unsigned getCount() { return (unsigned)a.size(); } OSObject *getObject(unsigned i) { return a[i]; } void free() override { for (auto *o : a) o->release(); OSObject::free(); } };
static int told; static OSObject *given;      // changes the driver told of; the level handed to it
enum { kIOMessageServicePropertyChange = 0x130, kIOReturnBadArgument = 0x2c2, kIOReturnBusy = 0x2d5 };
static OSObject *facp, *acpiTables, *sleepOff, *lockScreen; static int asked;      // asked: times the root domain was told to sleep
struct OSDictionary : OSObject {
    static OSDictionary *withCapacity(unsigned) { return new OSDictionary; } static OSDictionary *withDictionary(OSDictionary *) { return new OSDictionary; }
    template <class K, class V> bool setObject(K, V) { return true; } template <class K> void removeObject(K) {} template <class K> OSObject *getObject(K k) { if constexpr (std::is_convertible_v<K, const char *>) return !strcmp(k, "FACP") ? facp : !strcmp(k, "AnathemaBrightnessLevel") ? given : nullptr; return nullptr; }
};
struct OSBoolean : OSObject {}; static OSBoolean yes, no; static OSBoolean *kOSBooleanTrue = &yes, *kOSBooleanFalse = &no;
struct OSIterator : OSObject { OSObject *getNextObject() { return nullptr; } };

struct IORegistryPlane {}; static IORegistryPlane *gIOServicePlane, devicePlane, *gIODTPlane = &devicePlane;
struct IORegistryEntry : OSObject {
    static const IORegistryPlane *getPlane(const char *) { static IORegistryPlane p; return &p; }
    const char *getName() { return "test"; } void setName(const char *) {}
    IORegistryEntry *copyParentEntry(const IORegistryPlane *) { return nullptr; } IORegistryEntry *getParentEntry(const IORegistryPlane *) { return nullptr; }
    template <class K, class V> void setProperty(K, V, int = 0) {} template <class K> OSObject *getProperty(K k) { if constexpr (std::is_convertible_v<K, const char *>) return !strcmp(k, "SleepDisabled") ? sleepOff : !strcmp(k, "IOConsoleLocked") ? lockScreen : strcmp(k, "ACPI Tables") ? nullptr : acpiTables; return nullptr; } template <class K> OSObject *copyProperty(K) { return nullptr; }
    template <class K> void removeProperty(K) {}
    // the device tree's /product, for as long as a test puts one there
    static inline IORegistryEntry *product, *theWrangler; uint32_t battery; int says;
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry root; return &root; }
    static IORegistryEntry *fromPath(const char *path, const IORegistryPlane *p) { if (p == gIOServicePlane && !strcmp(path, "/IOResources/IODisplayWrangler")) { if (theWrangler) theWrangler->retain(); return theWrangler; } if (!product || p != gIODTPlane || strcmp(path, "/product")) return nullptr; product->retain(); return product; }
    void setProperty(const char *k, uint32_t *v, size_t n) { if (strcmp(k, "builtin-battery")) return; says++; battery = 0; memcpy(&battery, v, n < 4 ? n : 4); }
};
static std::vector<IORegistryEntry *> plane;        // the devices in the ACPI plane
struct IORegistryIterator : OSObject { size_t at; static IORegistryIterator *iterateOver(const IORegistryPlane *, int) { return refused("iterator") ? nullptr : new IORegistryIterator; } IORegistryEntry *getNextObject() { return at < plane.size() ? plane[at++] : nullptr; } };
struct IOPMPowerState { unsigned long a, b, c, d, e[8]; };
struct IOService; struct IOPMrootDomain;
static std::set<IOService *> powerTree;             // who is called at a sleep
static int gIOGeneralInterest;
struct IOService : IORegistryEntry {
    typedef IOReturn (*Interest)(void *, void *, UInt32, IOService *, void *, vm_size_t);
    IOService *under; int attached;
    virtual bool init() { return !refused("init"); }
    virtual bool attach(IOService *p) { if (refused("attach")) return false; under = p; attached++; return true; }
    virtual void detach(IOService *) { attached--; }
    virtual bool start(IOService *) { return !refused("start"); }
    virtual void stop(IOService *) {}
    virtual bool terminate(IOOptionBits = 0) { return true; }
    virtual IOReturn setPowerState(unsigned long, IOService *) { return 0; }
    virtual IOReturn message(UInt32, IOService *, void * = nullptr) { return kIOReturnUnsupported; }
    virtual IOReturn setProperties(OSObject *) { return kIOReturnUnsupported; }
    virtual IOReturn callPlatformFunction(const char *, bool, void *, void *, void *, void *) { return kIOReturnUnsupported; }
    int shown; void registerService() { shown = product ? 1 + product->says : 1; }     // 2: /product had been told by then
    void PMinit() { powerTree.insert(this); } void PMstop() { powerTree.erase(this); }
    void joinPMtree(IOService *) {} void makeUsable() {} void registerPowerDriver(IOService *, IOPMPowerState *, unsigned) {}
    unsigned long lit = 2; unsigned long getPowerState() { return lit; }
    Interest hears; void *who, *ref; void registerInterest(int, Interest f, void *w, void *r = nullptr) { hears = f; who = w; ref = r; }
    IOService *getPlatform() { return this; }
    static inline IOPMrootDomain *domain; static IOPMrootDomain *getPMRootDomain() { return domain; }
    static OSDictionary *serviceMatching(const char *) { return refused("matching") ? nullptr : new OSDictionary; } static inline IOService *there; static IOService *waitForMatchingService(OSDictionary *, uint64_t) { if (there) there->retain(); return refused("wait") ? (there ? there->release() : void(), nullptr) : there; } static OSIterator *getMatchingServices(OSDictionary *) { return nullptr; }
    static IOService *copyMatchingService(OSDictionary *) { return nullptr; }
    template <class A, class B> static void publishResource(A, B) {} template <class... A> IOReturn messageClient(A...) { return 0; } template <class... A> IOReturn messageClients(A...) { told++; return 0; }
    void free() override { if (powerTree.count(this)) { puts("  FAILED: freed while in the power tree"); exit(1); } OSObject::free(); }
};
struct IOPMrootDomain : IOService { IOReturn receivePowerNotification(UInt32 m) { asked += m == kIOPMSleepNow; return 0; } };
struct IOACPIAddress { uint64_t addr64; };
struct IOACPIPlatformDevice : IOService {
    std::map<std::string, std::function<OSObject *()>> says; std::string id;
    const char *kind() const override { return "IOACPIPlatformDevice"; }
    bool compareName(OSString *s, OSString **) { return s->s == id; }
    IOReturn validateObject(const char *n) { return says.count(n) ? kIOReturnSuccess : kIOReturnNotFound; }
    IOReturn evaluateObject(const char *n, OSObject **r = nullptr, OSObject **a = nullptr, int c = 0, int = 0) { if (c == 1 && a && *a && !strcmp(n, "_BCM")) { level = (int)((OSNumber *)*a)->v; if (told_) told_(level); } if (!says.count(n)) return kIOReturnNotFound; if (refused(n)) return kIOReturnNoMemory; OSObject *made = says[n](); if (r) *r = made; else OSSafeReleaseNULL(made); return 0; }
    static inline int level = -1;       // what _BCM was last told
    static inline std::function<void(int)> told_;     // and what that does to the panel
    template <class H> IOReturn registerAddressSpaceHandler(int, H, void *who, int) { if (refused("handler")) return kIOReturnNoMemory; handler = who; return 0; }
    void *handler;
};
static uint16_t pm1, pm1on; static int reports;
struct IOPMPowerSource : IOService {
    void setBatteryInstalled(bool) {} void setExternalConnected(bool) {} void setExternalChargeCapable(bool) {} void setIsCharging(bool) {} void setCurrentCapacity(unsigned) {}
    void setMaxCapacity(unsigned) {} void setVoltage(unsigned) {} void setAmperage(int) {} void setCycleCount(unsigned) {} void setTimeRemaining(int) {} void setAtCriticalLevel(bool) {}
    void setAtWarnLevel(bool) {} void updateStatus() {} void setAdapterInfo(int) {} void setLocation(int) {} void setManufacturer(const OSSymbol *) {} void setModel(const OSSymbol *) {} void setDeviceName(const OSSymbol *) {} void setSerial(const OSSymbol *) {}
    bool settingsChangedSinceUpdate; template <class... A> void setPSProperty(A...) {}
};
struct IOMemoryDescriptor : OSObject {};
struct IOBufferMemoryDescriptor : IOMemoryDescriptor { static IOBufferMemoryDescriptor *withBytes(const void *, size_t, int) { return refused("buffer") ? nullptr : new IOBufferMemoryDescriptor; } };
struct IOHIDDevice : IOService {
    virtual IOReturn newReportDescriptor(IOMemoryDescriptor **) const = 0;
    bool start(IOService *p) override { IOMemoryDescriptor *d = nullptr; if (!IOService::start(p) || newReportDescriptor(&d) || !d) return false; d->release(); return true; }
    virtual OSString *newTransportString() const { return nullptr; } virtual OSString *newManufacturerString() const { return nullptr; } virtual OSString *newProductString() const { return nullptr; }
    virtual OSNumber *newVendorIDNumber() const { return nullptr; } virtual OSNumber *newProductIDNumber() const { return nullptr; } virtual OSNumber *newLocationIDNumber() const { return nullptr; }
    IOReturn handleReport(IOMemoryDescriptor *, IOHIDReportType, IOOptionBits) { reports++; return 0; }
};
static std::map<std::string, int> offered;      // the display's parameters, as macOS reads them
struct IODisplay : IOService { static bool addParameter(OSDictionary *, const OSSymbol *k, int, int) { offered[k->s] = -1; return true; }
    static bool setParameter(OSDictionary *, const OSSymbol *k, int v) { if (!offered.count(k->s)) return false; offered[k->s] = v; return true; } };
struct IODisplayParameterHandler : IOService {
    virtual bool setDisplay(IODisplay *) { return true; } virtual bool doIntegerSet(OSDictionary *, const OSSymbol *, UInt32) { return false; }
    virtual bool doDataSet(const OSSymbol *, OSData *) { return false; } virtual bool doUpdate() { return true; }
};
struct IOEventSource : OSObject {};
struct IOWorkLoop : OSObject {
    typedef IOReturn (*Action)(OSObject *, void *, void *, void *, void *); std::set<IOEventSource *> in;
    static IOWorkLoop *workLoop() { return refused("work loop") ? nullptr : new IOWorkLoop; }
    IOReturn addEventSource(IOEventSource *s) { if (refused("event source")) return kIOReturnNoMemory; s->retain(); in.insert(s); return 0; }
    IOReturn removeEventSource(IOEventSource *s) { if (in.erase(s)) s->release(); return 0; }
    IOReturn runAction(Action a, OSObject *t) { return a(t, nullptr, nullptr, nullptr, nullptr); }
};
static int armed, soon;
struct IOTimerEventSource : IOEventSource { bool on; OSObject *whose; void (*what)(OSObject *, IOTimerEventSource *); template <class A> static IOTimerEventSource *timerEventSource(OSObject *o, A a) { if (refused("timer")) return nullptr; auto *t = new IOTimerEventSource; t->whose = o; t->what = a; return t; }
    void ring() { if (!on) return; on = false; armed--; what(whose, this); }
    void setTimeoutMS(UInt32 ms) { soon += ms == 1; armed += !on; on = true; } void free() override { armed -= on; OSObject::free(); } };
struct IOLock {}; static IOLock *IOLockAlloc() { if (refused("lock")) return nullptr; locks++; return new IOLock; } static void IOLockFree(IOLock *l) { locks--; delete l; } static void IOLockLock(IOLock *) {} static void IOLockUnlock(IOLock *) {}
static int lines; static void IOLog(const char *, ...) { lines++; }
static void IODelay(unsigned) {} static void IOSleep(unsigned) {} static uint64_t clockNow; static void clock_get_uint64(uint64_t *t) { *t = clockNow; }
#define clock_get_uptime clock_get_uint64
 static void absolutetime_to_nanoseconds(uint64_t a, uint64_t *n) { *n = a; }
static uint64_t seconds; static void clock_get_system_nanotime(clock_sec_t *s, clock_nsec_t *n) { *s = seconds; *n = 0; }
static void clock_get_calendar_microtime(clock_sec_t *s, clock_usec_t *u) { *s = 0; *u = 0; }
static int muteArg = -1;
static int queryArg = -1; static bool PE_parse_boot_argn(const char *n, void *v, int) { if (!strcmp(n, "anec_mute") && muteArg >= 0) { *(uint32_t *)v = (uint32_t)muteArg; return true; } if (queryArg < 0 || strcmp(n, "anec_query")) return false; *(uint32_t *)v = (uint32_t)queryArg; return true; }

// the embedded controller's ports; without a model the status reads 0: takes everything, answers nothing
static struct { bool on, silent, keeps; uint8_t ram[256], status, out, command, at, event; int step, writes, touched; } ecm;
static uint8_t ecIn(uint16_t p) { ecm.touched++; if (p == 0x62) { ecm.status = 0; return ecm.out; } return ecm.status | (ecm.event ? 0x20 : 0); }
static void ecOut(uint16_t p, uint8_t v) {
    ecm.touched++; if (!ecm.on || ecm.silent) return;
    if (p == 0x66 && v == 0x84) { ecm.out = ecm.event; ecm.event = 0; ecm.status = 1; ecm.step = 0; }
    else if (p == 0x66) { ecm.command = v; ecm.step = 1; }
    else if (ecm.step == 1) { ecm.at = v; ecm.step = 2; if (ecm.command == 0x80) { ecm.out = ecm.ram[v]; ecm.status = 1; ecm.step = 0; } }
    else if (ecm.step == 2) { if (!ecm.keeps) ecm.ram[ecm.at] = v; ecm.writes++; ecm.step = 0; }
}
enum : uint64_t { NSEC_PER_SEC = 1000000000 };
#define protected public      // poll() by hand
#define private public
#include "driver.inc"
#undef protected
#undef private

// a display driver with the panel's own PWM
struct Light : IOACPIPlatformDevice {
    bool taken = false, silent = false; int level = 80, sets = 0;
    IOReturn callPlatformFunction(const char *n, bool, void *what, void *v, void *out, void *) override {
        if (strcmp(n, kPanelLightCall)) return kIOReturnUnsupported;
        if ((uintptr_t)what == kPanelLightTake) { if (refused("take")) return kIOReturnUnsupported; taken = true; return 0; }
        if (silent) return kIOReturnNotResponding;
        if ((uintptr_t)what == kPanelLightSet && !taken) return kIOReturnUnsupported;
        if ((uintptr_t)what == kPanelLightSet) { level = (unsigned)(uintptr_t)v == kPanelLightOff ? -2 : (int)(uintptr_t)v; sets++; return 0; }
        *(uint32_t *)out = (uint32_t)level; return 0;
    }
};
static int bad;
static int holders() { int n = 0; for (auto *e : plane) n += e->refs; return n; }
template <class T> static void every(const char *name, IOACPIPlatformDevice *on)
{
    int n = 1;
    for (bool more = true; more; n++) {
        const int had = objects, held = locks, ticking = armed, hold = holders(), own = on->refs;
        on->handler = nullptr; failed.clear(); failAt = n; T *d = new T; lines = 0;
        const bool up = d->start(on); more = !failAt; failAt = 0;
        auto wrong = [&](const char *what) { printf("  FAILED: %s, request %d (%s): %s\n", name, n, failed.c_str(), what); bad++; };
        if (up && failed == "take") wrong("goes on though the driver refused its light");
        if (up) {           // it does without that one, or nothing was refused; it stays, like the real ones
            if (!more && powerTree.count(d) != (dynamic_cast<AnathemaPolled *>(d) != nullptr)) wrong("does not hear of a sleep");
            continue;
        }
        if (powerTree.count(d)) { wrong("a dead service in the power tree"); powerTree.erase(d); }
        if (on->handler) wrong("its handler stays with the firmware");
        d->release();
        if (objects != had) { printf("  %d objects left: ", objects - had); wrong("objects are left"); }
        if (holders() != hold || on->refs != own) wrong("a device is still held");
        if (locks != held) wrong("a lock is left");
        if (armed != ticking) wrong("a timer still runs");
    }
    printf("%s: %d requests refused in turn\n", name, n - 2);
    if (n < 4) { puts("  FAILED: too few"); bad++; }
}
int main()
{
    auto number = [](uint64_t v) { return [v]() -> OSObject * { auto *o = new OSNumber; o->v = v; return o; }; };
    auto *ec = new IOACPIPlatformDevice; ec->id = "PNP0C09"; ec->says["_REG"] = number(0);
    auto *lid = new IOACPIPlatformDevice; lid->says["_LID"] = number(1);
    auto *battery = new IOACPIPlatformDevice;
    auto *panel = new IOACPIPlatformDevice; panel->says["_BCM"] = number(0); panel->says["_BQC"] = number(50);
    panel->says["_BCL"] = []() -> OSObject * { auto *a = new OSArray; for (int v : {100, 50, 10, 50, 100}) { auto *n = new OSNumber; n->v = v; a->a.push_back(n); } return a; };
    plane = {ec, lid, battery, panel};
    every<AnathemaEC>("embedded controller", ec);
    queryArg = 0; every<AnathemaEC>("embedded controller, anec_query=0", ec); queryArg = -1;
    {   // firmware that keeps the charger in a variable which only its query method writes (MacBookAir7,2: PWRS, _Q21)
        auto check = [&](bool ok, const char *what) { if (!ok) { printf("  FAILED: stored charger: %s\n", what); bad++; } };
        for (int arg : {-1, 50, 0}) {
            auto *e = new IOACPIPlatformDevice; int stored = 1, ran = 0; e->says["_REG"] = number(0);
            e->says["_Q21"] = [&]() -> OSObject * { UInt64 b = 0; IOACPIAddress a; a.addr64 = 0x20; AnathemaEC::handle(0, a, &b, 8, 0, e->handler); stored = (int)b; ran++; return number(0)(); };
            ecm.on = true; ecm.ram[0x20] = 1; queryArg = arg; clockNow += 3600000000000ull; auto *d = new AnathemaEC; check(d->start(e), "no start");
            ecm.ram[0x20] = 0; ecm.event = 0x21;                    // pulled: the controller has an event
            if (d->queryTimer) AnathemaEC::queryFired(d, nullptr);
            if (arg) check(d->queryPeriod == (arg < 0 ? 100u : 50u) && ran == 1 && !stored && !ecm.event, "still there after it was pulled");
            else check(!d->queryTimer && !ran && ecm.event == 0x21, "anec_query=0 is not off");
            queryArg = -1; ecm.event = 0; ecm.on = false; ecm.status = 0; AnathemaEC::withLatch = nullptr;
        }
    }
    {   // the mute key of a ThinkPad: the latch in the controller, named by the firmware
        auto check = [&](bool ok, const char *what) { if (!ok) { printf("  FAILED: mute latch: %s\n", what); bad++; } };
        auto *hkey = new IOACPIPlatformDevice; hkey->id = "LEN0268";
        every<AnathemaMuteLatch>("mute latch", hkey);
        int from = 0x30, bit = 0x40;        // where the firmware's HMUT lies
        auto *e = new IOACPIPlatformDevice; e->says["_REG"] = number(0);
        e->says["HMUT"] = [&]() -> OSObject * { UInt64 b = 0; IOACPIAddress a; a.addr64 = (uint64_t)from; AnathemaEC::handle(0, a, &b, 8, 0, e->handler); auto *n = new OSNumber; n->v = (b & bit) != 0; return n; };
        ecm.on = true;
        auto begin = [&](int arg) { AnathemaEC::withLatch = nullptr; ecm.writes = 0; ecm.silent = false; clockNow += 1000000000ull * 3600; (new AnathemaEC)->start(e); muteArg = arg; auto *m = new AnathemaMuteLatch; bool up = m->start(hkey); return up ? m : nullptr; };
        auto polls = [&](AnathemaMuteLatch *m, int n) { while (n--) { clockNow += 500000000; m->poll(); } };
        ecm.ram[0x30] = 0x4a; auto *m = begin(1); polls(m, 1); check(ecm.ram[0x30] == 0x0a && ecm.writes == 1, "left by Windows, not lifted at the start");
        polls(m, 5); check(ecm.writes == 1, "written though it is clear"); ecm.ram[0x30] |= 0x40; polls(m, 1); check(ecm.ram[0x30] == 0x0a, "set by the key, not lifted");
        m->setPowerState(0, nullptr); ecm.ram[0x30] |= 0x40; ecm.touched = 0; polls(m, 5); check(!ecm.touched, "touches the controller while asleep");
        m->setPowerState(1, nullptr); polls(m, 1); check(ecm.ram[0x30] == 0x0a, "not lifted after a sleep");
        ecm.keeps = true; ecm.ram[0x30] |= 0x40; ecm.writes = 0; polls(m, 100); check(ecm.writes == 3, "a controller that keeps it: not three writes");
        m->setPowerState(0, nullptr); m->setPowerState(1, nullptr); polls(m, 100); check(ecm.writes == 6, "a sleep doesn't give it another chance"); ecm.keeps = false; ecm.ram[0x30] = 0x0a; polls(m, 2);
        ecm.silent = true; ecm.ram[0x30] |= 0x40; ecm.writes = 0; polls(m, 200); int quiet = 0; for (int i = 0; i < 20; i++) { ecm.touched = 0; polls(m, 1); quiet += !ecm.touched; } check(quiet >= 15 && !ecm.writes, "goes on at a dead controller");
        ecm.silent = false; polls(m, 400); check(ecm.ram[0x30] == 0x0a, "not lifted once the controller answers again");
        ecm.ram[0x30] = 0x4a; m = begin(-1); polls(m, 50); check(ecm.ram[0x30] == 0x4a && !ecm.writes, "written without being asked");
        check(!begin(0), "starts with anec_mute=0");
        from = 0x31; ecm.ram[0x31] = 0x40; m = begin(1); polls(m, 50); check(!ecm.writes, "written though the firmware has the bit in another byte");
        from = 0x30; bit = 0x20; m = begin(1); polls(m, 50); check(!ecm.writes, "written though the firmware's bit is another one");
        bit = 0x40; ecm.ram[0x30] = 0xff; m = begin(1); polls(m, 50); check(!ecm.writes, "written to a byte of all ones");
        ecm.ram[0x30] = 0x4a; e->says.erase("HMUT"); m = begin(1); polls(m, 50); check(!ecm.writes, "written though the firmware doesn't know the bit");
        ecm.on = false; ecm.status = 0; muteArg = -1; AnathemaEC::withLatch = nullptr;
    }
    every<AnathemaBattery>("battery", battery);
    {   // /product says "a built-in battery" once the first one is found, before anybody can see its power source, and once only
        auto check = [&](bool ok, const char *what) { if (!ok) { printf("  FAILED: battery in the device tree: %s\n", what); bad++; } };
        auto *p = IORegistryEntry::product = new IORegistryEntry; const int had = p->refs;
        auto *d = new AnathemaBattery; d->start(battery); d->poll();
        check(!d->source && !p->says, "said without a battery");
        d->publish(BatteryInfo(), BatteryState(), true); check(p->says == 1 && p->battery == 1, "not said"); check(d->source && d->source->shown == 2, "said after the power source was shown");
        d->publish(BatteryInfo(), BatteryState(), false); check(p->says == 1, "said again"); check(p->refs == had, "still held");
        IORegistryEntry::product = nullptr; d = new AnathemaBattery; d->start(battery);
        d->publish(BatteryInfo(), BatteryState(), true); check(d->source && d->source->shown, "no power source without /product");
    }
    every<AnathemaLid>("lid", lid);
    every<AnathemaPanel>("panel", panel);
    {   // the display driver's light: only without the firmware's own
        auto *gpu = new Light;
        if ((new AnathemaPanelDirect)->start(gpu) || gpu->taken) { puts("  FAILED: took the display driver's light beside the firmware's"); bad++; }
        plane = {ec, lid, battery};
        every<AnathemaPanelDirect>("the display driver's light", gpu);
        gpu = new Light; gpu->taken = true; gpu->retain(); offered.clear();
        auto *l = new AnathemaBacklight; auto *d = new IODisplay; d->setProperty(kIODisplayParametersKey, new OSDictionary); l->init(); l->startPanel(gpu, nullptr, gpu); l->setDisplay(d); l->doUpdate();
        auto is = [&](const char *what, int want, int value) { if (gpu->level != want || (int)l->value != value) { printf("  FAILED: driver's light, %s: %d, value %u\n", what, gpu->level, l->value); bad++; } };
        is("found as it was", 80, 819); if (gpu->sets) { puts("  FAILED: driver's light: set at the start"); bad++; }
        auto slider = [&](int v) { l->doIntegerSet(nullptr, l->askKey, v); l->doUpdate(); l->doIntegerSet(nullptr, l->linearKey, offered["linear-brightness-probe"]); };
        slider(1024); is("top", 100, 1024); slider(0); is("lowest step, still lit", 4, 0);
        l->doIntegerSet(nullptr, l->powerKey, 0); is("off", -2, 0); l->doIntegerSet(nullptr, l->powerKey, 2); is("on again", 4, 0);
        gpu->level = 50; l->macSets = false; l->step(kBrightnessStep, 0); is("a key after the firmware set it", 56, 576);
        gpu->silent = true; slider(1024); is("no answer", 56, 1024); l->read(); is("no answer to a question", 56, 1024); gpu->silent = false; slider(1024); is("answers again", 100, 1024);
        // WindowServer drops the light when its update draws a frame: only the question comes
        auto ask = [&](int v) { l->doIntegerSet(nullptr, l->askKey, v); l->doUpdate(); };
        ask(512); is("asked, the time isn't up", 100, 1024); l->macSets = false; l->timer->ring(); is("asked and never set", 50, 512); if (!l->macSets) { puts("  FAILED: a followed-up question isn't macOS's light"); bad++; }
        gpu->sets = 0; l->timer->ring(); slider(1024); l->timer->ring(); is("set by macOS", 100, 1024); if (gpu->sets != 1) { printf("  FAILED: driver's light: set %d times\n", gpu->sets); bad++; }
        ask(300); ask(400); ask(512); l->timer->ring(); is("a drag that was never set", 50, 512); ask(400); l->doIntegerSet(nullptr, l->linearKey, 300); is("an older value comes late", 29, 300); l->timer->ring(); is("and the last question still counts", 39, 400);
        slider(700); l->doIntegerSet(nullptr, l->linearKey, 200); l->timer->ring(); is("set later without a question", 20, 200);
        ask(512); l->doIntegerSet(nullptr, l->powerKey, 0); l->timer->ring(); is("followed up while the display is off", -2, 512); l->doIntegerSet(nullptr, l->powerKey, 2); is("and on again", 50, 512); ask(1024);
        auto *t = l->timer; t->retain(); l->release(); if (t->refs != 1) { puts("  FAILED: driver's light: the timer still runs after the end"); bad++; }
        l = new AnathemaBacklight; l->init(); gpu->retain(); l->startPanel(gpu, nullptr, gpu);
        const int had = gpu->refs; l->release(); if (gpu->refs != had - 1) { puts("  FAILED: driver's light: still held after the end"); bad++; }
        plane = {ec, lid, battery, panel};
    }
    {   // a Mac: _BCM only remembers the level, _BQC says 0, and APP0002 is there. The driver's light, behind the service the firmware's brightness has made
        auto *mac = new IOACPIPlatformDevice; int kept = 0; int asked = 0;
        mac->says["_BCM"] = number(0); mac->says["_BQC"] = [&kept]() -> OSObject * { auto *o = new OSNumber; o->v = kept; return o; };
        mac->says["_BCL"] = []() -> OSObject * { auto *a = new OSArray; for (int v = 0; v < 103; v++) { auto *n = new OSNumber; n->v = v == 0 ? 100 : v == 1 ? 50 : v - 2; a->a.push_back(n); } return a; };
        auto *apple = new IOACPIPlatformDevice; apple->id = "APP0002";
        IOACPIPlatformDevice::told_ = [&](int l) { kept = l; asked++; };
        plane = {ec, lid, battery, mac, apple};
        auto start = [&](int now) { kept = now; auto *p = new AnathemaPanel; p->start(panel); IOService::there = p; auto *d = new IODisplay; d->setProperty(kIODisplayParametersKey, new OSDictionary); offered.clear(); p->backlight->setDisplay(d); p->backlight->doUpdate(); asked = 0; return p; };
        auto *p = start(0); auto *b = p->backlight;
        auto check = [&](bool ok, const char *what) { if (!ok) { printf("  FAILED: a Mac: %s\n", what); bad++; } };
        auto *gpu = new Light; gpu->level = 21;
        auto is = [&](const char *what, int want, int value) { if (gpu->level != want || (int)b->value != value || offered["linear-brightness"] != value) { printf("  FAILED: a Mac, %s: panel %d, value %u, shown %d\n", what, gpu->level, b->value, offered["linear-brightness"]); bad++; } };
        auto slider = [&](int v) { b->doIntegerSet(nullptr, b->askKey, v); b->doUpdate(); b->doIntegerSet(nullptr, b->linearKey, offered["linear-brightness-probe"]); };
        is("before the display driver", 21, 0); every<AnathemaPanelDirect>("a Mac's light", gpu);
        kept = 0; auto *direct = new AnathemaPanelDirect; check(direct->start(gpu) && gpu->taken, "the driver's light is not used"); check(kept == 0, "the firmware's own level is not put back"); asked = 0;
        is("found as it was", 21, 215); check(!gpu->sets, "set at the start");
        // WindowServer opens the display: every parameter written back as it was found (a start of 26C62, the driver's own record)
        auto opened = [&] { b->doUpdate(); auto was = offered; for (auto *k : {b->brightnessKey, b->linearKey, b->askKey, b->answerKey, b->powerKey}) b->doIntegerSet(nullptr, k, k == b->powerKey ? 2 : was[k->s]); b->doUpdate(); b->timer->ring(); };
        opened(); is("the display opened", 21, 215); b->chosen = false; given = (OSNumber *)number(410)(); b->setProperties(new OSDictionary); given = nullptr; is("the last session's level", 40, 410); opened(); is("and the display opened", 40, 410);
        slider(1024); is("top", 100, 1024); slider(512); is("middle", 50, 512); slider(0); is("lowest step, still lit", 4, 0);
        b->doIntegerSet(nullptr, b->powerKey, 0); is("off", -2, 0); b->doIntegerSet(nullptr, b->powerKey, 2); is("on again", 4, 0); check(!asked, "the firmware is still told");
        slider(512); const int before = gpu->refs; direct->stop(gpu); check(gpu->refs == before - 1 && !b->light, "the light is still held after the driver left");
        gpu->sets = 0; slider(1024); check(kept == 100 && !gpu->sets, "the driver is asked after it left");
        p = start(0); b = p->backlight; b->set(300); gpu = new Light; gpu->level = 21; check((new AnathemaPanelDirect)->start(gpu) && gpu->level == 29, "a level chosen before the driver came is lost");
        // the PCs stay as they are
        auto pc = [&](const char *what, bool works, bool app, bool silent, int at = 80) {
            plane = {ec, lid, battery, mac}; if (app) plane.push_back(apple);
            auto *p = start(at); auto *gpu = new Light; gpu->silent = silent; gpu->level = at; IOACPIPlatformDevice::told_ = [&, gpu, works](int l) { kept = l; asked++; if (works) gpu->level = l; };
            if ((new AnathemaPanelDirect)->start(gpu) || gpu->taken || p->backlight->light) { printf("  FAILED: %s: the display driver's light is used\n", what); bad++; }
            if (!app && asked) { printf("  FAILED: %s: the firmware's light was tried\n", what); bad++; }
            if (gpu->level != at || kept != at) { printf("  FAILED: %s: the panel is left at %d\n", what, gpu->level); bad++; }
        };
        pc("a PC", true, false, false); pc("a PC lit by its embedded controller", false, false, false); pc("APP0002 and a _BCM that works", true, true, false); pc("the same at a middle level", true, true, false, 50); pc("the same at the highest", true, true, false, 100); pc("a driver that can't say", false, true, true);
        const auto all = mac->says["_BCL"]; mac->says["_BCL"] = []() -> OSObject * { auto *a = new OSArray; for (int v : {100, 10, 10, 100}) { auto *n = new OSNumber; n->v = v; a->a.push_back(n); } return a; }; pc("two levels only", true, true, false, 100); mac->says["_BCL"] = all;
        plane = {ec, lid, battery, mac, apple}; start(0); gpu = new Light; gpu->level = 21; IOACPIPlatformDevice::told_ = [&](int l) { gpu->level = l; };
        check(!(new AnathemaPanelDirect)->start(gpu) && gpu->level == 4, "a _BCM that works and a _BQC that wrongly says 0: not lit");
        IOACPIPlatformDevice::told_ = nullptr; IOService::there = nullptr; plane = {ec, lid, battery, panel};
    }
    auto *fadt = new OSData; fadt->b.resize(116); fadt->b[57] = 6; fadt->b[88] = 4;
    facp = fadt; acpiTables = new OSDictionary;
    every<AnathemaButtons>("buttons", panel);
    auto *b = new AnathemaButtons; b->start(panel);
    auto look = [&](int want, const char *what) { reports = 0; b->poll(); if (reports != want) { printf("  FAILED: buttons, %s: %d reports\n", what, reports); bad++; } };
    pm1 = 0x100; look(0, "pressed before the start"); seconds += 2; pm1 = 0x100; look(1, "a press"); look(0, "still held"); look(0, "still held"); look(1, "let go"); look(0, "once only");
    pm1 = 0x200; look(1, "Sleep");
    b->setPowerState(0, nullptr); pm1 = 0x100; look(0, "while asleep"); look(0, "while asleep"); look(0, "while asleep");
    b->setPowerState(1, nullptr); look(1, "let go at the wake, and the press that woke it is none"); seconds += 2; pm1 = 0x100; look(1, "the first after a sleep"); if (pm1on != 0x300) { printf("  FAILED: buttons, events on: %x\n", pm1on); bad++; }
    // a button that is a device: only Notify(0x80) tells of it; `b` has both kinds. Polls while held: 3 = sleep, 8 = the dialog
    auto *power = new IOACPIPlatformDevice, *sleepy = new IOACPIPlatformDevice; power->id = "PNP0C0C"; sleepy->id = "PNP0C0E"; plane.push_back(power); plane.push_back(sleepy);
    auto notify = [](IOACPIPlatformDevice *d, UInt32 code) { if (d->hears) d->hears(d->who, d->ref, kIOACPIMessageDeviceNotification, d, &code, sizeof code); };
    auto let = [&](const char *what, int polls) { int n = 0; while (b->held.down && n < 20) { b->poll(); n++; } if (n != polls) { printf("  FAILED: buttons, %s: held for %d polls, not %d\n", what, n, polls); bad++; } };
    auto down = [&](const char *what, int want) { b->poll(); if (b->held.down != want) { printf("  FAILED: buttons, %s: %x, not %x\n", what, b->held.down, want); bad++; } };
    let("over", 3); b->ready(); seconds = 10;
    notify(power, 0x80); pm1 = 0x100; down("told of and latched", 0x100); soon = 0; notify(power, 0x80); if (soon) { puts("  FAILED: a second word shortens the hold"); bad++; } let("one press, its second word is no other", 3); down("nothing after it", 0);
    IOService::domain = new IOPMrootDomain; pm1 = 0x100; down("sleep allowed", 0x100); let("sleep allowed", 3); sleepOff = kOSBooleanFalse; pm1 = 0x100; down("said to be allowed", 0x100); let("said to be allowed", 3);
    sleepOff = kOSBooleanTrue; pm1 = 0x100; down("sleep switched off", 0x100); let("sleep switched off: the dialog", 8); sleepOff = nullptr; IOService::domain = nullptr;
    // the lock screen: macOS drops the key there, so the driver asks for the sleep and reports no key
    auto ask = [&](const char *what, uint16_t bit, int want, int key) { asked = reports = 0; pm1 = bit; b->poll(); b->poll(); if (asked != want || !!b->held.down != !!key) { printf("  FAILED: buttons, %s: asked %d times, key %x\n", what, asked, b->held.down); bad++; } int n = 0; while (b->held.down && n++ < 20) b->poll(); seconds += 2; };
    auto again = [&] { asked = 0; for (int i = 0; i < 12; i++) { seconds += !(i % 4); pm1 = 0x100; b->poll(); } if (asked != 1) { printf("  FAILED: buttons, locked, pressed on and on: asked %d times\n", asked); bad++; } seconds += 2; };
    lockScreen = kOSBooleanTrue; ask("locked, no root domain", 0x100, 0, 1);
    IOService::domain = new IOPMrootDomain; ask("locked", 0x100, 1, 0); ask("locked, Sleep", 0x200, 1, 0); again(); if (reports) { puts("  FAILED: buttons, a key as well"); bad++; }
    sleepOff = kOSBooleanTrue; ask("locked, sleep switched off", 0x100, 0, 1); sleepOff = nullptr;
    lockScreen = kOSBooleanFalse; ask("unlocked", 0x100, 0, 1); lockScreen = kOSBooleanTrue;
    auto *dim = new IOService; IORegistryEntry::theWrangler = dim; dim->lit = 1; asked = 0; pm1 = 0x100; b->poll(); if (asked || b->hurry != 100) { puts("  FAILED: buttons, locked and dark: only light"); bad++; } b->poll();
    ask("locked and dark, Sleep", 0x200, 1, 0); lockScreen = nullptr; ask("dark, Sleep", 0x200, 1, 0); IORegistryEntry::theWrangler = nullptr;
    // a button that sticks: after the wake it says "pressed" for ever; let go, it works
    lockScreen = kOSBooleanTrue; b->setPowerState(0, nullptr); b->setPowerState(1, nullptr); b->poll(); asked = 0; for (int i = 0; i < 40; i++) { seconds += i & 1; pm1 = 0x100; b->poll(); }
    if (asked || b->held.down) { printf("  FAILED: buttons, stuck since the wake: asked %d times\n", asked); bad++; } seconds += 2; ask("let go", 0x100, 1, 0); lockScreen = nullptr; IOService::domain = nullptr;
    auto *screen = new IOService; IORegistryEntry::theWrangler = screen; const int screens = screen->refs;
    for (unsigned long state : {4, 3}) { screen->lit = state; pm1 = 0x100; down("display on or dimmed", 0x100); let("display on or dimmed", 3); }
    for (OSBoolean *off : {(OSBoolean *)nullptr, kOSBooleanTrue}) for (unsigned long state : {2, 1, 0}) { screen->lit = state; sleepOff = off; pm1 = 0x100; down("display off", 0x100); if (b->hurry != 100) { printf("  FAILED: buttons, display off: let go after %u ms\n", (unsigned)b->hurry); bad++; } let("display off: light only", 1); }
    if (screen->refs != screens) { puts("  FAILED: buttons, the wrangler is still held"); bad++; } sleepOff = nullptr; IORegistryEntry::theWrangler = nullptr;
    fadt->b[112] = 0x30; const int touched = pm1on; pm1 = 0x300; b = new AnathemaButtons; if (!b->start(panel)) { puts("  FAILED: not started for a button that is a device"); bad++; }
    if (b->period || b->every) { puts("  FAILED: polls registers it doesn't have"); bad++; }
    b->ready(); b->poll(); seconds = 20; down("registers without buttons are left alone", 0); if (pm1 != 0x300 || pm1on != touched) { puts("  FAILED: registers without buttons touched"); bad++; }
    notify(power, 2); down("it woke the PC, no press", 0); notify(power, 0x80); down("the device", 0x100); if (b->hurry != 250) { puts("  FAILED: nobody lets go of it"); bad++; } let("the device", 3); if (b->hurry) { puts("  FAILED: polls on for nothing"); bad++; }
    notify(sleepy, 0x80); down("the Sleep device", 0x200); let("the Sleep device", 3);
    b->setPowerState(0, nullptr); notify(power, 0x80); b->setPowerState(1, nullptr); down("told of while asleep", 0); notify(power, 0x80); down("told of right after the wake", 0); seconds = 23; down("and not later either", 0); notify(power, 0x80); down("the first press after it", 0x100); let("the first press after it", 3);
    plane.pop_back(); plane.pop_back();
    // the slider: macOS asks, reads the answer, sets what the answer says; nothing answered = nothing set
    for (auto list : {std::vector<int>{100, 50, 0, 1, 5, 10, 50, 100}, std::vector<int>{255, 40, 12, 40, 128, 255}}) {
        panel->says["_BCL"] = [list]() -> OSObject * { auto *a = new OSArray; for (int v : list) { auto *n = new OSNumber; n->v = v; a->a.push_back(n); } return a; };
        panel->says["_BQC"] = number(list.back()); offered.clear(); auto &level = IOACPIPlatformDevice::level; level = -1;
        auto *l = new AnathemaBacklight; auto *d = new IODisplay; d->setProperty(kIODisplayParametersKey, new OSDictionary); panel->retain(); l->init(); l->startPanel(panel, panel); l->setDisplay(d); l->doUpdate();
        auto is = [&](const char *what, int want) { if (level != want) { printf("  FAILED: brightness, %s: the panel is at %d, not %d\n", what, level, want); bad++; } };
        auto slider = [&](int v) { level = -1; l->doIntegerSet(nullptr, l->askKey, v); is("only asked", -1); l->doUpdate(); if (offered.count("linear-brightness-probe")) l->doIntegerSet(nullptr, l->linearKey, offered["linear-brightness-probe"]); };
        int low = list[2] ? list[2] : 5, full = list.back();
        slider(1024); is("slider at the top", full); slider(512); is("slider in the middle", list[2] ? 128 : 50); slider(0); is("lowest step, still lit", low);
        l->doIntegerSet(nullptr, l->powerKey, 0); is("display off", list[2]); l->doIntegerSet(nullptr, l->powerKey, 2); is("on again", low);
        slider(1024); level = -1; UInt32 down = 0x87; AnathemaBacklight::notified(l, nullptr, kIOACPIMessageDeviceNotification, nullptr, &down, 0); is("a key, macOS sets the light", -1);
        l->macSets = false; for (int i = 0; i < 20; i++) AnathemaBacklight::notified(l, nullptr, kIOACPIMessageDeviceNotification, nullptr, &down, 0); is("20 times the key, nobody else sets it", low);
    }
    // the level of the last session, handed over by the helper: only before anybody chose one, and never a dark login window
    panel->says["_BCL"] = []() -> OSObject * { auto *a = new OSArray; for (int v = 0; v < 103; v++) { auto *n = new OSNumber; n->v = v < 2 ? 100 : v - 2; a->a.push_back(n); } return a; };
    panel->says["_BQC"] = number(80);
    auto kept = [&](uint32_t give, bool chosen, IOReturn say, int want, unsigned shown) {
        auto *l = new AnathemaBacklight; auto *d = new IODisplay; d->setProperty(kIODisplayParametersKey, new OSDictionary); panel->retain(); l->init(); told = 0;
        l->startPanel(panel, panel); l->setDisplay(d); if (told != 1) { puts("  FAILED: kept level: a new display is not told of"); bad++; } told = 0; l->doUpdate(); auto &level = IOACPIPlatformDevice::level;
        if (l->value != 819 || told) { printf("  FAILED: kept level: starts at %u, told %d\n", l->value, told); bad++; }
        if (chosen) l->doIntegerSet(nullptr, l->linearKey, 512);
        level = -1; auto *n = new OSNumber; n->v = give; given = n; IOReturn got = l->setProperties(new OSDictionary); given = nullptr;
        if (got != say || level != want || offered["linear-brightness"] != (int)shown || (want >= 0 && !told)) { printf("  FAILED: kept level %u: %x, panel %d, shown %d, told %d\n", give, got, level, offered["linear-brightness"], told); bad++; }
    };
    kept(410, false, 0, 40, 410); kept(1024, false, 0, 100, 1024); kept(0, false, 0, 20, 204); kept(30, false, 0, 20, 204);
    kept(1025, false, kIOReturnBadArgument, -1, 819); kept(0xffffffff, false, kIOReturnBadArgument, -1, 819); kept(410, true, kIOReturnBusy, -1, 512);
    puts(bad ? "start: FAILED" : "start: ok");
    return bad != 0;
}
