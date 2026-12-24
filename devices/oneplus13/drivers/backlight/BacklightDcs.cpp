// SPDX-License-Identifier: BSD-2-Clause-Patent
// CoreBrightness service for the OnePlus 13 AA569 panel: DCS 0x51 brightness through
// Sm8750Dpu's single-link command-mode DSI0 sender. The panel's MIPI payload is the
// captured inverted-DBV big-endian wire DBV (MSB first: 0 off .. 0xffe maximum).
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <stdint.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include "ErhaiBacklightBoard.h"
#include "BacklightDcsCalibration.h"

namespace {

constexpr erhaibacklight::DcsCalibration kCalibration{kMaxLevel, kMaxNits, kNit2Level, kNit100Level};
static_assert(kMinLevel > 0 && kMinLevel <= kNit2Level && kNit100Level > kNit2Level && kMaxLevel >= kNit100Level,
              "AA569 backlight calibration anchors must be strictly positive and ordered");
static_assert(kMaxNits > 100, "AA569 backlight max nits must exceed the 100-nit calibration point");

uint32_t milliFixed(uint32_t fixed) { return (uint64_t(fixed) * 1000 + 32768) >> 16; }

uint32_t nitsToLevel(int32_t fixedNits)
{
    if (fixedNits <= 0) return 0;
    const uint32_t level = kCalibration.nitsToLevel(fixedNits);
    return level < kMinLevel ? kMinLevel : level;
}
uint32_t levelToNits(uint32_t level) { return kCalibration.levelToNits(level); }

class NativeProperties {
 public:
  explicit NativeProperties(IOService &service) : service_(service), fields_(OSDictionary::withCapacity(6)) {}
  ~NativeProperties() { OSSafeReleaseNULL(fields_); }

  bool range(const char *key, uint32_t min, uint32_t max, uint32_t value)
  {
    OSDictionary *range = OSDictionary::withCapacity(3);
    const bool ok = fields_ && range && put(range, "min", min) && put(range, "max", max)
        && put(range, "value", value) && fields_->setObject(key, range);
    OSSafeReleaseNULL(range);
    return ok;
  }
  bool number(const char *key, uint32_t value) { return put(fields_, key, value); }
  bool scalar(const char *key, uint32_t value) { return service_.setProperty(key, uint64_t(value), 32); }
  bool data(const char *key, const void *bytes, unsigned size)
  {
    OSData *data = OSData::withBytes(bytes, size);
    const bool ok = data && service_.setProperty(key, data);
    OSSafeReleaseNULL(data);
    return ok;
  }
  bool commit(const char *key) { return fields_ && service_.setProperty(key, fields_); }

 private:
  static bool put(OSDictionary *dict, const char *key, uint32_t value)
  {
    OSNumber *number = OSNumber::withNumber(uint64_t(value), 32);
    const bool ok = dict && number && dict->setObject(key, number);
    OSSafeReleaseNULL(number);
    return ok;
  }
  IOService &service_;
  OSDictionary *fields_;
};

}  // namespace

class ErhaiBacklight : public IOService {
    OSDeclareDefaultStructors(ErhaiBacklight)
    IOLock *stateLock = nullptr;
    IOLock *hwLock = nullptr;
    IOService *dpu = nullptr;
    bool ready = false, systemAwake = true, displayPower = true, userBlank = false;
    bool sysctlRegistered = false;
    bool workerStop = false, workerDone = false, workerRunning = false;
    uint32_t target = kBootLevel, applied = 0, failures = 0;
    uint64_t seq = 0, appliedSeq = 0;
    bool appliedOk = false;

    bool publish(uint32_t level, bool calibration);
    bool syncNow();
    IOReturn request(bool powerRequest, int64_t value, bool sync);
    IOService *dpuService();
    bool sendLevel(uint32_t level);
    void stopWorker();
    static void workerEntry(void *self, wait_result_t);
    void workerLoop();

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;
    using IOService::callPlatformFunction;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;
    IOReturn setUserBlank(bool blank);
    bool getUserBlank();
};
OSDefineMetaClassAndStructors(ErhaiBacklight, IOService)

bool ErhaiBacklight::publish(uint32_t level, bool calibration)
{
    if (level > kMaxLevel) level = kMaxLevel;
    const uint32_t lo = levelToNits(kMinLevel), hi = levelToNits(kMaxLevel);
    const uint32_t nits = levelToNits(level);
    NativeProperties params(*this);
    if (!params.range("brightness", kMinLevel, kMaxLevel, level) ||
        !params.range("BrightnessMilliNits", milliFixed(lo), milliFixed(hi), milliFixed(nits)) ||
        !params.commit("IODisplayParameters")) return false;
    if (!calibration) return true;
    const uint32_t table[] = {lo, levelToNits((kMinLevel + kMaxLevel) / 2), hi};
    NativeProperties props(*this);
    return props.number("lMinProduct", table[0]) && props.number("lMidProduct", table[1]) &&
        props.number("lMaxProduct", table[2]) && props.number("lMinPanel", table[0]) &&
        props.number("lMidPanel", table[1]) && props.number("lMaxPanel", table[2]) &&
        props.commit("backlight-calibration-parameters") &&
        props.data("backlight-marketing-table", table, sizeof(table)) &&
        props.data("LmaxProduct", &table[2], sizeof(table[2])) &&
        props.scalar("LminProduct", (table[0] + 32768) >> 16) &&
        props.scalar("LmidProduct", (table[1] + 32768) >> 16) &&
        setProperty("backlight-control", true);
}

IOService *ErhaiBacklight::dpuService()
{
    if (dpu) return dpu;
    OSDictionary *match = IOService::serviceMatching("Sm8750Dpu");
    IOService *s = match ? IOService::copyMatchingService(match) : nullptr;
    OSSafeReleaseNULL(match);
    if (s) dpu = s;
    return dpu;
}

bool ErhaiBacklight::sendLevel(uint32_t level)
{
    IOService *service = dpuService();
    if (!service) return false;
    const IOReturn rc = service->callPlatformFunction("Sm8750DpuBacklight", false,
        reinterpret_cast<void *>(uintptr_t(level)), nullptr, nullptr, nullptr);
    if (rc != kIOReturnSuccess) {
        if (failures < 8)
            IOLog("ErhaiBacklight: DCS 0x51 level %u refused (%#x)\n", level, rc);
        return false;
    }
    return true;
}

bool ErhaiBacklight::syncNow()
{
    IOLockLock(hwLock);
    IOLockLock(stateLock);
    if (!ready) {
        IOLockUnlock(stateLock);
        IOLockUnlock(hwLock);
        return true;
    }
    const uint32_t level = (systemAwake && displayPower && !userBlank && target) ? target : 0u;
    const uint64_t want = seq;
    IOLockUnlock(stateLock);

    const bool ok = sendLevel(level);
    IOLockLock(stateLock);
    applied = ok ? level : 0u;
    appliedSeq = want;
    appliedOk = ok;
    if (!ok) ++failures;
    const uint64_t errs = failures;
    IOLockUnlock(stateLock);

    setProperty("erhai-backlight-applied", ok);
    setProperty("erhai-backlight-request", want, 64);
    setProperty("erhai-backlight-errors", errs, 64);
    if (ok) {
        setProperty("erhai-backlight-code", uint64_t(level), 32);
        publish(level, false);
    }
    IOLockUnlock(hwLock);
    return ok;
}

void ErhaiBacklight::workerEntry(void *arg, wait_result_t)
{
    static_cast<ErhaiBacklight *>(arg)->workerLoop();
}

void ErhaiBacklight::workerLoop()
{
    uint32_t retryMs = 100;
    uint64_t lastSeq = ~0ull;
    for (;;) {
        IOLockLock(stateLock);
        while (!workerStop && ready && appliedOk && seq == appliedSeq)
            IOLockSleep(stateLock, &seq, THREAD_UNINT);
        if (workerStop) {
            workerRunning = false;
            workerDone = true;
            IOLockWakeup(stateLock, &workerDone, false);
            IOLockUnlock(stateLock);
            return;
        }
        const uint64_t curSeq = seq;
        const bool active = systemAwake && displayPower;
        IOLockUnlock(stateLock);
        if (curSeq != lastSeq) {
            retryMs = 100;
            lastSeq = curSeq;
        }
        const bool ok = syncNow();
        if (ok) {
            retryMs = 100;
        } else {
            // Back off retries while DPU is still coming up or the display is powered down.
            const uint32_t capMs = active ? 2000 : 5000;
            IOLockLock(stateLock);
            if (!workerStop && seq == curSeq) {
                uint64_t deadline = 0;
                clock_interval_to_deadline(retryMs, kMillisecondScale, &deadline);
                IOLockSleepDeadline(stateLock, &seq, deadline, THREAD_UNINT);
            }
            IOLockUnlock(stateLock);
            retryMs = retryMs * 2 < capMs ? retryMs * 2 : capMs;
        }
    }
}

IOReturn ErhaiBacklight::request(bool powerRequest, int64_t value, bool sync)
{
    IOLockLock(stateLock);
    if (!ready) {
        IOLockUnlock(stateLock);
        return kIOReturnNotReady;
    }
    bool changed = false;
    if (powerRequest) {
        const bool on = value != 0;
        if (displayPower != on) {
            displayPower = on;
            changed = true;
        }
    } else {
        const uint32_t level = nitsToLevel(int32_t(value));
        if (target != level) {
            target = level;
            changed = true;
        }
    }
    if (changed) ++seq;
    if (changed) IOLockWakeup(stateLock, &seq, true);
    const bool pending = !appliedOk || seq != appliedSeq;
    IOLockUnlock(stateLock);
    if (!sync || !pending) return kIOReturnSuccess;
    return syncNow() ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn ErhaiBacklight::setPowerState(unsigned long powerStateOrdinal, IOService *)
{
    const bool wake = powerStateOrdinal != 0;
    IOLockLock(stateLock);
    if (!ready) {
        IOLockUnlock(stateLock);
        return kIOPMAckImplied;
    }
    if (systemAwake != wake) {
        systemAwake = wake;
        ++seq;
        IOLockWakeup(stateLock, &seq, true);
    }
    IOLockUnlock(stateLock);
    // Blank synchronously on sleep; let the worker thread apply power-on without stalling start/wake.
    if (!wake) (void)syncNow();
    return kIOPMAckImplied;
}

IOReturn ErhaiBacklight::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    if (name && name->isEqualTo("ErhaiBacklightNits"))
        return request(false, int32_t(uintptr_t(p1)), false);
    if (name && name->isEqualTo("ErhaiBacklightDisplay"))
        return request(true, uintptr_t(p1) != 0, p4 != nullptr);
    return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

IOReturn ErhaiBacklight::setUserBlank(bool blank)
{
    IOLockLock(stateLock);
    if (!ready) {
        IOLockUnlock(stateLock);
        return kIOReturnNotReady;
    }
    if (userBlank != blank) {
        userBlank = blank;
        ++seq;
        IOLockWakeup(stateLock, &seq, true);
    }
    const bool pending = !appliedOk || seq != appliedSeq;
    IOLockUnlock(stateLock);
    setProperty("erhai-backlight-user-blank", blank);
    if (!pending) return kIOReturnSuccess;
    return syncNow() ? kIOReturnSuccess : kIOReturnIOError;
}

bool ErhaiBacklight::getUserBlank()
{
    if (!stateLock) return false;
    IOLockLock(stateLock);
    const bool v = userBlank;
    IOLockUnlock(stateLock);
    return v;
}

namespace {
ErhaiBacklight *gBacklightOwner = nullptr;
struct sysctl_oid gOidPanelBlank{};

int sysctlPanelBlank(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
    ErhaiBacklight *owner = __atomic_load_n(&gBacklightOwner, __ATOMIC_ACQUIRE);
    int value = owner ? (owner->getUserBlank() ? 1 : 0) : 0;
    const int err = sysctl_handle_int(nullptr, &value, 0, req);
    if (err || !req->newptr || !owner) return err;
    owner->setUserBlank(value != 0);
    return 0;
}
}  // namespace

void ErhaiBacklight::stopWorker()
{
    if (!stateLock) return;
    IOLockLock(stateLock);
    ready = false;
    workerStop = true;
    IOLockWakeup(stateLock, &seq, false);
    while (workerRunning)
        IOLockSleep(stateLock, &workerDone, THREAD_UNINT);
    IOLockUnlock(stateLock);
}

bool ErhaiBacklight::start(IOService *provider)
{
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("erhai-backlight", &enabled, sizeof(enabled)) || enabled != 2) return false;
    if (!IOService::start(provider)) return false;
    stateLock = IOLockAlloc();
    hwLock = IOLockAlloc();
    if (!stateLock || !hwLock) {
        if (stateLock) { IOLockFree(stateLock); stateLock = nullptr; }
        if (hwLock) { IOLockFree(hwLock); hwLock = nullptr; }
        IOService::stop(provider);
        return false;
    }
    target = kBootLevel;
    ready = true;
    if (!publish(target, true)) {
        stopWorker();
        IOService::stop(provider);
        return false;
    }
    IOLockLock(stateLock);
    workerStop = false;
    workerDone = false;
    workerRunning = true;
    appliedOk = false;
    IOLockUnlock(stateLock);
    thread_t worker = nullptr;
    if (kernel_thread_start(workerEntry, this, &worker) != KERN_SUCCESS) {
        IOLockLock(stateLock);
        workerRunning = false;
        IOLockUnlock(stateLock);
        stopWorker();
        IOService::stop(provider);
        return false;
    }
    thread_deallocate(worker);

    static IOPMPowerState states[2] = {
        {kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {kIOPMPowerStateVersion1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0},
    };
    PMinit();
    if (auto *plat = IOService::getPlatform()) plat->PMRegisterDevice(provider, this);
    registerPowerDriver(this, states, 2);
    changePowerStateTo(1);
    registerService();
    __atomic_store_n(&gBacklightOwner, this, __ATOMIC_RELEASE);
    gOidPanelBlank = {};
    gOidPanelBlank.oid_parent = &sysctl__machdep_children;
    gOidPanelBlank.oid_number = OID_AUTO;
    gOidPanelBlank.oid_kind = int(CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gOidPanelBlank.oid_name = "erhai_panel_blank";
    gOidPanelBlank.oid_handler = sysctlPanelBlank;
    gOidPanelBlank.oid_fmt = "I";
    gOidPanelBlank.oid_descr = "Blank internal OLED panel (0 normal, 1 DBV 0)";
    gOidPanelBlank.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gOidPanelBlank);
    sysctlRegistered = true;
    IOLog("ErhaiBacklight: OnePlus 13 DCS 0x51 ready, boot code %u, max %u nits\n",
          target, unsigned(kMaxNits));
    return true;
}

void ErhaiBacklight::stop(IOService *provider)
{
    if (sysctlRegistered) {
        sysctl_unregister_oid(&gOidPanelBlank);
        sysctlRegistered = false;
    }
    __atomic_store_n(&gBacklightOwner, nullptr, __ATOMIC_RELEASE);
    stopWorker();
    if (dpu) {
        dpu->release();
        dpu = nullptr;
    }
    if (hwLock) {
        IOLockFree(hwLock);
        hwLock = nullptr;
    }
    if (stateLock) {
        IOLockFree(stateLock);
        stateLock = nullptr;
    }
    IOService::stop(provider);
}

void ErhaiBacklight::free()
{
    stopWorker();
    if (dpu) {
        dpu->release();
        dpu = nullptr;
    }
    if (hwLock) {
        IOLockFree(hwLock);
        hwLock = nullptr;
    }
    if (stateLock) {
        IOLockFree(stateLock);
        stateLock = nullptr;
    }
    IOService::free();
}
