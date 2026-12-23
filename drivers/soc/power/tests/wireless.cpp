// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for OnePlus 13 wireless charging: NU1669 protocol, ADSP BC_WLS battmgr
// opcodes (0x34/0x35), USB/wireless coexistence, and ChargeModel stepped WLS ICL ramp.
#include "ChargeModel.h"
#include "BatteryWire.h"
#include "WirelessNu1669.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

using namespace erhaipower;

static void testNu1669DecodeAndMailbox() {
    uint8_t sram[kNu1669InfoBlockBytes] = {};
    // Chip ID 0x1669 LE, fw 0x2a, EPP (0x31), 15 W (0x1e = 30 * 0.5 W), LDO_ON | EPP_CAP,
    // vout=9000 mV, iout=1150 mA, vrect=9400 mV, vac_acdrv=0x5a.
    sram[kNu1669OffChipId] = 0x69;
    sram[kNu1669OffChipId + 1] = 0x16;
    sram[kNu1669OffHwVer] = 0x01;
    sram[kNu1669OffCustId] = 0x04;
    sram[kNu1669OffFwVer] = 0x2a;
    sram[kNu1669OffRppType] = kNu1669ModeEpp;
    sram[kNu1669OffTxPwrCap] = 0x1eu;
    const uint32_t irq = kNu1669IrqLdoOn | kNu1669IrqEppCap;
    sram[kNu1669OffIntFlag] = uint8_t(irq);
    sram[kNu1669OffIntFlag + 1] = uint8_t(irq >> 8);
    sram[kNu1669OffVout] = uint8_t(9000u & 0xffu);
    sram[kNu1669OffVout + 1] = uint8_t(9000u >> 8);
    sram[kNu1669OffIout] = uint8_t(1150u & 0xffu);
    sram[kNu1669OffIout + 1] = uint8_t(1150u >> 8);
    sram[kNu1669OffVrect] = uint8_t(9400u & 0xffu);
    sram[kNu1669OffVrect + 1] = uint8_t(9400u >> 8);
    sram[kNu1669OffVacAcdrv] = kNu1669VacAcdrvOk;

    Nu1669Snapshot snap{};
    assert(decodeNu1669Block(sram, snap));
    assert(snap.valid && snap.chipId == kNu1669ChipId && snap.fwVersion == 0x2a);
    assert(snap.isEpp() && !snap.isBpp() && strcmp(snap.modeName(), "EPP") == 0);
    assert(snap.txPowerMw() == 15000 && snap.voutMv == 9000 && snap.ioutMa == 1150 && snap.vrectMv == 9400);
    assert(snap.vacAcdrvOk() && snap.intFlag == irq);

    // Wrong chip ID rejected.
    sram[kNu1669OffChipId] = 0x00;
    assert(!decodeNu1669Block(sram, snap) && !snap.valid);
    sram[kNu1669OffChipId] = 0x69;

    // Mailbox IRQ clear writes: poll 0x212c (busy once then 0), write 1 to 0x212c,
    // write len=4 to 0x0000, write 4 bytes to 0x0001, trigger offset 0x28 at 0x0060.
    struct FakeBus {
        uint8_t sram[kNu1669InfoBlockBytes];
        unsigned busyReads = 0;
        uint8_t busyVal = 0;
        uint8_t wrLen = 0;
        uint8_t wrData[16] = {};
        uint8_t trigOff = 0;
        unsigned writes = 0;
    } fb{};
    memcpy(fb.sram, sram, sizeof sram);
    Nu1669BusOps ops{};
    ops.ctx = &fb;
    ops.read = [](void *c, uint16_t reg, uint8_t *buf, uint8_t len) -> int {
        auto *f = static_cast<FakeBus *>(c);
        if (reg == kNu1669BusyReg && len == 1) {
            buf[0] = (f->busyReads++ == 0) ? 1u : 0u;
            return 0;
        }
        if (reg >= kNu1669SramBase && reg + len <= kNu1669SramBase + kNu1669InfoBlockBytes) {
            memcpy(buf, f->sram + (reg - kNu1669SramBase), len);
            return 0;
        }
        return -1;
    };
    ops.write = [](void *c, uint16_t reg, const uint8_t *buf, uint8_t len) -> int {
        auto *f = static_cast<FakeBus *>(c);
        ++f->writes;
        if (reg == kNu1669BusyReg && len == 1) { f->busyVal = buf[0]; return 0; }
        if (reg == kNu1669GenRwLen && len == 1) { f->wrLen = buf[0]; return 0; }
        if (reg == kNu1669GenRwData && len <= 15) { memcpy(f->wrData, buf, len); return 0; }
        if (reg == kNu1669IntTrig && len == 1) { f->trigOff = buf[0]; return 0; }
        return -1;
    };
    assert(readNu1669Snapshot(ops, snap) == 0 && snap.valid && snap.isEpp());
    assert(clearNu1669Irq(ops, irq) == 0);
    assert(fb.busyReads == 2 && fb.busyVal == 1 && fb.wrLen == 4 && fb.trigOff == kNu1669OffIntClear);
    assert(nu1669Le32(fb.wrData) == irq && fb.writes == 4);

    // Coexistence rule: RX enabled only when running and USB is neither online nor connected.
    assert(nu1669WantRxEnabled(false, false, false));
    assert(!nu1669WantRxEnabled(true, false, false));
    assert(!nu1669WantRxEnabled(false, true, false));
    assert(!nu1669WantRxEnabled(false, false, true));
    // NU1669 LDO online check: low vout during initial ramp is not online; >=4000 mV is online
    // even when ADSP WLS_ONLINE stays 0 (observed on OnePlus 13).
    Nu1669Snapshot ramp = snap;
    ramp.voutMv = 46;
    assert(!ramp.ldoOnline() && !nu1669WirelessOnline(false, true, ramp));
    assert(snap.ldoOnline() && nu1669WirelessOnline(false, true, snap));
    assert(!nu1669WirelessOnline(false, false, snap));
    puts("NU1669 decode, mailbox IRQ clear, and USB coexistence: PASS");
}

static void testBattmgrWlsWire() {
    PbmState b{};
    erhai_battery_init(&b);
    pagani_bm_enable_wls(&b, 1);
    b.valid |= pagani_bm_bit(PbmFull);

    // WLS_SET allowed for WLS_INPUT_CURR_LIMIT (8) and OPLUS WLS_BOOST_AICL_ENABLE (13).
    assert(pagani_bm_set(&b, PBM_OP_WLS_SET, PbmPropWlsAiclEnable, 1, 1) == 0);
    assert(pagani_bm_set(&b, PBM_OP_WLS_SET, PbmPropWlsInputLimit, 750000, 2) == 0);
    assert(pagani_bm_set(&b, PBM_OP_WLS_SET, 99, 1, 3) == -2);

    uint8_t req[PBM_REQUEST_BYTES] = {}, resp[PBM_REQUEST_BYTES] = {};
    for (int i = 0; i < 2; ++i) {
        assert(pagani_bm_next(&b, req) == PBM_REQUEST_BYTES);
        assert(pbat_le32(req + 8) == PBM_OP_WLS_SET);
        memcpy(resp, req, sizeof req);
        pbat_put32(resp + 12, pbat_le32(req + 16));
        pbat_put32(resp + 16, pbat_le32(req + 20));
        pbat_put32(resp + 20, 0);
        assert(erhai_battery_receive(&b, resp, sizeof resp) == PbmSetDone);
    }
    assert(b.sets_ok == 2);

    // The SET completion already queued a fast refresh cycle with WLS offline:
    // it polls WLS_ONLINE (0x34/0) and skips active-only WLS fields.
    unsigned wlsGets = 0;
    while (pagani_bm_next(&b, req) == PBM_REQUEST_BYTES) {
        const uint32_t op = pbat_le32(req + 8), prop = pbat_le32(req + 16);
        if (op == PBM_OP_WLS_GET) ++wlsGets;
        pbat_put32(resp, PBM_OWNER);
        pbat_put32(resp + 4, PBM_TYPE_REQUEST);
        pbat_put32(resp + 8, op);
        pbat_put32(resp + 12, prop);
        pbat_put32(resp + 16, (op == PBM_OP_WLS_GET && prop == 0) ? 0u : 1u);
        pbat_put32(resp + 20, 0);
        const int r = erhai_battery_receive(&b, resp, sizeof resp);
        if (r == PbmCycleDone) break;
    }
    assert(wlsGets == 1 && pagani_bm_has(&b, PbmWlsOnline) && b.value[PbmWlsOnline] == 0);

    // Cycle with WLS online polls all 6 WLS fields.
    pagani_bm_refresh(&b, 0);
    wlsGets = 0;
    while (pagani_bm_next(&b, req) == PBM_REQUEST_BYTES) {
        const uint32_t op = pbat_le32(req + 8), prop = pbat_le32(req + 16);
        if (op == PBM_OP_WLS_GET) ++wlsGets;
        pbat_put32(resp, PBM_OWNER);
        pbat_put32(resp + 4, PBM_TYPE_REQUEST);
        pbat_put32(resp + 8, op);
        pbat_put32(resp + 12, prop);
        pbat_put32(resp + 16, (op == PBM_OP_WLS_GET && prop == 0) ? 1u : 5500000u);
        pbat_put32(resp + 20, 0);
        const int r = erhai_battery_receive(&b, resp, sizeof resp);
        if (r == PbmCycleDone) break;
    }
    assert(wlsGets == 6 && pagani_bm_has(&b, PbmWlsVoltage) && b.value[PbmWlsVoltage] == 5500000);
    puts("BatteryBattmgr BC_WLS_STATUS_GET/SET (0x34/0x35): PASS");
}

static Facts makeWlsFacts(bool wlsOnline, bool epp, uint32_t voutMv, uint16_t txCapMw, bool usbOnline = false) {
    Facts f{};
    f.battery.known = true;
    f.battery.mv = 3900;
    f.battery.ma = 600;
    f.battery.temp = 280;
    f.battery.capacity = 4500;
    f.battery.cycles = 10;
    f.battery.qualified = true;
    f.battery.fccKnown = true;
    f.battery.fccUA = 3000000;
    f.battery.fccMaxKnown = true;
    f.battery.fccMaxUA = 6000000;
    f.battery.enableKnown = true;
    f.battery.enable = 1;
    f.usb.known = true;
    f.usb.online = usbOnline;
    f.usb.vbusUV = usbOnline ? 5000000 : 0;
    f.usb.adapterType = usbOnline ? 2 : 0;
    f.usb.iclUA = usbOnline ? 2000000 : 0;
    f.wls.known = true;
    f.wls.online = wlsOnline;
    f.wls.rxConnected = wlsOnline;
    f.wls.epp = epp;
    f.wls.voutUV = voutMv * 1000u;
    f.wls.rxVoutMv = uint16_t(voutMv);
    f.wls.txCapMw = txCapMw;
    return f;
}

static void testChargeModelWirelessRamp() {
    ChargeModel m{};
    uint64_t now = 10000;
    auto drain = [&](const Facts &f) {
        for (int i = 0; i < 16; ++i) {
            Write w = m.decide(f, now);
            if (!w.valid) break;
            // Wireless must never issue USB input levers (Icl, Pdo, Qc, Pps*).
            if (f.wls.online && !f.usb.online) {
                assert(w.lever != Icl && w.lever != Pdo && w.lever != Qc && w.lever != PpsEn);
            }
            m.ack(0, now);
        }
    };

    // 1. Qi BPP 5 W: enables WLS AICL, starts at 500 mA, steps to 750 mA after 1 s, caps FCC <= 1200 mA.
    Facts bpp = makeWlsFacts(true, false, 5500, 5000);
    drain(bpp);
    assert(m.online && m.wireless && !m.wirelessEpp);
    assert(m.levers.same(WlsAiclEn, 1));
    assert(m.levers.same(WlsIcl, 500000));
    assert(m.levers.same(Fcc, 1200000));
    assert(m.levers.same(ChgEn, 1));
    assert(m.rising(bpp));

    now += 1000;
    drain(bpp);
    assert(m.levers.same(WlsIcl, 750000));
    assert(!m.rising(bpp));

    // 2. Upgrade to Qi EPP 15 W (9 V): ramps 750 -> 1000 -> 1250 -> 1500 mA at 1 s intervals, FCC <= 2000 mA.
    Facts epp = makeWlsFacts(true, true, 9000, 15000);
    const uint32_t eppSteps[3] = {1000000u, 1250000u, 1500000u};
    for (uint32_t expected : eppSteps) {
        now += 1000;
        drain(epp);
        assert(m.wirelessEpp && m.levers.same(WlsIcl, expected));
    }
    assert(m.levers.same(Fcc, 2000000));
    assert(!m.rising(epp));

    // 3. Input suspend drops WLS ICL to 0 immediately.
    epp.inputSuspend = true;
    drain(epp);
    assert(m.levers.same(WlsIcl, 0));

    // 4. USB beats wireless if USB comes online.
    Facts usb = makeWlsFacts(true, true, 9000, 15000, true);
    now += 1000;
    drain(usb);
    assert(m.online && !m.wireless);

    // 5. Disconnect cleans up wireless state.
    Facts off = makeWlsFacts(false, false, 0, 0, false);
    now += 1000;
    drain(off);
    assert(!m.online && !m.wireless && m.wlsTargetIclUA == 0);
    // 6. WlsAiclEn refusal must NOT stall WlsIcl ramp.
    ChargeModel m2{};
    now = 50000;
    Facts bpp2 = makeWlsFacts(true, false, 5520, 5000);
    for (int i = 0; i < 16; ++i) {
        Write w = m2.decide(bpp2, now);
        if (!w.valid) break;
        m2.ack(w.lever == WlsAiclEn ? -22 : 0, now);
    }
    assert(m2.wlsAiclTried && m2.levers.same(WlsIcl, 500000));
    now += 1000;
    for (int i = 0; i < 8; ++i) {
        Write w = m2.decide(bpp2, now);
        if (!w.valid) break;
        m2.ack(0, now);
    }
    assert(m2.levers.same(WlsIcl, 750000));
    puts("ChargeModel wireless BPP/EPP stepped ICL ramp, FCC cap, suspend & USB priority: PASS");
}

int main() {
    testNu1669DecodeAndMailbox();
    testBattmgrWlsWire();
    testChargeModelWirelessRamp();
    return 0;
}
