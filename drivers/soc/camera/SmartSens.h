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
#include "SmartSensLyt808Init.h"
#include "SmartSensLyt600.h"
#include "SmartSensS5kjn5.h"
#include "SmartSensS5kjn5Init.h"
#include <stddef.h>
namespace erhaicamera {
enum class Sensor : uint8_t { rear, front, ultrawide, tele };
enum class Rail : uint8_t { dovdd, dvdd, avdd, vaf, custom1, custom2, phy09, phy12 };
constexpr bool shared(Rail r) { return r == Rail::phy09 || r == Rail::phy12; }
constexpr unsigned kNoPin = 0xffu, kNoRail = 0xffu;
// The adapter resolves these board properties from its device-tree node.
// Pin fields index CameraHw.h's kPins; resetPin is kNoPin when reset is a PMIC GPIO (resetPpid).
struct BoardSensor {
    unsigned address, mclk, mclkHz, phy, linkHz, lanes;
    unsigned sdaPin, sclPin, mclkPin, resetPin, resetPpid;
    unsigned cci, cciMaster;          // cci: 0 software I2C, 1 CCI0, 2 CCI1
    unsigned railDovdd, railDvdd, railAvdd, railVaf, railCustom1, railCustom2;
    unsigned railPhy09, railPhy12;
    unsigned vanaPpid;                // nonzero: AVDD is a PMIC GPIO (rear)
    unsigned idReg, idValue, idAlt, idPageReg, idPageValue;
    unsigned idDelayUs, resetToMclkUs;
};
struct Mode { unsigned width, height, hts, vts, pixelRate; };
constexpr Mode mode(Sensor s, bool bin) {
    (void)bin;
    switch (s) {
    case Sensor::rear: return Mode{4096u, 3072u, 9696u, 7528u, 600000000u};
    case Sensor::front: return Mode{3280u, 2464u, 3768u, 7642u, 368000000u};
    case Sensor::ultrawide: return Mode{4096u, 3072u, 4784u, 6408u, 1369234285u};
    case Sensor::tele: return Mode{4096u, 3072u, 4616u, 6336u, 877409280u};
    }
    return Mode{};
}
constexpr unsigned chipId(Sensor s) {
    switch (s) {
    case Sensor::rear: return 0x9186;
    case Sensor::front: return 0x0615;
    case Sensor::ultrawide: return 0x38e5;
    case Sensor::tele: return 0x8202;
    }
    return 0;
}
constexpr unsigned phyTimerRcg(unsigned phy) { return 0x10004 + 0x20 * phy; }
constexpr unsigned phyTimerBranch(unsigned phy) { return phyTimerRcg(phy) + 0x18; }
constexpr unsigned phyBranch(unsigned phy) { return phyTimerRcg(phy) + 0x1c; }
// One owner serializes all sensors, including shared sensor supplies. The Ops
// adapter must hold the service's sequence lock for this object's entire life.
// A failed vote is considered acquired: cleanup still withdraws our own vote.
template<class Ops> class SmartSens {
    Ops &io;
    const BoardSensor &board;
    Sensor sensor;
    unsigned rails = 0;
    bool clock = false, resetOwned = false, powered = false, streaming = false, configured = false;
    Rail rail(unsigned n) const {
        Rail list[6] = {Rail::dovdd, Rail::dvdd, Rail::avdd};
        unsigned count = 3;
        if (board.railVaf != kNoRail) list[count++] = Rail::vaf;
        if (board.railCustom1 != kNoRail) list[count++] = Rail::custom1;
        if (board.railCustom2 != kNoRail) list[count++] = Rail::custom2;
        return n < count ? list[n] : Rail::vaf;
    }
    unsigned railCount() const {
        return 3u + (board.railVaf != kNoRail ? 1u : 0u) +
               (board.railCustom1 != kNoRail ? 1u : 0u) +
               (board.railCustom2 != kNoRail ? 1u : 0u);
    }
    template<size_t N> bool table(const Register (&entries)[N]) {
        for (const auto &r : entries) {
            if (!io.write(board.address, r.address, 1, r.value)) return false;
            if (r.delay) io.delay(unsigned(r.delay));
        }
        return true;
    }
    template<size_t N> bool table16(const Register16 (&entries)[N]) {
        for (const auto &r : entries) {
            if (!io.write(board.address, r.address, 2, r.value)) return false;
            if (r.delay) io.delay(unsigned(r.delay));
        }
        return true;
    }
    template<size_t N, size_t M> bool tableBurst(const BurstEntry (&entries)[N], const uint8_t (&data)[M]) {
        for (const auto &e : entries) {
            if ((e.length & 1u) || size_t(e.offset) + e.length > M) return false;
            const uint8_t *p = data + e.offset;
            for (unsigned off = 0; off < e.length; off += 2) {
                const uint16_t val = uint16_t(p[off]) << 8 | p[off + 1];
                if (!io.write(board.address, uint16_t(e.address + off), 2, val)) return false;
            }
            if (e.delay) io.delay(unsigned(e.delay));
        }
        return true;
    }
public:
    SmartSens(Ops &ops, const BoardSensor &b, Sensor s): io(ops), board(b), sensor(s) {}
    bool vote(Rail r, bool on) { return shared(r) && !on ? true : io.vote(r, on); }
    bool powerOn() {
        if (powered || rails || clock || resetOwned) return false;
        if (!vote(Rail::phy09, true) || !vote(Rail::phy12, true)) return false;
        resetOwned = true;
        if (!io.reset(board, false)) { powerOff(); return false; }
        for (unsigned i = 0; i != railCount(); ++i) {
            ++rails;
            if (!vote(rail(i), true)) { powerOff(); return false; }
            io.delay(1500);
        }
        // LYT-808/IMX-615: MCLK first, then reset release. S5KJN5 (mainline
        // s5kjn5_power_on): reset release, settle, MCLK, settle, then probe ID.
        if (board.resetToMclkUs) {
            if (!io.reset(board, true)) { powerOff(); return false; }
            io.delay(board.resetToMclkUs);
            clock = true;
            if (!io.mclk(board.mclk, board.mclkHz, true)) { powerOff(); return false; }
            io.delay(board.idDelayUs);
        } else {
            clock = true;
            if (!io.mclk(board.mclk, board.mclkHz, true)) { powerOff(); return false; }
            io.delay(1500);
            if (!io.reset(board, true)) { powerOff(); return false; }
            io.delay(board.idDelayUs);
        }
        if (board.idPageReg && !io.page(board, board.idPageReg, 2, board.idPageValue)) { powerOff(); return false; }
        uint32_t id = 0;
        const bool readOk = io.read(board.address, board.idReg, 2, id);
        const bool match = readOk && (id == board.idValue || (board.idAlt && id == board.idAlt));
        if (!match) { powerOff(); return false; }
        powered = true;
        return true;
    }
    bool controls(unsigned exposure, unsigned gain) {
        const Mode m = mode(sensor, true);
        if (!powered || exposure < 8 || exposure > m.vts - 48 || gain < 1024 || gain > 16384) return false;
        if (!io.write(board.address, 0x0202, 2, exposure)) return false;
        if (sensor == Sensor::ultrawide) {
            // S5KJN5 linear gain: code = real_gain * 32 (stock library fcvtzu #5);
            // gain is in units of 1/1024, so code = gain / 32.
            const unsigned code = gain / 32u;
            if (code < 0x20u || code > 0xa00u) return false;
            return io.write(board.address, 0x0204, 2, code) && io.write(board.address, 0x020e, 2, 0x0100);
        }
        if (sensor == Sensor::front) {
            // IMX615 10-bit Sony gain (stock com.qti.sensor.dodgefront.so): code = 1024 - 1024/gain (max 0x3f0).
            const unsigned code = 1024u - (1024u * 1024u) / gain;
            return io.write(board.address, 0x0204, 2, code) && io.write(board.address, 0x020e, 2, 0x0100);
        }
        // LYT-808 and LYT-600 14-bit Sony gain (stock dodgemain/dodgetele2.so): code = 16384 - 16384/gain.
        const unsigned code = 16384u - (16384u * 1024u) / gain;
        return io.write(board.address, 0x0204, 2, code) && io.write(board.address, 0x020e, 2, 0x0100);
    }
    // Native Bayer output (CameraLease.h sensorBayer()); user-space ISP rotates the finished image by 180 degrees.
    bool configure(bool bin = true) {
        if (!powered || streaming) return false;
        configured = false;
        switch (sensor) {
        case Sensor::rear:
            if (!table(lyt808_init) || !table(lyt808_mode)) return false;
            break;
        case Sensor::front:
            if (!table(imx615_init) || !table(imx615_mode)) return false;
            break;
        case Sensor::ultrawide:
            if (!tableBurst(s5kjn5_init, s5kjn5_init_data) || !table16(s5kjn5_mode)) return false;
            break;
        case Sensor::tele:
            if (!table(lyt600_init) || !table(lyt600_mode)) return false;
            break;
        }
        const Mode m = mode(sensor, bin);
        configured = io.write(board.address, 0x0340, 2, m.vts) && controls(1000, 1024);
        return configured;
    }
    bool start() {
        if (!powered || !configured || streaming) return false;
        streaming = true;
        return sensor == Sensor::ultrawide ? io.write(board.address, 0x0100, 2, 0x0103)
                                           : io.write(board.address, 0x0100, 1, 1);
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
