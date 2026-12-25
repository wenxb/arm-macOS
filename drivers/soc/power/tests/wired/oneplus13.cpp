// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real OnePlus 13 (dodge / silicon_p_770) 2S series battery & PD charging host test,
// compiled directly against devices/oneplus13/board.toml.
#include "WiredSim.h"
#include "PowerSourceMap.h"
#include <stdio.h>
using namespace erhaipower;

int main() {
    // 1. 2S pack float voltage (4500 * 2 = 9000 mV) and stock PD 9V 2A / 2200 mA FCC.
    {
        WiredSim s(17, 250, 4100);
        s.pd(2220);
        s.samples(1);
        assert(s.is(Pdo, 9000));
        assert(s.is(Icl, 2000000));
        assert(s.is(Fv, 9000));
        assert(s.is(Fcc, 2200000));
        assert(s.is(ChgEn, 1));
        assert(s.refused == 0);
    }

    // 2. Regression for the 95% premature SetFull cutoff:
    // At 4445 mV / 400 mA (OPD2413's old 4440 mV / 597 mA cutoff would declare Full after 6 samples),
    // OnePlus 13 (full_mv=4450, full_ma=150, full_count=12) MUST keep charging.
    {
        WiredSim s(17, 280, 4445);
        s.f.battery.ma = 400;
        s.f.battery.capacity = 9500;
        s.pd(2220);
        s.samples(15);
        assert(s.m.cell.phase == Cell::Normal);
        assert(s.is(SetFull, 0));
        assert(s.is(ChgEn, 1));

        // Even above 4450 mV, 250 mA (> 150 mA iterm) must keep charging.
        s.f.battery.mv = 4470;
        s.f.battery.ma = 250;
        s.f.battery.capacity = 9800;
        s.samples(15);
        assert(s.m.cell.phase == Cell::Normal);
        assert(s.is(SetFull, 0));

        // Below stock iterm (150 mA) and above full_mv (4450 mV): 12 samples still Normal, 13th declares Full.
        s.f.battery.ma = 140;
        s.f.battery.capacity = 10000;
        s.samples(12);
        assert(s.m.cell.phase == Cell::Normal);
        s.samples(1);
        assert(s.m.cell.phase == Cell::Full);
        assert(s.is(SetFull, 1));
        assert(s.is(ChgEn, 0));

        // Recharge threshold in normal temp (28 C) is 4400 mV (> 5 samples).
        s.f.battery.mv = 4401;
        s.samples(8);
        assert(s.m.cell.phase == Cell::Full);
        s.f.battery.mv = 4400;
        s.samples(6);
        assert(s.m.cell.phase == Cell::Normal);
        assert(s.is(ChgEn, 1));
    }

    // 3. High-voltage gear at 4180 mV in cool region (10 C, region 3): 2020 -> 757 mA.
    {
        WiredSim s(17, 100, 4179);
        assert(s.is(Fcc, 2020000));
        s.f.battery.mv = 4180;
        s.samples(1);
        assert(s.is(Fcc, 757000));
        // Hysteresis drop in region 3 is 300 mV (stays High down to 3880 mV).
        s.f.battery.mv = 3880;
        s.samples(1);
        assert(s.is(Fcc, 757000));
        s.f.battery.mv = 3879;
        s.samples(1);
        assert(s.is(Fcc, 2020000));
    }

    // 4. Unplug restores fccMaxUA (6000000) rather than readback 6500000 -> zero 514 refusals.
    {
        WiredSim s(17, 250, 4000);
        s.pd(2220);
        s.samples(1);
        s.unplug();
        assert(s.refused == 0);
        assert(s.is(Fcc, 6000000));
        assert(s.is(Fv, 9000));
        assert(s.is(ChgEn, 1));
    }

    // 5. 2S PowerSourceMap: OnePlus 13 ADSP reports full=2500 mAh, design=4000 mAh, V_cell=4400 mV,
    // series current = -500 mA -> amperageMa = +1000 mA, batteryPowerMw = 4400 mW.
    {
        PbmState b = {};
        b.value[PbmVoltage] = 4400000;
        b.value[PbmCurrent] = -500000;
        b.value[PbmFull] = 2500000;
        b.value[PbmDesign] = 4000000;
        b.value[PbmChargeCounter] = 2375000;
        b.value[PbmCapacity] = 9500;
        const PowerValues p = mapPower(b, {}, {}, 0);
        assert(p.valid);
        assert(p.amperageMa == 1000);
        assert(p.batteryPowerMw == 4400);
    }

    // 6. USB-C dock with PD-IN (partner UFP peripheral = true): raises to PD 9V cleanly without touching D+/D-.
    {
        WiredSim s(17, 250, 4000);
        s.f.port.peripheral = true;
        s.pd(2220);
        s.samples(1);
        assert(s.is(Pdo, 9000));
        assert(s.is(Icl, 2000000));
        assert(!s.m.pumpWant.session);
    }

    puts("OnePlus 13 2S silicon-carbon battery & wired charging: PASS");
    return 0;
}
