// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus 13 (PJZ110/dodge) Synaptics S3910 HBP touch over QUP1 SE4 GENI SPI,
// publishing the native macOS 27 Touch Screen HID service.
// Hardware transport and PMIC/clock/SEFW sequences follow the dodge/OnePlus 13
// captures and Pagani S3910 HBP implementation; HID publication follows
// ErhaiTouch/TouchScreenHid.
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
#include <kern/thread.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <sys/errno.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "S3910Board.h"
#include "PeripheralIO.h"
#include "Rpmh.h"
#include "GeniSpi.h"
#include <Sm8750SmmuLock.h>
#include <Sm8750SmmuStream.h>
#include "DodgeTouchClock.h"
#include "DodgeGeniFirmware.h"
#include "DodgeGeniTransfer.h"
#include "DodgeTouchPower.h"
#include "DodgePmicGpio.h"
#include "S3910.h"
#include "TouchBoard.h"
#include "TouchScreenHid.h"
#include "TouchNative.h"
#include "TouchDisplaySync.h"
#include "Sm8750DisplayFollow.h"

extern "C" task_t kernel_task;
extern "C" const uint8_t oneplus13_geni_spi_firmware[];
extern "C" const uint32_t oneplus13_geni_spi_firmware_size;

namespace {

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
    Window gcc, se, wrapper, smmu, rsc, cmdDb, core, cnfg, obs, channels, pins[6];
    IOBufferMemoryDescriptor *dmaMemory = nullptr;
    bool dmaExposed = false;
    geni_spi spi{};
    s3910 controller{};
    int touchError = 0;
    unsigned pinsConfigured = 0;
    uint32_t savedPins[6]{}, savedReset = 0;

    IOLock *screenLock = nullptr;
    IOBufferMemoryDescriptor *screenReportBuf = nullptr;
    ErhaiTouchScreenHID *screen = nullptr;
    IOService *eventService = nullptr;
    IONotifier *eventPublished = nullptr;
    IONotifier *sleepNotifier = nullptr;
    sm8750display::Follow displayFollow{};
    erhaitouch::DisplayUuidLatch nativeUuidLatch{};
    NativeRouter nativeRouter{};
    volatile uint32_t displayDark = 0, systemAsleep = 0;
    volatile uint32_t stopping = 0, running = 0;
    volatile uint32_t nativeSent = 0, nativeErrors = 0, nativeDropped = 0;
    const char *volatile nativeDriver = "none";
    volatile int32_t nativeDispInt = -1, nativeBuiltIn = -1, nativeCollection = -1, nativeUuidOnService = -1;
    volatile uint32_t nativePage = 0, nativeUsage = 0;
    bool contactsDown = false;

    bool shouldSleep() const {
        return __atomic_load_n(&displayDark, __ATOMIC_ACQUIRE) != 0 ||
               __atomic_load_n(&systemAsleep, __ATOMIC_ACQUIRE) != 0;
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
        if (!smmu.open(s3910board::smmu, s3910board::smmuSize)) {
            IOLog("OnePlus13Touch: SMMU map failed\n"); return false;
        }
        const auto stream = static_cast<uint16_t>(s3910board::smmuSid);
        auto read = [this](unsigned at) { return smmu.read(at); };
        auto write = [this](unsigned at, uint32_t value) { smmu.write(at, value); };
        Sm8750AppsSmmuGuard guard(0x4f503133u);
        if (!guard.held) { IOLog("OnePlus13Touch: apps SMMU lock timeout\n"); return false; }
        auto plan = sm8750smmu::planSmmuStream(stream, s3910board::smmuSize, read);
        IOLog("OnePlus13Touch: SMMU sid=%#x groups=%u banks=%u pages=%u slot=%u bank=%u "
              "smr=%#x s2cr=%#x sctlr=%#x cbar=%#x cba2r=%#x keep=%u reuse=%u error=%s\n",
              stream, plan.groups, plan.banks, plan.pages, plan.slot, plan.bank,
              plan.smr, plan.s2cr, plan.sctlr, plan.cbar, plan.cba2r,
              plan.keep ? 1u : 0u, plan.reuse ? 1u : 0u, plan.error ? plan.error : "none");
        if (plan.error) return false;
        uint32_t planOnly = 0;
        PE_parse_boot_argn("op13-touch-plan-only", &planOnly, sizeof(planOnly));
        if (planOnly) { IOLog("OnePlus13Touch: SMMU plan-only requested\n"); return false; }
        if (!plan.keep) {
            unsigned polls = 0;
            auto expired = [&]() { IODelay(10); return ++polls >= 10000; };
            const char *error = sm8750smmu::applySmmuStream(plan, stream, read, write, expired);
            IOLog("OnePlus13Touch: SMMU apply %s\n", error ? error : "ok");
            if (error) return false;
        }
        spi.use_dma = 1;
        spi.dma = {nullptr, dmaClean, dmaCleanInval, dmaInval, virt, virt + bytes, physical, physical + bytes, bytes};
        dmaExposed = true;
        return true;
    }

    bool setupPower() {
        if (!rsc.open(s3910board::rsc, s3910board::rscSize) ||
            !cmdDb.open(s3910board::cmdDb, s3910board::cmdDbSize, kIOMapReadOnly) ||
            !core.open(s3910board::spmiCore, s3910board::spmiCoreSize) ||
            !cnfg.open(s3910board::spmiCnfg, s3910board::spmiCnfgSize) ||
            !obs.open(s3910board::spmiObs, s3910board::spmiObsSize) ||
            !channels.open(s3910board::spmiChannels, s3910board::spmiChannelBytes)) {
            IOLog("OnePlus13Touch: power/SPMI maps failed\n"); return false;
        }
        auto powerIo = rsc.io(), dbIo = cmdDb.io();
        auto coreIo = core.io(), cnfgIo = cnfg.io(), obsIo = obs.io(), channelsIo = channels.io();
        return dodge_touch_power_sequence([&] {
            uint32_t address = 0;
            int rc = rpmh_vrm_address(&dbIo, s3910board::cmdDbSize, s3910board::vddName, &address);
            IOLog("OnePlus13Touch: VDD lookup %s rc=%d address=%#x\n", s3910board::vddName, rc, address);
            if (rc) return rc;
            if (address != s3910board::vddVrm) return -71;
            rpmh_result result{};
            rc = sm8750_rpmh_vrm_enable(&powerIo, address, s3910board::vddMillivolts, &result);
            IOLog("OnePlus13Touch: VDD enable rc=%d hw=%#x tcs=%u status=%#x cmd=%#x/%#x/%#x\n",
                  rc, result.hardware, result.tcs, result.status,
                  result.command[0], result.command[1], result.command[2]);
            return rc;
        }, [&] {
            DodgeGpioInitResult result{};
            int rc = dodge_avdd_initialize(&coreIo, &cnfgIo, &obsIo, &channelsIo,
                s3910board::spmiChannelBytes, s3910board::avddPpid, s3910board::spmiEe,
                s3910board::avddOn, &result);
            IOLog("OnePlus13Touch: AVDD gpio ppid=%#x apid=%d type=%#x subtype=%#x mode=%#x "
                  "source=%#x enable=%#x writes=%u rc=%d\n",
                  s3910board::avddPpid, result.before.apid, result.before.type, result.before.subtype,
                  result.before.mode, result.source, result.enable, result.writes, rc);
            return rc;
        }, [](unsigned ms) { IOSleep(ms); }, s3910board::powerDelayMs) == 0;
    }

    bool configurePins() {
        for (unsigned i = 0; i < 6; ++i) {
            const unsigned n = s3910board::pins[i];
            if (!pins[i].open(s3910board::tlmm + 0x1000ULL * n, 0x1000)) {
                IOLog("OnePlus13Touch: TLMM GPIO%u map failed\n", n); return false;
            }
            savedPins[i] = pins[i].read(0);
            uint32_t cfg = (savedPins[i] & ~0x3ffu) | (s3910board::drives[i] << 6) | (i < 4 ? 4u : 0u);
            if (i == 4) {
                savedReset = pins[i].read(4) & 2;
                pins[i].write(4, 2);
                cfg |= 1u << 9;
            }
            pins[i].write(0, cfg);
            ++pinsConfigured;
        }
        pins[4].write(4, 0);
        IOSleep(s3910board::resetMs);
        pins[4].write(4, 2);
        IOSleep(s3910board::startupMs);
        return true;
    }

    void restorePins() {
        if (pinsConfigured && pins[4].regs) pins[4].write(4, savedReset);
        for (unsigned i = 0; i < pinsConfigured; ++i)
            if (pins[i].regs) pins[i].write(0, savedPins[i]);
        pinsConfigured = 0;
    }

    int quiesceGeni() {
        // The boot chain may leave SE4 idle with SPI firmware loaded but its
        // previous DMA/GSI ownership bits set. Only clear those registers when
        // no command is active and both FIFOs are empty.
        auto dump = [&](const char *tag) {
            IOLog("OnePlus13Touch: GENI %s status=%#x fw=%#x ifd=%#x dma=%#x gsi=%#x "
                  "txp=%#x/%#x txl=%#x txi=%#x rxp=%#x/%#x rxl=%#x rxi=%#x "
                  "txfs=%#x rxfs=%#x hw0=%#x hw1=%#x qup=%#x\n",
                  tag,
                  spi.se.rd(spi.se.ctx, SE_GENI_STATUS), spi.se.rd(spi.se.ctx, GENI_FW_REVISION_RO),
                  spi.se.rd(spi.se.ctx, GENI_IF_DISABLE_RO), spi.se.rd(spi.se.ctx, SE_GENI_DMA_MODE_EN),
                  spi.se.rd(spi.se.ctx, SE_GSI_EVENT_EN),
                  spi.se.rd(spi.se.ctx, SE_DMA_TX_PTR_L), spi.se.rd(spi.se.ctx, SE_DMA_TX_PTR_H),
                  spi.se.rd(spi.se.ctx, SE_DMA_TX_LEN), spi.se.rd(spi.se.ctx, SE_DMA_TX_IRQ_STAT),
                  spi.se.rd(spi.se.ctx, SE_DMA_RX_PTR_L), spi.se.rd(spi.se.ctx, SE_DMA_RX_PTR_H),
                  spi.se.rd(spi.se.ctx, SE_DMA_RX_LEN), spi.se.rd(spi.se.ctx, SE_DMA_RX_IRQ_STAT),
                  spi.se.rd(spi.se.ctx, SE_GENI_TX_FIFO_STATUS), spi.se.rd(spi.se.ctx, SE_GENI_RX_FIFO_STATUS),
                  spi.se.rd(spi.se.ctx, SE_HW_PARAM_0), spi.se.rd(spi.se.ctx, 0xe28),
                  spi.wrapper.rd(spi.wrapper.ctx, QUPV3_HW_VER_REG));
        };
        dump("before-quiesce");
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
        dump("after-quiesce");
        return 0;
    }

    bool bringUp() {
        if (!gcc.open(s3910board::gcc, 0x60000) ||
            !se.open(s3910board::se, 0x4000) ||
            !wrapper.open(s3910board::wrapper, 0x1000)) {
            IOLog("OnePlus13Touch: GCC/SE/wrapper map failed\n"); return false;
        }
        auto gccIo = gcc.io(), seIo = se.io();
        DodgeTouchClockResult clock{};
        int rc = dodge_touch_clock_prepare(&gccIo, &seIo, &clock);
        IOLog("OnePlus13Touch: SE clock rc=%d phase=%u hz=%u sel=%u programmed=%u writes=%u "
              "vote=%#x cmd=%#x cfg=%#x dfs=%#x "
              "se_status=%#x fw=%#x if_disable=%#x dma=%#x gsi=%#x txfs=%#x rxfs=%#x\n",
              rc, clock.phase, clock.hz, clock.select, clock.programmed ? 1u : 0u, clock.writes,
              clock.voteBefore, clock.commandBefore, clock.configurationBefore, clock.dfsBefore,
              se.read(0x40), se.read(0x68), se.read(0x64), se.read(0x258), se.read(0xe18),
              se.read(0x800), se.read(0x804));
        if (rc) return false;
        spi.se = {&se, Window::rd, Window::wr, Window::delay};
        spi.wrapper = {&wrapper, Window::rd, Window::wr, Window::delay};
        rc = quiesceGeni();
        IOLog("OnePlus13Touch: GENI quiesce rc=%d\n", rc);
        if (rc) return false;
        DodgeGeniResult fw{};
        rc = dodge_geni_prepare(&spi, oneplus13_geni_spi_firmware,
                                oneplus13_geni_spi_firmware_size, &fw);
        IOLog("OnePlus13Touch: GENI firmware rc=%d phase=%u loaded=%u writes=%u before=%#x after=%#x\n",
              rc, fw.phase, fw.loaded ? 1u : 0u, fw.writes, fw.firmwareBefore, fw.firmwareAfter);
        if (rc) return false;
        IOLog("OnePlus13Touch: GENI prepare ok protocol=%u fifo_disabled=%u fw=%#x\n",
              spi.info.protocol, spi.info.fifo_disabled, spi.info.fw_revision);
        spi.poll_only = 1;
        spi.poll_limit = 20000;
        if (spi.info.fifo_disabled) {
            if (!setupDma()) return false;
            spi.poll_only = 2;
        }
        rc = geni_spi_init(&spi);
        IOLog("OnePlus13Touch: GENI init rc=%d proto=%u prog=%#x if_disable=%#x dma=%d\n",
              rc, spi.info.protocol, spi.info.fw_revision, spi.info.if_disable, spi.use_dma);
        if (rc) return false;
        rc = geni_spi_setup(&spi, 0, 0);
        if (rc) { IOLog("OnePlus13Touch: GENI setup rc=%d\n", rc); return false; }
        rc = geni_spi_set_clock(&spi, s3910board::spiHz, clock.hz, clock.select);
        IOLog("OnePlus13Touch: GENI clock rc=%d rate=%u source=%u sel=%u\n",
              rc, s3910board::spiHz, clock.hz, clock.select);
        if (rc) return false;
        auto serialIo = se.io();
        uint32_t timing = 0;
        rc = sm8750_spi_timing(&serialIo, s3910board::csDelay, s3910board::wordDelay, &timing);
        IOLog("OnePlus13Touch: SPI timing rc=%d readback=%#x\n", rc, timing);
        if (rc) return false;
        if (!setupPower()) return false;
        if (!configurePins()) return false;
        controller = {};
        controller.bus = {this, readTouch, writeTouch, sleepTouch};
        rc = s3910_start(&controller);
        IOLog("OnePlus13Touch: S3910 start rc=%d version=%u max=%ux%u config=%u maxwrite=%u maxread=%u "
              "stage=%s detail=%#x\n",
              rc, controller.version, controller.max_x, controller.max_y, controller.config_size,
              controller.max_write, controller.max_read, controller.stage ? controller.stage : "?",
              controller.detail);
        if (rc) return false;
        setProperty("TouchReady", true);
        setProperty("TouchVersion", uint64_t(controller.version), 32);
        setProperty("TouchMaxX", uint64_t(controller.max_x), 32);
        setProperty("TouchMaxY", uint64_t(controller.max_y), 32);
        return true;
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
        NativeOut no;
        nativeUpdate(nativeRouter, nc, count, panelW, panelH, no);
        deliverNative(no);
    }

    static void displayPowerChanged(void *context, int state) {
        auto *self = static_cast<ErhaiTouchHID *>(context);
        if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return;
        __atomic_store_n(&self->displayDark, state == sm8750display::kOff ? 1u : 0u, __ATOMIC_RELEASE);
    }

    static IOReturn sleepWakeEntry(void *target, void *, UInt32 type, IOService *, void *, vm_size_t) {
        auto *self = static_cast<ErhaiTouchHID *>(target);
        if (!self || __atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) return kIOReturnSuccess;
        switch (type) {
        case kIOMessageSystemWillSleep:
            __atomic_store_n(&self->systemAsleep, 1u, __ATOMIC_RELEASE);
            break;
        case kIOMessageSystemWillNotSleep:
        case kIOMessageSystemHasPoweredOn:
            __atomic_store_n(&self->systemAsleep, 0u, __ATOMIC_RELEASE);
            break;
        default:
            break;
        }
        return kIOReturnSuccess;
    }

    static void workerEntry(void *context, wait_result_t) {
        auto *self = static_cast<ErhaiTouchHID *>(context);
        while (!__atomic_load_n(&self->stopping, __ATOMIC_ACQUIRE)) {
            self->syncNativeScreen();
            if (self->shouldSleep()) {
                if (self->contactsDown) self->cancelAllTouches();
                IOSleep(8);
                continue;
            }
            if (!self->controller.ready) {
                IOSleep(16);
                continue;
            }
            const uint32_t attn = self->pins[5].regs ? (self->pins[5].read(4) & 1u) : 0u;
            if (!attn) {
                s3910_frame frame{};
                const int rc = s3910_poll(&self->controller, &frame);
                if (rc == 1) {
                    self->deliverFrame(frame);
                } else if (rc < 0) {
                    self->touchError = rc;
                    self->controller.ready = 0;
                    self->cancelAllTouches();
                    self->setProperty("TouchError", uint64_t(rc), 32);
                    IOLog("OnePlus13Touch: S3910 poll rc=%d stage=%s detail=%#x\n",
                          rc, self->controller.stage ? self->controller.stage : "?", self->controller.detail);
                }
            }
            IOSleep(8);
        }
        __atomic_store_n(&self->running, 0u, __ATOMIC_RELEASE);
        thread_terminate(current_thread());
    }

    void releaseResources() {
        __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
        if (displayFollow.found() || displayFollow.evented()) displayFollow.stop();
        if (sleepNotifier) { sleepNotifier->remove(); sleepNotifier = nullptr; }
        if (eventPublished) { eventPublished->remove(); eventPublished = nullptr; }
        if (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) IOSleep(1);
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
        se.close(); wrapper.close(); gcc.close(); smmu.close();
        rsc.close(); cmdDb.close(); core.close(); cnfg.close(); obs.close(); channels.close();
        // An exposed DMA page remains pinned until reboot, matching the qualified transport.
        if (!dmaExposed) OSSafeReleaseNULL(dmaMemory);
    }

    bool start(IOService *provider) override {
        if (!bringUp()) {
            releaseResources();
            IOLog("OnePlus13Touch: hardware bring-up failed\n");
            return false;
        }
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
        syncNativeScreen();
        if (!screen) {
            publishNativeProps();
            IOLog("OnePlus13Touch: waiting for NativeGopDisplay IOMFBUUID "
                  "(watching=%d found=%d state=%d pending=%u)\n",
                  int(watchingDisplay), int(displayFollow.found()), displayFollow.state(),
                  unsigned(nativeUuidLatch.hasPending()));
        }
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
        registerService();
        return true;
    }

    void stop(IOService *provider) override {
        releaseResources();
        IOService::stop(provider);
    }
};
OSDefineMetaClassAndStructors(ErhaiTouchHID, IOService)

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
