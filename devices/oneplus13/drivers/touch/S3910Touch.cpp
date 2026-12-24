// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus 13 (PJZ110/dodge) Synaptics S3910 HBP touch over QUP1 SE4 GENI SPI,
// publishing the native macOS 27 Touch Screen HID service.
// Uses shared kernel RPMh, shared Sm8750Spmi lock, shared GCC vote lock,
// shared Sm8750Smmu stream planner, and TLMM GPIO162 summary IRQ (Sm8750TlmmIrq).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IONotifier.h>
#include <IOKit/IOService.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/sysctl.h>

#include "S3910Board.h"
#include "PeripheralIO.h"
#include "GeniSpi.h"
#include "DodgeTouchClock.h"
#include "DodgeGeniFirmware.h"
#include "DodgeGeniTransfer.h"
#include "S3910.h"
#include "TouchBoard.h"
#include "TouchScreenHid.h"
#include "TouchNative.h"
#include "TouchDisplaySync.h"
#include <CmdDb.h>
#include <Sm8750DisplayFollow.h>
#include <Sm8750SmmuLock.h>
#include <Sm8750SmmuStream.h>
#include <Sm8750Spmi.h>
#include <Sm8750SpmiObserver.h>
#include <Sm8750TlmmIrq.h>

extern "C" {
struct sm8750_rpmh_cmd {
    uint32_t addr, data, wait;
};
extern task_t kernel_task;
extern volatile uint32_t sm8750_gcc_vote_owner;
int sm8750_rpmh_write_batch(uint32_t state, const struct sm8750_rpmh_cmd *cmds, uint32_t count);
void sm8750_cpu_input_boost(void);
void sm8750_gpu_input_boost(void);
extern const uint8_t oneplus13_geni_spi_firmware[];
extern const uint32_t oneplus13_geni_spi_firmware_size;
}

namespace {

constexpr uint32_t kGccLockTag = 0x4f505443u;   // 'OPTC'
constexpr uint32_t kSmmuLockTag = 0x4f503133u;  // 'OP13'
constexpr uint64_t kSpmiChnls = 0x0c500000;
constexpr uint32_t kSpmiChnlStride = 0x1000;
constexpr uint32_t kSpmiChnlBytes = 0x20;
constexpr unsigned kMaxBurstFrames = 16;
constexpr unsigned kMaxRecoveries = 5;

uint64_t nowMs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

void dmaCache(void *bytes, size_t size, unsigned operation) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uintptr_t line = 4ULL << ((ctr >> 16) & 15), end = (uintptr_t)bytes + size;
    for (uintptr_t at = (uintptr_t)bytes & ~(line - 1); at < end; at += line) {
        if (operation == 0) __asm__ volatile("dc cvac, %0" ::"r"(at) : "memory");
        else if (operation == 1) __asm__ volatile("dc civac, %0" ::"r"(at) : "memory");
        else __asm__ volatile("dc ivac, %0" ::"r"(at) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
void dmaClean(void *, void *p, size_t n) { dmaCache(p, n, 0); }
void dmaCleanInval(void *, void *p, size_t n) { dmaCache(p, n, 1); }
void dmaInval(void *, void *p, size_t n) { dmaCache(p, n, 2); }

class Window {
public:
    IOMemoryMap *map = nullptr;
    volatile uint32_t *regs = nullptr;

    bool open(uint64_t base, size_t size, IOOptionBits flags = 0) {
        close();
        auto *mem = IODeviceMemory::withRange(static_cast<IOPhysicalAddress>(base), size);
        map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache | flags) : nullptr;
        OSSafeReleaseNULL(mem);
        if (!map) return false;
        regs = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
        return regs != nullptr;
    }
    void close() {
        regs = nullptr;
        OSSafeReleaseNULL(map);
    }
    uint32_t read(uint32_t offset) const {
        return regs ? regs[offset / 4] : 0;
    }
    void write(uint32_t offset, uint32_t value) const {
        if (!regs) return;
        regs[offset / 4] = value;
        __builtin_arm_dsb(0xf);
    }
    static uint32_t rd(void *ctx, uint32_t offset) { return static_cast<Window *>(ctx)->read(offset); }
    static void wr(void *ctx, uint32_t offset, uint32_t value) { static_cast<Window *>(ctx)->write(offset, value); }
    static void delay(void *, unsigned us) { IODelay(us); }
    peripheral_io io() const { return {const_cast<Window *>(this), rd, wr, delay}; }
};

struct GccVoteGuard {
    bool held = false;
    explicit GccVoteGuard(uint32_t tag) {
        const uint64_t end = nowMs() + 50;
        for (;;) {
            uint32_t expected = 0;
            if (__atomic_compare_exchange_n(&sm8750_gcc_vote_owner, &expected, tag, false,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                held = true;
                return;
            }
            if (nowMs() >= end) return;
            IODelay(10);
        }
    }
    ~GccVoteGuard() {
        if (held) __atomic_store_n(&sm8750_gcc_vote_owner, 0u, __ATOMIC_RELEASE);
    }
};

bool enableVddViaRpmh() {
    Window cmdDb;
    if (!cmdDb.open(s3910board::cmdDb, s3910board::cmdDbSize, kIOMapReadOnly)) {
        IOLog("OnePlus13Touch: cmd-db map failed\n");
        return false;
    }
    auto *copy = static_cast<uint8_t *>(IOMallocData(s3910board::cmdDbSize));
    if (!copy) {
        cmdDb.close();
        return false;
    }
    for (uint32_t i = 0; i < s3910board::cmdDbSize; i += 4) {
        const uint32_t w = cmdDb.read(i);
        memcpy(copy + i, &w, 4);
    }
    cmdDb.close();
    uint32_t addr = 0;
    const int findRc = sm8750_rpmh::cmdDbFind(copy, s3910board::cmdDbSize, s3910board::vddName, &addr);
    IOFreeData(copy, s3910board::cmdDbSize);
    if (findRc || addr != s3910board::vddVrm) {
        IOLog("OnePlus13Touch: VDD lookup %s failed rc=%d addr=%#x\n", s3910board::vddName, findRc, addr);
        return false;
    }
    // Voltage (mV), high-power mode (NPM=7), enable (1) through the kernel's serialized RPMh batch path.
    const sm8750_rpmh_cmd cmds[3] = {
        {addr, s3910board::vddMillivolts, 1u},
        {addr + 8u, 7u, 1u},
        {addr + 4u, 1u, 1u},
    };
    const int kr = sm8750_rpmh_write_batch(0u, cmds, 3u);
    if (kr != 0) {
        IOLog("OnePlus13Touch: VDD %s (%#x) RPMh write failed kr=%d\n", s3910board::vddName, addr, kr);
        return false;
    }
    return true;
}

bool enableAvddViaSpmi() {
    using namespace sm8750spmi;
    Window core, cnfg, obs, chnl;
    struct Cleanup {
        Window &a, &b, &c, &d;
        ~Cleanup() { d.close(); c.close(); b.close(); a.close(); }
    } cleanup{core, cnfg, obs, chnl};

    if (!core.open(kSpmiCore, kSpmiCoreBytes) ||
        !cnfg.open(kSpmiCnfg, kSpmiCnfgBytes) ||
        !obs.open(kSpmiObsv, kSpmiObsvBytes)) {
        IOLog("OnePlus13Touch: SPMI arbiter windows did not map\n");
        return false;
    }
    struct SpmiCtx { Window *core, *cnfg, *obs; } ctx{&core, &cnfg, &obs};
    auto rd = [](void *c, sm8750spmi::Window w, uint32_t off) -> uint32_t {
        auto *s = static_cast<SpmiCtx *>(c);
        return (w == sm8750spmi::Window::core ? s->core : w == sm8750spmi::Window::cnfg ? s->cnfg : s->obs)->read(off);
    };
    auto wr = [](void *c, sm8750spmi::Window w, uint32_t off, uint32_t val) {
        auto *s = static_cast<SpmiCtx *>(c);
        (w == sm8750spmi::Window::core ? s->core : w == sm8750spmi::Window::cnfg ? s->cnfg : s->obs)->write(off, val);
    };
    const Io io = {&ctx, rd, wr, [](void *, unsigned us) { IODelay(us); }};
    const Arbiter arb = spmiArbiter(io);
    if (!arb.v7) {
        IOLog("OnePlus13Touch: SPMI arbiter v7 not found\n");
        return false;
    }
    const Apid id = spmiFindApid(io, arb, s3910board::avddPpid);
    if (id.apid < 0 || id.owner != s3910board::spmiEe) {
        IOLog("OnePlus13Touch: AVDD PPID %#x APID %d owner %u not ours\n",
              s3910board::avddPpid, id.apid, id.owner);
        return false;
    }
    static constexpr uint8_t kOffsets[8] = {0x04, 0x05, 0x40, 0x44, 0x41, 0x45, 0x46, 0x43};
    uint8_t regs[8] = {};
    for (unsigned i = 0; i < 8; ++i) {
        if (spmiReadStable(io, id.apid, kOffsets[i], &regs[i], 1) != ReadResult::ok) {
            IOLog("OnePlus13Touch: AVDD reg %#x read failed\n", kOffsets[i]);
            return false;
        }
    }
    const uint8_t type = regs[0], subtype = regs[1], mode = regs[2], source = regs[3];
    const uint8_t vin = regs[4], output = regs[5], enable = regs[6], digIn = regs[7];
    if (type != 0x10 || subtype < 0x10 || subtype > 0x13) {
        IOLog("OnePlus13Touch: AVDD unexpected PGPIO type=%#x subtype=%#x\n", type, subtype);
        return false;
    }
    static constexpr unsigned kSources[4] = {1, 2, 2, 3};
    if ((vin & 7u) >= kSources[subtype - 0x10] || (source & 0x0fu) || (output & 0x30u) ||
        !(output & 3u) || (digIn & 0x80u) || (mode & 3u) == 3u) {
        IOLog("OnePlus13Touch: AVDD PGPIO electrical validation failed\n");
        return false;
    }
    const uint8_t wantMode = uint8_t((mode & ~3u) | ((mode & 3u) == 0 ? 2u : (mode & 3u)));
    const uint8_t wantSource = uint8_t((source & ~0x80u) | (s3910board::avddOn << 7));
    const uint8_t wantEnable = uint8_t(enable | 0x80u);
    if (mode == wantMode && source == wantSource && enable == wantEnable) return true;

    if (!chnl.open(kSpmiChnls + uint64_t(kSpmiChnlStride) * uint32_t(id.apid), kSpmiChnlBytes)) {
        IOLog("OnePlus13Touch: AVDD owner channel map failed\n");
        return false;
    }
    const uint8_t writeRegs[3] = {0x44, 0x40, 0x46};
    const uint8_t before[3] = {source, mode, enable};
    const uint8_t after[3] = {wantSource, wantMode, wantEnable};
    for (unsigned i = 0; i < 3; ++i) {
        if (before[i] != after[i]) {
            uint8_t val = after[i];
            uint32_t st = 0;
            const Result r = sm8750spmi::write(
                [&](uint32_t off) { return chnl.read(off); },
                [&](uint32_t off, uint32_t v) { chnl.write(off, v); },
                [](unsigned us) { IODelay(us); }, writeRegs[i], &val, 1, &st);
            if (r != Result::ok) {
                IOLog("OnePlus13Touch: AVDD write reg %#x failed st=%#x\n", writeRegs[i], st);
                return false;
            }
        }
        uint8_t actual = 0;
        if (spmiReadStable(io, id.apid, writeRegs[i], &actual, 1) != ReadResult::ok || actual != after[i]) {
            IOLog("OnePlus13Touch: AVDD verify reg %#x mismatch (%#x != %#x)\n", writeRegs[i], actual, after[i]);
            return false;
        }
    }
    return true;
}

}  // namespace

using namespace erhaitouch;

class ErhaiTouchScreenHID : public IOHIDDevice {
    OSDeclareDefaultStructors(ErhaiTouchScreenHID)
public:
    IOReturn newReportDescriptor(IOMemoryDescriptor **d) const override {
        *d = IOBufferMemoryDescriptor::withBytes(erhaitouch::kScreenDescriptor.bytes,
                     erhaitouch::kScreenDescriptor.length, kIODirectionNone);
        return *d ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newManufacturerString() const override { return OSString::withCString("OnePlus"); }
    OSString *newProductString() const override { return OSString::withCString("S3910 Touch Screen"); }
    OSString *newSerialNumberString() const override { return OSString::withCString("OnePlus13TouchScreen"); }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(erhaitouch::kScreenVendorId, 32); }
    OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(erhaitouch::kScreenProductId, 32); }
    OSNumber *newLocationIDNumber() const override { return OSNumber::withNumber(erhaitouch::kScreenLocationId, 32); }
    OSNumber *newPrimaryUsagePageNumber() const override { return OSNumber::withNumber(erhaitouch::kPageDigitizer, 32); }
    OSNumber *newPrimaryUsageNumber() const override { return OSNumber::withNumber(erhaitouch::kUsageTouchScreen, 32); }
};
OSDefineMetaClassAndStructors(ErhaiTouchScreenHID, IOHIDDevice)

class ErhaiTouchHID : public IOService {
    OSDeclareDefaultStructors(ErhaiTouchHID)
public:
    Window se, wrapper, pins[6];
    IOBufferMemoryDescriptor *dmaMemory = nullptr;
    bool dmaExposed = false;
    geni_spi spi{};
    s3910 controller{};
    int touchError = 0;
    unsigned pinsConfigured = 0;
    unsigned recoveries = 0;
    uint32_t savedPins[6]{}, savedReset = 0, savedAttnIntr = 0;

    sm8750tlmm::Pin irqPin{};
    volatile uint32_t fallbackWake = 0;
    volatile uint32_t *wakeWord = &fallbackWake;

    IOLock *screenLock = nullptr;
    IOBufferMemoryDescriptor *screenReportBuf = nullptr;
    ErhaiTouchScreenHID *screen = nullptr;
    IOService *eventService = nullptr;
    IONotifier *eventPublished = nullptr;
    IONotifier *sleepNotifier = nullptr;
    sm8750display::Follow displayFollow{};
    erhaitouch::DisplayUuidLatch nativeUuidLatch{};
    NativeRouter nativeRouter{};
    volatile uint32_t displayDark = 0, systemAsleep = 0, userMuted = 0;
    bool muteSysctlRegistered = false;
    volatile uint32_t stopping = 0, running = 0;
    volatile uint32_t nativeSent = 0, nativeErrors = 0, nativeDropped = 0;
    const char *volatile nativeDriver = "none";
    volatile int32_t nativeDispInt = -1, nativeBuiltIn = -1, nativeCollection = -1, nativeUuidOnService = -1;
    volatile uint32_t nativePage = 0, nativeUsage = 0;
    bool contactsDown = false;

    bool shouldSleep() const {
        return __atomic_load_n(&displayDark, __ATOMIC_ACQUIRE) != 0 ||
               __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) != 0 ||
               __atomic_load_n(&userMuted, __ATOMIC_ACQUIRE) != 0;
    }

    void kickWorker() {
        volatile uint32_t *w = __atomic_load_n(&wakeWord, __ATOMIC_ACQUIRE);
        if (w) sm8750irq::kick(w);
    }

    int transfer(const uint8_t *tx, uint8_t *rx, size_t size) {
        if (touchError) return touchError;
        int rc = dodge_geni_transfer(&spi, tx, rx, size, &touchError);
        if (rc) {
            controller.ready = 0;
            IOLog("OnePlus13Touch: GENI transfer failed rc=%d terminal=%d len=%zu snap=%d irq=%#x "
                  "status=%#x txfs=%#x rxfs=%#x dtx=%#x drx=%#x txin=%#x rxin=%#x\n",
                  rc, touchError, size, spi.snap_valid, spi.snap_irq, spi.snap_status,
                  spi.snap_txfs, spi.snap_rxfs, spi.snap_dma_tx, spi.snap_dma_rx,
                  spi.snap_dma_txin, spi.snap_dma_rxin);
        }
        return rc;
    }
    static int readTouch(void *ctx, uint8_t *data, size_t size) {
        uint8_t dummy[S3910_PAYLOAD_MAX + 7];
        if (!data || !size) return -22;
        if (size > sizeof dummy) return -90;
        memset(dummy, 0xff, size);
        return static_cast<ErhaiTouchHID *>(ctx)->transfer(dummy, data, size);
    }
    static int writeTouch(void *ctx, const uint8_t *data, size_t size) {
        return static_cast<ErhaiTouchHID *>(ctx)->transfer(data, nullptr, size);
    }
    static void sleepTouch(void *, unsigned ms) { IOSleep(ms); }

    bool setupDma() {
        const size_t bytes = s3910board::dmaPageBytes;
        static_assert(S3910_PAYLOAD_MAX + 7 <= bytes, "touch transfer fits DMA page");
        dmaMemory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) |
            static_cast<IOOptionBits>(kIOMemoryMapperNone), 2 * bytes, bytes);
        if (!dmaMemory) { IOLog("OnePlus13Touch: DMA allocation failed\n"); return false; }
        IOByteCount contiguous = 0;
        uint64_t physical = dmaMemory->getPhysicalSegment(0, &contiguous, kIOMemoryMapperNone);
        auto *virt = static_cast<uint8_t *>(dmaMemory->getBytesNoCopy());
        if (!virt || !physical || (physical & (bytes - 1)) || contiguous < 2 * bytes) {
            IOLog("OnePlus13Touch: DMA extent invalid phys=%#llx contiguous=%llu\n",
                  (unsigned long long)physical, (unsigned long long)contiguous);
            return false;
        }
        memset(virt, 0, 2 * bytes);
        dmaCache(virt, 2 * bytes, 1);

        Window smmu;
        if (!smmu.open(s3910board::smmu, s3910board::smmuSize)) {
            IOLog("OnePlus13Touch: SMMU map failed\n");
            return false;
        }
        const auto stream = static_cast<uint16_t>(s3910board::smmuSid);
        auto read = [&smmu](unsigned at) { return smmu.read(at); };
        auto write = [&smmu](unsigned at, uint32_t value) { smmu.write(at, value); };
        Sm8750AppsSmmuGuard guard(kSmmuLockTag);
        if (!guard.held) {
            smmu.close();
            IOLog("OnePlus13Touch: apps SMMU lock timeout\n");
            return false;
        }
        auto plan = sm8750smmu::planSmmuStream(stream, s3910board::smmuSize, read);
        if (plan.error) {
            smmu.close();
            IOLog("OnePlus13Touch: SMMU plan sid=%#x failed: %s\n", stream, plan.error);
            return false;
        }
        if (!plan.keep) {
            unsigned polls = 0;
            auto expired = [&]() { IODelay(10); return ++polls >= 10000; };
            const char *error = sm8750smmu::applySmmuStream(plan, stream, read, write, expired);
            if (error) {
                smmu.close();
                IOLog("OnePlus13Touch: SMMU apply sid=%#x failed: %s\n", stream, error);
                return false;
            }
        }
        smmu.close();
        spi.use_dma = 1;
        spi.dma = {nullptr, dmaClean, dmaCleanInval, dmaInval, virt, virt + bytes, physical, physical + bytes, bytes};
        dmaExposed = true;
        return true;
    }

    bool setupPower() {
        if (!enableVddViaRpmh()) return false;
        if (!enableAvddViaSpmi()) return false;
        IOSleep(s3910board::powerDelayMs);
        return true;
    }

    void pulseReset() {
        if (!pins[4].regs) return;
        pins[4].write(4, 0);
        IOSleep(s3910board::resetMs);
        pins[4].write(4, 2);
        IOSleep(s3910board::startupMs);
    }

    bool configurePins() {
        for (unsigned i = 0; i < 6; ++i) {
            const unsigned n = s3910board::pins[i];
            if (!pins[i].open(s3910board::tlmm + 0x1000ULL * n, 0x1000)) {
                IOLog("OnePlus13Touch: TLMM GPIO%u map failed\n", n);
                return false;
            }
            savedPins[i] = pins[i].read(0);
            uint32_t cfg = (savedPins[i] & ~0x3ffu) | (s3910board::drives[i] << 6) | (i < 4 ? 4u : 0u);
            if (i == 4) {
                savedReset = pins[i].read(4) & 2u;
                pins[i].write(4, 2);
                cfg |= 1u << 9;
            } else if (i == 5) {
                // ATTN is active-low open-drain; keep pull-up matching live DTS bias-pull-up.
                savedAttnIntr = pins[i].read(8);
                cfg |= 3u;
            }
            pins[i].write(0, cfg);
            ++pinsConfigured;
        }
        pulseReset();
        return true;
    }

    void restorePins() {
        if (pinsConfigured >= 6 && pins[5].regs) pins[5].write(8, savedAttnIntr);
        if (pinsConfigured >= 5 && pins[4].regs) pins[4].write(4, savedReset);
        for (unsigned i = 0; i < pinsConfigured; ++i)
            if (pins[i].regs) pins[i].write(0, savedPins[i]);
        pinsConfigured = 0;
    }

    int quiesceGeni() {
        const uint32_t status = spi.se.rd(spi.se.ctx, SE_GENI_STATUS);
        if (status & (GENI_STATUS_M_ACTIVE | (1u << 12))) return -16;
        if ((spi.se.rd(spi.se.ctx, SE_GENI_TX_FIFO_STATUS) & 0x0fffffffu) ||
            (spi.se.rd(spi.se.ctx, SE_GENI_RX_FIFO_STATUS) & GENI_RX_WC_MASK)) return -16;
        spi.se.wr(spi.se.ctx, SE_IRQ_EN, 0);
        spi.se.wr(spi.se.ctx, SE_GSI_EVENT_EN, 0);
        spi.se.wr(spi.se.ctx, SE_GENI_DMA_MODE_EN, 0);
        const uint32_t ownerRegs[] = {SE_DMA_TX_PTR_L, SE_DMA_TX_PTR_H, SE_DMA_TX_ATTR, SE_DMA_TX_LEN,
                                      SE_DMA_RX_PTR_L, SE_DMA_RX_PTR_H, SE_DMA_RX_ATTR, SE_DMA_RX_LEN};
        for (uint32_t reg : ownerRegs) spi.se.wr(spi.se.ctx, reg, 0);
        const uint32_t clearRegs[] = {SE_GENI_M_IRQ_CLEAR, SE_GENI_S_IRQ_CLEAR,
                                      SE_DMA_TX_IRQ_CLR, SE_DMA_RX_IRQ_CLR};
        for (uint32_t reg : clearRegs) spi.se.wr(spi.se.ctx, reg, 0xffffffffu);
        for (uint32_t reg : clearRegs) spi.se.wr(spi.se.ctx, reg, 0xffffffffu);
        return 0;
    }

    bool bringUp() {
        Window gcc;
        if (!gcc.open(s3910board::gcc, 0x60000) ||
            !se.open(s3910board::se, 0x4000) ||
            !wrapper.open(s3910board::wrapper, 0x1000)) {
            gcc.close();
            IOLog("OnePlus13Touch: GCC/SE/wrapper map failed\n");
            return false;
        }
        auto gccIo = gcc.io(), seIo = se.io();
        DodgeTouchClockResult clock{};
        int rc = 0;
        {
            GccVoteGuard voteLock(kGccLockTag);
            if (!voteLock.held)
                IOLog("OnePlus13Touch: GCC vote lock timeout (owner %#x), proceeding\n",
                      __atomic_load_n(&sm8750_gcc_vote_owner, __ATOMIC_ACQUIRE));
            rc = dodge_touch_clock_prepare(&gccIo, &seIo, &clock);
        }
        gcc.close();
        if (rc) {
            IOLog("OnePlus13Touch: SE clock failed rc=%d phase=%u vote=%#x cmd=%#x cfg=%#x dfs=%#x\n",
                  rc, clock.phase, clock.voteBefore, clock.commandBefore, clock.configurationBefore, clock.dfsBefore);
            return false;
        }
        spi.se = {&se, Window::rd, Window::wr, Window::delay};
        spi.wrapper = {&wrapper, Window::rd, Window::wr, Window::delay};
        rc = quiesceGeni();
        if (rc) { IOLog("OnePlus13Touch: GENI quiesce rc=%d\n", rc); return false; }
        DodgeGeniResult fw{};
        rc = dodge_geni_prepare(&spi, oneplus13_geni_spi_firmware,
                                oneplus13_geni_spi_firmware_size, &fw);
        if (rc) {
            IOLog("OnePlus13Touch: GENI firmware failed rc=%d phase=%u before=%#x after=%#x\n",
                  rc, fw.phase, fw.firmwareBefore, fw.firmwareAfter);
            return false;
        }
        spi.poll_only = 1;
        spi.poll_limit = 20000;
        if (spi.info.fifo_disabled) {
            if (!setupDma()) return false;
            spi.poll_only = 2;
        }
        rc = geni_spi_init(&spi);
        if (rc) { IOLog("OnePlus13Touch: GENI init rc=%d\n", rc); return false; }
        rc = geni_spi_setup(&spi, 0, 0);
        if (rc) { IOLog("OnePlus13Touch: GENI setup rc=%d\n", rc); return false; }
        rc = geni_spi_set_clock(&spi, s3910board::spiHz, clock.hz, clock.select);
        if (rc) { IOLog("OnePlus13Touch: GENI clock rc=%d\n", rc); return false; }
        auto serialIo = se.io();
        uint32_t timing = 0;
        rc = sm8750_spi_timing(&serialIo, s3910board::csDelay, s3910board::wordDelay, &timing);
        if (rc) { IOLog("OnePlus13Touch: SPI timing rc=%d\n", rc); return false; }
        if (!setupPower()) return false;
        if (!configurePins()) return false;

        controller = {};
        controller.bus = {this, readTouch, writeTouch, sleepTouch};
        rc = s3910_start(&controller);
        if (rc) {
            IOLog("OnePlus13Touch: S3910 start failed rc=%d stage=%s detail=%#x\n",
                  rc, controller.stage ? controller.stage : "?", controller.detail);
            return false;
        }
        char why[160] = {};
        const bool irqOk = irqPin.open("ErhaiTouch", s3910board::attentionGpio,
                                       reinterpret_cast<uintptr_t>(pins[5].regs),
                                       sm8750tlmm::Trigger::falling, why, sizeof why, false);
        if (irqOk) __atomic_store_n(&wakeWord, &irqPin.s->gen[irqPin.slot], __ATOMIC_RELEASE);

        setProperty("TouchReady", true);
        setProperty("TouchVersion", uint64_t(controller.version), 32);
        setProperty("TouchMaxX", uint64_t(controller.max_x), 32);
        setProperty("TouchMaxY", uint64_t(controller.max_y), 32);
        setProperty("TouchIrqLive", irqPin.live());
        IOLog("OnePlus13Touch: S3910 v%u ready (%ux%u, fw=%#x, dma=%d, irq=%s%s%s)\n",
              controller.version, controller.max_x, controller.max_y, spi.info.fw_revision, spi.use_dma,
              irqPin.live() ? "GPIO162" : "poll", irqOk ? "" : ": ", irqOk ? "" : why);
        return true;
    }

    bool recoverController() {
        if (recoveries >= kMaxRecoveries) return false;
        ++recoveries;
        if (irqPin.live()) irqPin.mask();
        cancelAllTouches();
        touchError = 0;
        if (quiesceGeni() != 0) return false;
        if (geni_spi_init(&spi) != 0 || geni_spi_setup(&spi, 0, 0) != 0) return false;
        pulseReset();
        controller = {};
        controller.bus = {this, readTouch, writeTouch, sleepTouch};
        const int rc = s3910_start(&controller);
        setProperty("TouchRecoveries", uint64_t(recoveries), 32);
        setProperty("TouchError", uint64_t(rc), 32);
        if (rc == 0) {
            IOLog("OnePlus13Touch: recovered S3910 (attempt %u)\n", recoveries);
            return true;
        }
        IOLog("OnePlus13Touch: recovery attempt %u failed rc=%d\n", recoveries, rc);
        return false;
    }

    void publishNativeProps() {
        char uuid[40]{};
        bool published = false;
        if (screenLock) {
            IOLockLock(screenLock);
            strlcpy(uuid, nativeUuidLatch.uuid, sizeof(uuid));
            published = screen != nullptr;
            IOLockUnlock(screenLock);
        }
        setProperty("ErhaiTouchNativePublished", published);
        setProperty("ErhaiTouchNativeDriver", nativeDriver);
        setProperty("ErhaiTouchNativeDisplayUUID", uuid[0] ? uuid : "none");
        setProperty("ErhaiTouchNativeUUIDOnService",
                    uint64_t(nativeUuidOnService >= 0 ? nativeUuidOnService : 0), 32);
        setProperty("ErhaiTouchNativeDisplayIntegrated", nativeDispInt == 1);
        setProperty("ErhaiTouchNativeBuiltIn", nativeBuiltIn == 1);
        setProperty("ErhaiTouchNativeCollectionDispatch", nativeCollection == 1);
        setProperty("ErhaiTouchNativeReports", uint64_t(nativeRouter.reports), 64);
        setProperty("ErhaiTouchNativeSent", uint64_t(__atomic_load_n(&nativeSent, __ATOMIC_RELAXED)), 64);
        setProperty("ErhaiTouchNativeErrors", uint64_t(__atomic_load_n(&nativeErrors, __ATOMIC_RELAXED)), 64);
        setProperty("ErhaiTouchNativeDropped", uint64_t(__atomic_load_n(&nativeDropped, __ATOMIC_RELAXED)), 64);
        setProperty("ErhaiTouchNativeDowns", uint64_t(nativeRouter.downs), 64);
        setProperty("ErhaiTouchNativeUps", uint64_t(nativeRouter.ups), 64);
        setProperty("ErhaiTouchNativeCancels", uint64_t(nativeRouter.cancels), 64);
        setProperty("ErhaiTouchNativePalms", uint64_t(nativeRouter.palms), 64);
        setProperty("ErhaiTouchNativeMaxFingers", uint64_t(nativeRouter.maxFingers), 64);
        setProperty("TouchError", uint64_t(touchError), 32);
    }

    static bool eventServicePublished(void *target, void *, IOService *service, IONotifier *);

    bool publishNative() {
        char uuid[40]{};
        nativeUuidLatch.copyUuid(screenLock, uuid, sizeof(uuid));
        auto *s = new ErhaiTouchScreenHID;
        if (!s || !s->init()) {
            OSSafeReleaseNULL(s);
            IOLog("OnePlus13Touch: native screen init failed\n");
            return false;
        }
        s->setProperty("Built-In", true);
        s->setProperty("DisplayIntegrated", true);
        s->setProperty("DigitizerCollectionDispatch", true);
        if (uuid[0]) s->setProperty("displayUUID", uuid);
        if (!s->attach(this) || !s->start(this)) {
            if (s->getProvider() == this) s->detach(this);
            OSSafeReleaseNULL(s);
            IOLog("OnePlus13Touch: native screen attach/start failed\n");
            return false;
        }
        s->registerService();
        nativeReset(nativeRouter);
        IOLockLock(screenLock);
        screen = s;
        IOLockUnlock(screenLock);
        publishNativeProps();
        IOLog("OnePlus13Touch: native touch screen published (%u-byte descriptor, displayUUID=%s)\n",
              erhaitouch::kScreenDescriptor.length, uuid[0] ? uuid : "none");
        return true;
    }

    static void displayPublished(void *context, IOService *display) {
        auto *self = static_cast<ErhaiTouchHID *>(context);
        if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return;
        self->nativeUuidLatch.record(display, self->screenLock, &self->screen);
        self->kickWorker();
    }

    void syncNativeScreen() {
        char uuid[40]{};
        if (!nativeUuidLatch.takePending(screenLock, uuid, sizeof(uuid))) return;
        ErhaiTouchScreenHID *existing = nullptr;
        IOService *ev = nullptr;
        IOLockLock(screenLock);
        existing = screen;
        if (existing) existing->retain();
        ev = eventService;
        if (ev) ev->retain();
        IOLockUnlock(screenLock);
        if (!existing) {
            OSSafeReleaseNULL(ev);
            publishNative();
            return;
        }
        const int uuidState = erhaitouch::updateScreenDisplayUuid(existing, ev, uuid);
        if (uuidState >= 0) nativeUuidOnService = uuidState;
        OSSafeReleaseNULL(ev);
        OSSafeReleaseNULL(existing);
        publishNativeProps();
        IOLog("OnePlus13Touch: native touch screen displayUUID updated (%s)\n", uuid);
    }

    void deliverNative(const NativeOut &o) {
        for (unsigned i = 0; i < o.count; ++i) {
            IOBufferMemoryDescriptor *owned = nullptr;
            IOBufferMemoryDescriptor *report = screenReportBuf;
            if (report) {
                memcpy(report->getBytesNoCopy(), o.report[i], erhaitouch::kScreenReportBytes);
            } else {
                report = owned = IOBufferMemoryDescriptor::withBytes(o.report[i], erhaitouch::kScreenReportBytes,
                                                                    kIODirectionNone);
            }
            ErhaiTouchScreenHID *target = nullptr;
            if (screenLock) {
                IOLockLock(screenLock);
                target = screen;
                if (target) target->retain();
                IOLockUnlock(screenLock);
            }
            const IOReturn rc = !report ? kIOReturnNoMemory :
                                target ? target->handleReport(report) : kIOReturnOffline;
            if (target) target->release();
            OSSafeReleaseNULL(owned);
            if (rc == kIOReturnOffline) {
                __atomic_add_fetch(&nativeDropped, 1u, __ATOMIC_RELAXED);
                continue;
            }
            __atomic_add_fetch(&nativeSent, 1u, __ATOMIC_RELAXED);
            if (rc != kIOReturnSuccess && __atomic_add_fetch(&nativeErrors, 1u, __ATOMIC_RELAXED) <= 5)
                IOLog("OnePlus13Touch: native handleReport %#x\n", rc);
        }
        if (o.noteCount) publishNativeProps();
    }

    void cancelAllTouches() {
        contactsDown = false;
        if (!screen) return;
        NativeOut no;
        nativeCancel(nativeRouter, no);
        deliverNative(no);
    }

    void deliverFrame(const s3910_frame &frame) {
        static constexpr int32_t panelW = erhaitouchboard::panel_width;
        static constexpr int32_t panelH = erhaitouchboard::panel_height;
        NativeContact nc[10];
        unsigned count = 0;
        for (unsigned i = 0; i < S3910_CONTACTS; ++i) {
            if (!frame.contact[i].active) continue;
            const int32_t x = int32_t(uint32_t(frame.contact[i].x) * uint32_t(panelW - 1) / 32767u);
            const int32_t y = int32_t(uint32_t(frame.contact[i].y) * uint32_t(panelH - 1) / 32767u);
            nc[count++] = NativeContact{uint8_t(i + 1), false, x, y};
        }
        contactsDown = count != 0;
        if (count) {
            sm8750_cpu_input_boost();
            sm8750_gpu_input_boost();
        }
        NativeOut no;
        nativeUpdate(nativeRouter, nc, count, panelW, panelH, no);
        deliverNative(no);
    }

    static void displayPowerChanged(void *context, int state) {
        auto *self = static_cast<ErhaiTouchHID *>(context);
        if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return;
        __atomic_store_n(&self->displayDark, state == sm8750display::kOff ? 1u : 0u, __ATOMIC_RELEASE);
        self->kickWorker();
    }

    static IOReturn sleepWakeEntry(void *target, void *, UInt32 type, IOService *, void *, vm_size_t) {
        auto *self = static_cast<ErhaiTouchHID *>(target);
        if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return kIOReturnSuccess;
        switch (type) {
        case kIOMessageSystemWillSleep:
            __atomic_store_n(&self->systemAsleep, 1u, __ATOMIC_RELEASE);
            self->kickWorker();
            break;
        case kIOMessageSystemWillNotSleep:
        case kIOMessageSystemHasPoweredOn:
            __atomic_store_n(&self->systemAsleep, 0u, __ATOMIC_RELEASE);
            self->kickWorker();
            break;
        default:
            break;
        }
        return kIOReturnSuccess;
    }

    bool attnLow() const {
        return pins[5].regs && (pins[5].read(4) & 1u) == 0;
    }

    void waitWorker(volatile uint32_t *event, uint32_t seen, uint32_t waitMs) {
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) ||
            sm8750irq::generation(event) != seen ||
            nativeUuidLatch.hasPending() ||
            (!shouldSleep() && controller.ready && attnLow()))
            return;
        const uint32_t clampedMs = waitMs ? waitMs : 1u;
        const uint32_t leewayMs = clampedMs >= 20 ? clampedMs / 8u : 0u;
        uint64_t waitAbs = 0, leewayAbs = 0;
        nanoseconds_to_absolutetime(uint64_t(clampedMs) * 1000000ULL, &waitAbs);
        nanoseconds_to_absolutetime(uint64_t(leewayMs) * 1000000ULL, &leewayAbs);
        assert_wait_deadline_with_leeway(reinterpret_cast<event_t>(const_cast<uint32_t *>(event)), THREAD_UNINT,
                                         leewayMs ? (TIMEOUT_URGENCY_SYS_NORMAL | TIMEOUT_URGENCY_LEEWAY)
                                                  : TIMEOUT_URGENCY_SYS_NORMAL,
                                         mach_absolute_time() + waitAbs, leewayAbs);
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) ||
            sm8750irq::generation(event) != seen ||
            nativeUuidLatch.hasPending() ||
            (!shouldSleep() && controller.ready && attnLow())) {
            clear_wait(current_thread(), THREAD_AWAKENED);
            return;
        }
        thread_block(THREAD_CONTINUE_NULL);
    }

    static void workerEntry(void *context, wait_result_t) {
        auto *self = static_cast<ErhaiTouchHID *>(context);
        thread_set_thread_name(current_thread(), "OnePlus13Touch");
        if (!self->bringUp()) {
            IOLog("OnePlus13Touch: hardware bring-up failed\n");
            __atomic_store_n(&self->running, 0u, __ATOMIC_RELEASE);
            thread_terminate(current_thread());
            return;
        }
        auto backoff = sm8750irq::backoff(4, 8, 20, 500, 3000);
        bool irqMasked = true;
        uint32_t recoverDelayMs = 200;

        while (!__atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) {
            volatile uint32_t *event = __atomic_load_n(&self->wakeWord, __ATOMIC_ACQUIRE);
            const uint32_t seen = sm8750irq::generation(event);
            self->syncNativeScreen();
            if (self->shouldSleep()) {
                if (!irqMasked && self->irqPin.live()) {
                    self->irqPin.mask();
                    irqMasked = true;
                }
                if (self->contactsDown) self->cancelAllTouches();
                self->waitWorker(event, seen, 500);
                continue;
            }
            if (!self->controller.ready) {
                if (self->recoverController()) {
                    recoverDelayMs = 200;
                    irqMasked = true;
                    continue;
                }
                self->waitWorker(event, seen, recoverDelayMs);
                if (recoverDelayMs < 5000) recoverDelayMs *= 2;
                continue;
            }
            if (self->irqPin.live() && (irqMasked || self->irqPin.latched())) {
                self->irqPin.clear();
                self->irqPin.arm();
                irqMasked = false;
            }
            unsigned drained = 0;
            while (drained < kMaxBurstFrames && self->controller.ready && self->attnLow() &&
                   !__atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE) && !self->shouldSleep()) {
                s3910_frame frame{};
                const int rc = s3910_poll(&self->controller, &frame);
                if (rc == 1) {
                    backoff.activity(nowMs());
                    self->deliverFrame(frame);
                } else if (rc < 0) {
                    self->touchError = rc;
                    self->controller.ready = 0;
                    self->cancelAllTouches();
                    self->setProperty("TouchError", uint64_t(rc), 32);
                    IOLog("OnePlus13Touch: S3910 poll rc=%d stage=%s detail=%#x\n",
                          rc, self->controller.stage ? self->controller.stage : "?", self->controller.detail);
                    break;
                } else {
                    break;
                }
                ++drained;
            }
            if (self->irqPin.live() && self->controller.ready && !self->shouldSleep()) {
                // Re-arm after drain so any falling edge during SPI transfer wakes us immediately.
                self->irqPin.clear();
                self->irqPin.arm();
                if (self->attnLow()) continue;
                self->waitWorker(event, seen, 1000);
            } else {
                const uint32_t waitMs = self->controller.ready ? backoff.periodMs(nowMs()) : 200;
                self->waitWorker(event, seen, waitMs);
            }
        }
        if (self->irqPin.live()) self->irqPin.mask();
        __atomic_store_n(&self->running, 0u, __ATOMIC_RELEASE);
        thread_terminate(current_thread());
    }

    void releaseResources() {
        if (muteSysctlRegistered) {
            extern void s3910UnregisterMuteSysctl();
            s3910UnregisterMuteSysctl();
            muteSysctlRegistered = false;
        }
        __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
        if (displayFollow.found() || displayFollow.evented()) displayFollow.stop();
        if (sleepNotifier) { sleepNotifier->remove(); sleepNotifier = nullptr; }
        if (eventPublished) { eventPublished->remove(); eventPublished = nullptr; }
        kickWorker();
        if (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) IOSleep(1);
        }
        if (irqPin.ok) {
            irqPin.mask();
            __atomic_store_n(&irqPin.s->gpio1[irqPin.slot], 0u, __ATOMIC_RELEASE);
            irqPin.ok = false;
        }
        if (eventService && screenLock) {
            IOLockLock(screenLock);
            IOService *oldEvent = eventService;
            eventService = nullptr;
            IOLockUnlock(screenLock);
            OSSafeReleaseNULL(oldEvent);
        }
        if (screen) {
            cancelAllTouches();
            IOLockLock(screenLock);
            ErhaiTouchScreenHID *old = screen;
            screen = nullptr;
            IOLockUnlock(screenLock);
            if (old) { old->terminate(kIOServiceSynchronous); old->release(); }
        }
        OSSafeReleaseNULL(screenReportBuf);
        if (screenLock) { IOLockFree(screenLock); screenLock = nullptr; }
        restorePins();
        for (auto &pin : pins) pin.close();
        se.close();
        wrapper.close();
        // An exposed DMA page remains pinned until reboot, matching the qualified transport.
        if (!dmaExposed) OSSafeReleaseNULL(dmaMemory);
    }

    bool start(IOService *provider) override {
        screenLock = IOLockAlloc();
        screenReportBuf = IOBufferMemoryDescriptor::withCapacity(erhaitouch::kScreenReportBytes, kIODirectionNone);
        if (!screenLock || !screenReportBuf) {
            releaseResources();
            return false;
        }
        screenReportBuf->setLength(erhaitouch::kScreenReportBytes);
        if (!IOService::start(provider)) {
            releaseResources();
            return false;
        }
        if (OSDictionary *matching = IOService::serviceMatching("IOHIDEventService")) {
            eventPublished = IOService::addMatchingNotification(gIOFirstPublishNotification, matching,
                                                                eventServicePublished, this, nullptr);
            matching->release();
        }
        const bool watchingDisplay = displayFollow.start(&displayPowerChanged, this, &displayPublished);
        __atomic_store_n(&displayDark, displayFollow.dark() ? 1u : 0u, __ATOMIC_RELEASE);
        publishNativeProps();
        if (!watchingDisplay) IOLog("OnePlus13Touch: failed to watch NativeGopDisplay\n");
        sleepNotifier = registerSleepWakeInterest(&sleepWakeEntry, this);
        thread_t worker = nullptr;
        __atomic_store_n(&running, 1u, __ATOMIC_RELEASE);
        if (kernel_thread_start(workerEntry, this, &worker) != KERN_SUCCESS) {
            __atomic_store_n(&running, 0u, __ATOMIC_RELEASE);
            releaseResources();
            IOService::stop(provider);
            return false;
        }
        thread_deallocate(worker);
        {
            extern void s3910RegisterMuteSysctl(ErhaiTouchHID *owner);
            s3910RegisterMuteSysctl(this);
            muteSysctlRegistered = true;
        }
        registerService();
        return true;
    }

    void stop(IOService *provider) override {
        releaseResources();
        IOService::stop(provider);
    }
};
OSDefineMetaClassAndStructors(ErhaiTouchHID, IOService)

static ErhaiTouchHID *gTouchMuteOwner = nullptr;
static struct sysctl_oid gOidTouchMute{};

static int sysctlTouchMute(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
    ErhaiTouchHID *owner = __atomic_load_n(&gTouchMuteOwner, __ATOMIC_ACQUIRE);
    int value = owner ? int(__atomic_load_n(&owner->userMuted, __ATOMIC_ACQUIRE)) : 0;
    const int err = sysctl_handle_int(nullptr, &value, 0, req);
    if (err || !req->newptr || !owner) return err;
    const uint32_t next = value != 0 ? 1u : 0u;
    __atomic_store_n(&owner->userMuted, next, __ATOMIC_RELEASE);
    owner->setProperty("ErhaiTouchUserMuted", next != 0);
    owner->kickWorker();
    return 0;
}

void s3910RegisterMuteSysctl(ErhaiTouchHID *owner) {
    __atomic_store_n(&gTouchMuteOwner, owner, __ATOMIC_RELEASE);
    gOidTouchMute = {};
    gOidTouchMute.oid_parent = &sysctl__machdep_children;
    gOidTouchMute.oid_number = OID_AUTO;
    gOidTouchMute.oid_kind = int(CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED | CTLFLAG_OID2);
    gOidTouchMute.oid_name = "erhai_touch_mute";
    gOidTouchMute.oid_handler = sysctlTouchMute;
    gOidTouchMute.oid_fmt = "I";
    gOidTouchMute.oid_descr = "Mute internal touchscreen HID reports (0 normal, 1 muted)";
    gOidTouchMute.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&gOidTouchMute);
}

void s3910UnregisterMuteSysctl() {
    sysctl_unregister_oid(&gOidTouchMute);
    __atomic_store_n(&gTouchMuteOwner, nullptr, __ATOMIC_RELEASE);
}

bool ErhaiTouchHID::eventServicePublished(void *target, void *, IOService *service, IONotifier *) {
    auto *self = static_cast<ErhaiTouchHID *>(target);
    for (IOService *provider = service->getProvider(); provider; provider = provider->getProvider()) {
        if (OSDynamicCast(ErhaiTouchScreenHID, provider)) {
            auto flag = [service](const char *key) {
                const OSObject *o = service->getProperty(key);
                return o == kOSBooleanTrue ? 1 : o == kOSBooleanFalse ? 0 : -1;
            };
            self->nativeDriver = service->getMetaClass()->getClassName();
            self->nativeDispInt = flag("DisplayIntegrated");
            self->nativeBuiltIn = flag("Built-In");
            const OSDictionary *dig = OSDynamicCast(OSDictionary, service->getProperty("Digitizer"));
            const OSObject *cd = dig ? dig->getObject("collectionDispatch") : nullptr;
            self->nativeCollection = cd == kOSBooleanTrue ? 1 : cd == kOSBooleanFalse ? 0 : -1;
            const OSNumber *pg = OSDynamicCast(OSNumber, service->getProperty("PrimaryUsagePage"));
            const OSNumber *us = OSDynamicCast(OSNumber, service->getProperty("PrimaryUsage"));
            self->nativePage = pg ? pg->unsigned32BitValue() : 0;
            self->nativeUsage = us ? us->unsigned32BitValue() : 0;
            if (self->screenLock) {
                service->retain();
                IOLockLock(self->screenLock);
                IOService *prevEvent = self->eventService;
                self->eventService = service;
                IOLockUnlock(self->screenLock);
                OSSafeReleaseNULL(prevEvent);
            }
            const char *loggedUuid = "none";
            if (OSString *uuid = OSDynamicCast(OSString, provider->getProperty("displayUUID"))) {
                service->setProperty("displayUUID", uuid);
                if (OSDynamicCast(OSString, service->getProperty("displayUUID"))) {
                    self->nativeUuidOnService = 1;
                    loggedUuid = uuid->getCStringNoCopy();
                } else {
                    self->nativeUuidOnService = 0;
                }
            } else {
                self->nativeUuidOnService = 0;
            }
            self->publishNativeProps();
            IOLog("OnePlus13Touch: native event service %s: DisplayIntegrated=%d Built-In=%d "
                  "collectionDispatch=%d usage=%#x/%#x displayUUID=%s\n",
                  self->nativeDriver, self->nativeDispInt, self->nativeBuiltIn, self->nativeCollection,
                  self->nativePage, self->nativeUsage, loggedUuid);
            break;
        }
    }
    return true;
}
