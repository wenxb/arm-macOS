// SPDX-License-Identifier: GPL-2.0-only
// Hardware reference: yzddmr6/linux-sm8750 at 658c139dd9f3f51acd019545febb65f7a7956be2,
// drivers/media/i2c/sc1300cs.c and sc820cs.c. Register tables retain their provenance.
// Gain encoding reference: Copyright (C) 2015, 2018 MediaTek Inc.
// Origin: https://github.com/oppo-source/android_kernel_oppo_mt6835
// commit 9c93b939b3198a82775bbe3fb74f6e647b533825 (GPL-2.0).
#pragma once
#include "SmartSensTables.h"
#include "SmartSensImx615.h"
#include "SmartSensLyt808.h"
#include <stddef.h>
namespace erhaicamera {
enum class Sensor { rear, front };
enum class Rail { dovdd, rearDvdd, frontDvdd, avdd, vaf, phyRear, phyFront, phyPll };
constexpr bool shared(Rail r) { return r == Rail::phyRear || r == Rail::phyFront || r == Rail::phyPll; }
// The adapter resolves these board properties from its device-tree node.
struct BoardSensor {
    unsigned address, mclk, mclkHz, phy, linkHz, lanes;
    unsigned sda, scl, reset, resetPpid;
};
struct Mode { unsigned width, height, hts, vts, pixelRate; };
constexpr Mode mode(Sensor s, bool bin) {
    (void)bin;
    return s == Sensor::rear ? Mode{4096u, 3072u, 11344, 6417, 600000000}
                            : Mode{3280u, 2464u, 3768, 7642, 368000000};
}
constexpr unsigned chipId(Sensor s) { return s == Sensor::rear ? 0x9186 : 0x0615; }
constexpr unsigned phyTimerRcg(unsigned phy) { return 0x10004 + 0x20 * phy; }
constexpr unsigned phyTimerBranch(unsigned phy) { return phyTimerRcg(phy) + 0x18; }
constexpr unsigned phyBranch(unsigned phy) { return phyTimerRcg(phy) + 0x1c; }
// One owner serializes both sensors, including shared sensor supplies. The Ops
// adapter must hold the service's sequence lock for this object's entire life.
// A failed vote is considered acquired: cleanup still withdraws our own vote.
template<class Ops> class SmartSens {
    Ops &io;
    const BoardSensor &board;
    Sensor sensor;
    unsigned rails = 0;
    bool clock = false, resetOwned = false, powered = false, streaming = false, configured = false;
    Rail rail(unsigned n) const {
        return n == 0 ? Rail::dovdd : n == 1 ? (sensor == Sensor::rear ? Rail::rearDvdd : Rail::frontDvdd) : Rail::avdd;
    }
    template<size_t N> bool table(const Register (&entries)[N]) {
        for (const auto &r : entries) {
            if (!io.write(board.address, r.address, 1, r.value)) return false;
            if (r.delay) io.delay(unsigned(r.delay) * 1000u);
        }
        return true;
    }
public:
    SmartSens(Ops &ops, const BoardSensor &b, Sensor s): io(ops), board(b), sensor(s) {}
    bool vote(Rail r, bool on) { return shared(r) && !on ? true : io.vote(r, on); }
    bool powerOn() {
        if (powered || rails || clock || resetOwned) return false;
        if (!vote(sensor == Sensor::rear ? Rail::phyRear : Rail::phyFront, true) || !vote(Rail::phyPll, true)) return false;
        resetOwned = true;
        if (!io.reset(board, false)) { powerOff(); return false; }
        for (unsigned i = 0; i != 3; ++i) {
            ++rails;
            if (!vote(rail(i), true)) { powerOff(); return false; }
            io.delay(1500);
        }
        clock = true;
        if (!io.mclk(board.mclk, board.mclkHz, true)) { powerOff(); return false; }
        io.delay(1500);
        if (!io.reset(board, true)) { powerOff(); return false; }
        io.delay(12000);
        uint32_t id = 0;
        if (!io.read(board.address, 0x0016, 2, id) || id != chipId(sensor)) { powerOff(); return false; }
        powered = true;
        return true;
    }
    bool controls(unsigned exposure, unsigned gain) {
        const Mode m = mode(sensor, true);
        if (!powered || exposure < 8 || exposure > m.vts - 48 || gain < 1024 || gain > 16384) return false;
        const unsigned code = 1024u - (1024u * 1024u) / gain;
        return io.write(board.address, 0x0202, 2, exposure) && io.write(board.address, 0x0204, 2, code) &&
               io.write(board.address, 0x020e, 2, 0x0100);
    }
    // Native BGGR output (CameraLease.h kSensorBayer); user-space ISP rotates the finished image by 180 degrees.
    bool configure(bool bin = true) {
        if (!powered || streaming) return false;
        configured = false;
        if (sensor == Sensor::rear) {
            if (!table(lyt808_mode)) return false;
            const Mode m = mode(sensor, bin);
            configured = io.write(board.address, 0x0340, 2, m.vts) && controls(1000, 1024);
            return configured;
        }
        if (!table(imx615_init) || !table(imx615_mode)) return false;
        const Mode m = mode(sensor, bin);
        configured = io.write(board.address, 0x0340, 2, m.vts) && controls(1000, 1024);
        return configured;
    }
    bool start() {
        if (!powered || !configured || streaming) return false;
        streaming = true;
        return io.write(board.address, 0x0100, 1, 1);
    }
    bool stop() {
        if (!streaming) return true;
        if (!io.write(board.address, 0x0100, 1, 0)) return false;
        streaming = false;
        return true;
    }
    bool powerOff() {
        bool ok = true;
        if (streaming) { ok = io.write(board.address, 0x0100, 1, 0); streaming = false; }
        if (clock) { ok = io.mclk(board.mclk, board.mclkHz, false) && ok; clock = false; io.delay(5500); }
        if (resetOwned) { ok = io.reset(board, false) && ok; resetOwned = false; io.delay(1500); }
        while (rails) { ok = vote(rail(--rails), false) && ok; io.delay(1500); }
        powered = configured = false;
        return ok;
    }
};
}
