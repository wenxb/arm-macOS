// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus 13 (dodge) NU1669 Qi wireless receiver + PMIH0108 rx_en/insert_dis GPIO driver.
// Runs exclusively on ErhaiPower's worker thread (no cross-thread races with USB/ADSP state).
//
// Hardware facts from live OnePlus 13 DTS (i2c@98c000 / oplus,nu1669@36, qcom,pmih010x@7):
//   - NU1669 at I2C 0x36 on GPIO70 (SDA) / GPIO71 (SCL), 16-bit BE register addresses
//   - rx_con: TLMM GPIO172 (input, bias-disable; HIGH when powered by TX coil)
//   - rx_event: TLMM GPIO108 (input, bias-disable; NU1669 interrupt)
//   - rx_en: PMIH0108 (SID 7) GPIO2 (PPID 0x789, active-low: LOW = RX on, HIGH = sleep)
//   - insert_dis: PMIH0108 (SID 7) GPIO5 (PPID 0x78c, active-high: LOW = allow WLS, HIGH = force PD)
#include "WirelessHw.h"
#include "ErhaiPowerBoard.h"
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <Sm8750Spmi.h>
#include <Sm8750SpmiObserver.h>
#include <Sm8750TlmmPins.h>

namespace erhaipower {
namespace {

constexpr uint64_t kSpmiChnls = 0x0c500000ULL;
constexpr uint32_t kSpmiChnlStride = 0x1000;
constexpr size_t kSpmiChnlBytes = 0x1000;
constexpr uint32_t kAppsEe = 0;

constexpr uint64_t kNu1669PollMs = 500;
constexpr uint64_t kPublishMinMs = 1000;

struct MmioWindow {
    IOMemoryMap *map = nullptr;
    volatile uint32_t *base = nullptr;

    bool open(uint64_t pa, size_t size) {
        close();
        IODeviceMemory *mem = IODeviceMemory::withRange(pa, size);
        map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        OSSafeReleaseNULL(mem);
        if (!map) return false;
        base = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
        return base != nullptr;
    }
    void close() {
        OSSafeReleaseNULL(map);
        base = nullptr;
    }
    uint32_t read(uint32_t off) const { return base[off >> 2]; }
    void write(uint32_t off, uint32_t val) const {
        base[off >> 2] = val;
        __builtin_arm_dsb(0xf);
    }
};

struct PmicGpio {
    int32_t apid = -1;
    uint32_t owner = 0xffu;
    MmioWindow chnl;
    bool configured = false;
    bool levelHigh = false;

    bool writeByte(uint8_t reg, uint8_t val) {
        if (!chnl.base) return false;
        uint32_t st = 0;
        const sm8750spmi::Result r = sm8750spmi::write(
            [this](uint32_t off) { return chnl.read(off); },
            [this](uint32_t off, uint32_t v) { chnl.write(off, v); },
            [](unsigned us) { IODelay(us); }, reg, &val, 1, &st);
        return r == sm8750spmi::Result::ok;
    }

    bool configureOutput(bool high) {
        if (!chnl.base) return false;
        // DTS: function="normal", input-disable, bias-disable (NO_PULL=5),
        // power-source=<1>, push-pull drive-strength=<3>, output-high/low.
        const uint8_t regs[6] = {0x41, 0x42, 0x45, 0x44, 0x40, 0x46};
        const uint8_t vals[6] = {0x01, 0x05, 0x03, uint8_t(high ? 0x80u : 0x00u), 0x01, 0x80};
        for (unsigned i = 0; i < 6; ++i) {
            if (!writeByte(regs[i], vals[i])) return false;
        }
        configured = true;
        levelHigh = high;
        return true;
    }

    bool setLevel(bool high) {
        if (!configured) return configureOutput(high);
        if (levelHigh == high) return true;
        if (!writeByte(0x44, uint8_t(high ? 0x80u : 0x00u))) return false;
        levelHigh = high;
        return true;
    }

    void close() {
        chnl.close();
        apid = -1;
        owner = 0xffu;
        configured = false;
    }
};

struct State {
    WirelessTelemetry tel{};
    PmicGpio rxEn;
    PmicGpio insertDis;
    sm8750tlmm::Gpio conGpio;
    sm8750tlmm::Gpio eventGpio;
    sm8750tlmm::I2cBus bus;
    sm8750i2c::I2cTiming timing{};
    bool tlmmReady = false;
    bool busMapped = false;
    bool prevRxCon = false;
    bool prevRxEvent = false;
    bool loggedConnect = false;
    uint64_t lastChipPollMs = 0;
    uint64_t lastPublishMs = 0;
    bool dirty = true;
};

State gWls;

void configureTlmmInput(sm8750tlmm::Gpio &g) {
    g.snapshot();
    uint32_t ctl = g.ctl & ~(sm8750tlmm::kCtlFunction | sm8750tlmm::kCtlOutputEnable | 3u);
    if (ctl & sm8750tlmm::kCtlEgpioPresent) ctl |= sm8750tlmm::kCtlEgpioEnable;
    g.write(0, ctl);
}

bool initPmicPin(const sm8750spmi::Io &io, const sm8750spmi::Arbiter &arb,
                 uint16_t ppid, PmicGpio &pin, const char *label) {
    const sm8750spmi::Apid id = sm8750spmi::spmiFindApid(io, arb, ppid);
    pin.apid = id.apid;
    pin.owner = id.owner;
    if (id.apid < 0 || id.owner != kAppsEe) {
        IOLog("ErhaiPower: wireless %s PPID %#x APID %d owner %u unavailable\n",
              label, ppid, id.apid, id.owner);
        return false;
    }
    static constexpr uint8_t kMetaRegs[7] = {0x04, 0x05, 0x40, 0x41, 0x42, 0x44, 0x46};
    uint8_t meta[7] = {};
    for (unsigned i = 0; i < 7; ++i) {
        if (sm8750spmi::spmiReadStable(io, id.apid, kMetaRegs[i], &meta[i], 1) != sm8750spmi::ReadResult::ok) {
            IOLog("ErhaiPower: wireless %s PPID %#x reg %#x read failed\n", label, ppid, kMetaRegs[i]);
            return false;
        }
    }
    if (meta[0] != 0x10 || meta[1] < 0x10 || meta[1] > 0x13) {
        IOLog("ErhaiPower: wireless %s PPID %#x unexpected PGPIO type=%#x sub=%#x\n",
              label, ppid, meta[0], meta[1]);
        return false;
    }
    IOLog("ErhaiPower: wireless %s PPID %#x APID %d boot mode=%#x vin=%#x pull=%#x src=%#x en=%#x\n",
          label, ppid, id.apid, meta[2], meta[3], meta[4], meta[5], meta[6]);
    if (!pin.chnl.open(kSpmiChnls + uint64_t(kSpmiChnlStride) * uint32_t(id.apid), kSpmiChnlBytes)) {
        IOLog("ErhaiPower: wireless %s owner channel map failed\n", label);
        return false;
    }
    return true;
}

int nu1669I2cRead(void *ctx, uint16_t reg, uint8_t *buf, uint8_t len) {
    auto *bus = static_cast<sm8750tlmm::I2cBus *>(ctx);
    const uint8_t addr[2] = {uint8_t(reg >> 8), uint8_t(reg)};
    return bus->writeRead(ERHAI_WLS_I2C_ADDR, addr, sizeof addr, buf, len);
}

int nu1669I2cWrite(void *ctx, uint16_t reg, const uint8_t *buf, uint8_t len) {
    if (len > kNu1669MaxWriteLen) return -1;
    auto *bus = static_cast<sm8750tlmm::I2cBus *>(ctx);
    uint8_t tx[2 + kNu1669MaxWriteLen];
    tx[0] = uint8_t(reg >> 8);
    tx[1] = uint8_t(reg);
    for (uint8_t i = 0; i < len; ++i) tx[2 + i] = buf[i];
    return bus->write(ERHAI_WLS_I2C_ADDR, tx, 2u + len);
}

void nu1669SleepUs(void *, unsigned us) {
    if (us >= 1000) IOSleep((us + 999u) / 1000u);
    else IODelay(us);
}

void setPmicGpioState(bool wantRxEnabled) {
    // insert_dis LOW allows wireless power transfer; rx_en is active-low (LOW = enabled, HIGH = sleep).
    bool ok = true;
    if (gWls.insertDis.chnl.base) {
        if (!gWls.insertDis.setLevel(false)) ok = false;
        gWls.tel.insertDisabled = gWls.insertDis.levelHigh;
    }
    if (gWls.rxEn.chnl.base) {
        if (!gWls.rxEn.setLevel(!wantRxEnabled)) ok = false;
        gWls.tel.rxEnabled = !gWls.rxEn.levelHigh;
    }
    gWls.tel.pmicGpioOk = ok && gWls.rxEn.chnl.base && gWls.insertDis.chnl.base;
}

}  // namespace

void wirelessInit() {
#if !ERHAI_WLS_ENABLED
    gWls.tel.enabled = false;
    gWls.tel.initialized = true;
    return;
#else
    if (gWls.tel.initialized) return;
    gWls.tel.enabled = true;
    gWls.timing = sm8750tlmm::i2cTiming(sm8750i2c::kStandardModeNs);

    // 1. Discover and map PMIH0108 rx_en (PPID 0x789) and insert_dis (PPID 0x78c) owner channels.
    {
        MmioWindow core, cnfg, obs;
        struct Cleanup {
            MmioWindow &a, &b, &c;
            ~Cleanup() { c.close(); b.close(); a.close(); }
        } cleanup{core, cnfg, obs};

        if (core.open(sm8750spmi::kSpmiCore, sm8750spmi::kSpmiCoreBytes) &&
            cnfg.open(sm8750spmi::kSpmiCnfg, sm8750spmi::kSpmiCnfgBytes) &&
            obs.open(sm8750spmi::kSpmiObsv, sm8750spmi::kSpmiObsvBytes)) {
            struct Ctx { MmioWindow *core, *cnfg, *obs; } ctx{&core, &cnfg, &obs};
            auto rd = [](void *c, sm8750spmi::Window w, uint32_t off) -> uint32_t {
                auto *s = static_cast<Ctx *>(c);
                return (w == sm8750spmi::Window::core ? s->core
                      : w == sm8750spmi::Window::cnfg ? s->cnfg : s->obs)->read(off);
            };
            auto wr = [](void *c, sm8750spmi::Window w, uint32_t off, uint32_t val) {
                auto *s = static_cast<Ctx *>(c);
                (w == sm8750spmi::Window::core ? s->core
               : w == sm8750spmi::Window::cnfg ? s->cnfg : s->obs)->write(off, val);
            };
            const sm8750spmi::Io io = {&ctx, rd, wr, [](void *, unsigned us) { IODelay(us); }};
            const sm8750spmi::Arbiter arb = sm8750spmi::spmiArbiter(io);
            if (arb.v7) {
                const bool enOk = initPmicPin(io, arb, ERHAI_WLS_RX_EN_PPID, gWls.rxEn, "rx_en");
                const bool insOk = initPmicPin(io, arb, ERHAI_WLS_INSERT_DIS_PPID, gWls.insertDis, "insert_dis");
                gWls.tel.rxEnApid = gWls.rxEn.apid;
                gWls.tel.rxEnOwner = gWls.rxEn.owner;
                gWls.tel.insertDisApid = gWls.insertDis.apid;
                gWls.tel.insertDisOwner = gWls.insertDis.owner;
                if (enOk && insOk) {
                    setPmicGpioState(false); // start safe (sleep) until worker observes USB state
                }
            } else {
                IOLog("ErhaiPower: wireless SPMI arbiter v7 not found\n");
            }
        } else {
            IOLog("ErhaiPower: wireless SPMI arbiter windows did not map\n");
        }
    }

    // 2. Map TLMM rx_con (GPIO172), rx_event (GPIO108), and I2C pins (GPIO70/71).
    if (gWls.conGpio.open(ERHAI_WLS_TLMM, ERHAI_WLS_RX_CON_GPIO) &&
        gWls.eventGpio.open(ERHAI_WLS_TLMM, ERHAI_WLS_RX_EVENT_GPIO)) {
        configureTlmmInput(gWls.conGpio);
        configureTlmmInput(gWls.eventGpio);
        gWls.tlmmReady = true;
    } else {
        IOLog("ErhaiPower: wireless TLMM rx_con/rx_event map failed\n");
    }
    const unsigned pins[2] = {ERHAI_WLS_I2C_SDA, ERHAI_WLS_I2C_SCL};
    gWls.busMapped = gWls.bus.map(ERHAI_WLS_TLMM, pins);
    if (!gWls.busMapped) {
        IOLog("ErhaiPower: wireless I2C pins %u/%u map failed\n", pins[0], pins[1]);
    }
    gWls.tel.initialized = true;
    gWls.dirty = true;
    IOLog("ErhaiPower: wireless NU1669 ready (pmic=%d rxEnApid=%d insDisApid=%d tlmm=%d i2c=%d)\n",
          gWls.tel.pmicGpioOk ? 1 : 0, gWls.tel.rxEnApid, gWls.tel.insertDisApid,
          gWls.tlmmReady ? 1 : 0, gWls.busMapped ? 1 : 0);
#endif
}

bool wirelessPoll(bool wantRxEnabled, bool adspWlsOnline, uint64_t nowMs) {
#if !ERHAI_WLS_ENABLED
    (void)wantRxEnabled; (void)adspWlsOnline; (void)nowMs;
    return false;
#else
    if (!gWls.tel.initialized) wirelessInit();
    bool changed = false;

    const bool prevEn = gWls.tel.rxEnabled;
    setPmicGpioState(wantRxEnabled);
    if (gWls.tel.rxEnabled != prevEn) gWls.dirty = true;

    const bool rxCon = gWls.tlmmReady ? gWls.conGpio.high() : false;
    const bool rxEv = gWls.tlmmReady ? gWls.eventGpio.high() : false;
    gWls.tel.rxConHigh = rxCon;
    gWls.tel.rxEventHigh = rxEv;

    const bool coilActive = rxCon || adspWlsOnline;
    if (rxCon != gWls.prevRxCon) {
        gWls.prevRxCon = rxCon;
        gWls.dirty = true;
        changed = true;
        if (rxCon) ++gWls.tel.connects;
    }
    const bool eventEdge = rxEv != gWls.prevRxEvent;
    gWls.prevRxEvent = rxEv;

    if (!coilActive) {
        if (gWls.bus.taken) {
            gWls.bus.give();
            gWls.tel.busActive = false;
            gWls.dirty = true;
        }
        if (gWls.tel.chip.valid || gWls.loggedConnect) {
            gWls.tel.chip = {};
            if (gWls.loggedConnect) {
                IOLog("ErhaiPower: wireless NU1669 disconnected\n");
                gWls.loggedConnect = false;
            }
            gWls.dirty = true;
        }
        return changed;
    }

    if (!gWls.busMapped) return changed;
    if (!gWls.bus.taken) {
        gWls.bus.take(gWls.timing);
        if (gWls.bus.idle != 3) gWls.bus.io.recover();
        gWls.tel.busActive = true;
        gWls.lastChipPollMs = 0; // read immediately on attach
        gWls.dirty = true;
    }

    if (eventEdge || gWls.lastChipPollMs == 0 || nowMs >= gWls.lastChipPollMs + kNu1669PollMs) {
        gWls.lastChipPollMs = nowMs;
        const Nu1669BusOps ops = {&gWls.bus, nu1669I2cRead, nu1669I2cWrite, nu1669SleepUs};
        Nu1669Snapshot snap{};
        const int rc = readNu1669Snapshot(ops, snap);
        gWls.tel.i2cErrors = gWls.bus.errors;
        gWls.tel.i2cLast = gWls.bus.last;
        if (rc == 0 && snap.valid) {
            const bool modeChanged = !gWls.tel.chip.valid || gWls.tel.chip.rppType != snap.rppType;
            const bool ldoChanged = gWls.tel.chip.ldoOnline() != snap.ldoOnline();
            gWls.tel.chip = snap;
            if (snap.intFlag != 0 && snap.intFlag != kNu1669IrqErrAll) {
                if (clearNu1669Irq(ops, snap.intFlag) == 0) ++gWls.tel.irqsCleared;
                gWls.tel.i2cErrors = gWls.bus.errors;
                gWls.tel.i2cLast = gWls.bus.last;
                changed = true;
            }
            if (!gWls.loggedConnect || modeChanged || ldoChanged) {
                IOLog("ErhaiPower: wireless NU1669 %s: id=0x%04x fw=0x%02x mode=%s tx=%u mW vout=%u mV iout=%u mA vrect=%u mV acdrv=%s\n",
                      snap.ldoOnline() ? "LDO online" : "connected",
                      snap.chipId, snap.fwVersion, snap.modeName(), snap.txPowerMw(),
                      snap.voutMv, snap.ioutMa, snap.vrectMv, snap.vacAcdrvOk() ? "ok" : "err");
                gWls.loggedConnect = true;
                changed = true;
            }
            gWls.dirty = true;
        }
    }
    return changed;
#endif
}

void wirelessWake() {
#if ERHAI_WLS_ENABLED
    // Force full PMIC GPIO re-configuration after s2idle in case PMIC reset defaults.
    gWls.rxEn.configured = false;
    gWls.insertDis.configured = false;
    gWls.lastChipPollMs = 0;
    gWls.dirty = true;
#endif
}

void wirelessStop() {
#if ERHAI_WLS_ENABLED
    setPmicGpioState(false);
    if (gWls.bus.taken) {
        gWls.bus.give();
        gWls.tel.busActive = false;
    }
#endif
}

const WirelessTelemetry &wirelessStatus() { return gWls.tel; }

void wirelessPublish(IOService *service, uint64_t nowMs) {
    if (!service || !gWls.tel.enabled) return;
    if (!gWls.dirty && nowMs < gWls.lastPublishMs + kPublishMinMs) return;
    if (nowMs < gWls.lastPublishMs + kPublishMinMs && !gWls.tel.rxConHigh && !gWls.tel.chip.valid && gWls.lastPublishMs != 0)
        return;
    OSDictionary *d = OSDictionary::withCapacity(24);
    if (!d) return;
    auto putNum = [&](const char *k, uint64_t v) {
        if (OSNumber *n = OSNumber::withNumber(v, 64)) { d->setObject(k, n); n->release(); }
    };
    auto putFlag = [&](const char *k, bool v) {
        d->setObject(k, v ? kOSBooleanTrue : kOSBooleanFalse);
    };
    auto putStr = [&](const char *k, const char *s) {
        if (OSString *o = OSString::withCString(s)) { d->setObject(k, o); o->release(); }
    };
    const WirelessTelemetry &t = gWls.tel;
    putFlag("Initialized", t.initialized);
    putFlag("PmicGpioOK", t.pmicGpioOk);
    putFlag("RxEnabled", t.rxEnabled);
    putFlag("InsertDisabled", t.insertDisabled);
    putFlag("RxConnected", t.rxConHigh);
    putFlag("RxEventHigh", t.rxEventHigh);
    putFlag("I2cBusActive", t.busActive);
    putNum("RxEnApid", uint64_t(int64_t(t.rxEnApid)));
    putNum("RxEnOwner", t.rxEnOwner);
    putNum("InsertDisApid", uint64_t(int64_t(t.insertDisApid)));
    putNum("InsertDisOwner", t.insertDisOwner);
    putNum("Connects", t.connects);
    putNum("I2cErrors", t.i2cErrors);
    putNum("I2cLastResult", uint64_t(int64_t(t.i2cLast)));
    putNum("IrqsCleared", t.irqsCleared);
    if (t.chip.valid) {
        putNum("ChipID", t.chip.chipId);
        putNum("FwVersion", t.chip.fwVersion);
        putStr("Mode", t.chip.modeName());
        putNum("RppType", t.chip.rppType);
        putNum("TxPowerCapMW", t.chip.txPowerMw());
        putNum("RxVoutMV", t.chip.voutMv);
        putNum("RxIoutMA", t.chip.ioutMa);
        putNum("RxVrectMV", t.chip.vrectMv);
        putNum("RxTempRaw", t.chip.tjRaw);
        putFlag("VacAcdrvOK", t.chip.vacAcdrvOk());
    }
    service->setProperty("WirelessStatus", d);
    d->release();
    gWls.lastPublishMs = nowMs;
    gWls.dirty = false;
}

}  // namespace erhaipower
