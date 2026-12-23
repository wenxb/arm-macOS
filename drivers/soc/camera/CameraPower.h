// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// Clock, bus and power sequencing; SmartSens owns sensor rails and reset.
#pragma once
#include <stdint.h>
#include "Sm8750BitI2c.h"
#include "CameraHw.h"
#include "CameraSurvey.h"
#include "CciMaster.h"

namespace sm8750camera {
using sm8750i2c::BitI2c;
using sm8750i2c::I2c;
using sm8750i2c::LineIo;

struct VrmCmd {
  uint32_t reg, value;
};

struct PowerOptions {
  bool rearCci = true;       // CCI0; false: software I2C on gpio115/116
  bool mclk24 = true;        // retained diagnostic field; both SmartSens parts require 24 MHz
  unsigned cciKhz = 400;     // 100 or 400 (CCI clock from the XO)
  unsigned bitHalfUs = 5;    // the software I2C's half bit (5: about 80-100 kHz)
  bool busPullUp = true;     // SM8750 TLMM bias-pull-up on the software I2C lines
  bool blind = false;        // vote a rail whose PMIC state could not be read
  unsigned holdMs = 0;       // keep the sensor powered this long after the ID
  int stopAt = 0;            // power down after this step (0: none)
  // Before the first CAMCC access (the rear on CCI0, or `camss`): CAMCC's power domains voted through the shared multimedia-vote
  // helper (ops.mmRails: MXC and MMCX at low_svs, MMCX with the display's floor), as Linux has them up before it touches CAMCC (GCC's
  // camera AHB is off at boot, so CAMCC's first access is this level's); withdrawn after the power-down.
  bool votes = true;
  // TITAN_TOP (with CAMCC's domains, GCC's camera AHB and the camera top AHB) for either sensor and bus: both sensor nodes name it
  // as their power domain, so Linux has it on whenever a sensor is powered, and CSIPHY, CSID and TFE need it. False stays for the
  // host model's tests only.
  bool camss = true;
};

enum : int {
  kStepGcc = 201, kStepResurvey = 202, kStepRefusals = 203, kStepBus = 205, kStepPins = 210, kStepRailFirst = 211, kStepAvdd = 212,
  kStepRails = 213, kStepMclk = 214, kStepReset = 215, kStepId = 230, kStepDown = 240,
};

enum class Failure : uint8_t {
  none, refused, allowlist, gcc, rail, railVoltage, gdsc, branch, rcg, pll, cci, bus, idMismatch, idRead, stopped, votes,
};
inline const char *failureName(Failure f)
{
  switch (f) {
  case Failure::none: return "none";
  case Failure::refused: return "refused by the survey";
  case Failure::allowlist: return "a store outside the allowlist";
  case Failure::gcc: return "a GCC branch did not run";
  case Failure::rail: return "a rail vote failed or did not read back enabled and ready";
  case Failure::railVoltage: return "a rail read back at another voltage";
  case Failure::gdsc: return "TITAN_TOP did not power up";
  case Failure::branch: return "a clock branch did not run";
  case Failure::rcg: return "a clock source did not update";
  case Failure::pll: return "the MCLK PLL did not lock";
  case Failure::cci: return "the CCI controller did not reset";
  case Failure::bus: return "the bus is held low";
  case Failure::idMismatch: return "the chip ID is not the expected one";
  case Failure::idRead: return "the chip ID read failed";
  case Failure::stopped: return "stopped on request";
  case Failure::votes: return "the shared multimedia votes (MXC/MMCX) were not sent";
  }
  return "?";
}

struct RailRecord {
  bool voted = false, ours = false;
  RailState found, on, off;
};

struct SensorResult {
  bool attempted = false, idOk = false, cleanOff = false;
  Sensor which = Sensor::rear;
  const char *bus = "";
  uint32_t mclkHz = 0;
  uint16_t id = 0;
  unsigned tries = 0;
  int failedStep = 0;
  Failure failure = Failure::none;
  const char *why = nullptr;   // a refusal's reason, or the bus's last error
  CciResult cci = CciResult::ok;
  I2c i2c = I2c::ok;
  uint32_t cciVersion = 0, lastValue = 0;
  RailRecord rails[kRailCount];
  unsigned writes = 0, quietWrites = 0, refusedStores = 0, offWarnings = 0;
  bool voted = false;          // CAMCC's domains voted (and withdrawn at the power-down)
  unsigned sensorWrites = 0, sensorWriteFailures = 0;   // level 3's register writes over the sensor's bus
};

// What was changed, so that powerDown() takes back exactly that.
struct Undo {
  bool gcc[3] = {};                   // camera AHB, camera XO, MCLK AHB enabled by us
  bool ccCritical[4] = {};
  bool titan = false;
  uint32_t titanFound = 0;
  bool topAhb = false;
  bool cciBranch[2] = {};
  bool cciRcgChanged[2] = {}, slowAhbRcg = false;
  uint32_t slowAhbCfg = 0, cciRcgWords[2][4] = {};   // CFG, M, N, D as found
  bool mclkRcg = false, mclkBranch = false, pll = false, pllConfigured = false;
  uint32_t mclkWords[4] = {};
  bool pin[kPinCount] = {};
  PinState pinFound[kPinCount];
  bool rail[kRailCount] = {};
  bool cciUp = false;
  uint32_t cciIrqMask = 0;
  bool votes = false;
};

template <class O>
class Session {
 public:
  Session(O &ops, const PowerOptions &opt) : ops(ops), opt(opt) {}
  O &ops;
  PowerOptions opt;

  // Powers `which`, reads its ID, powers it down. `s` is level 1's survey (re-read here after step 201). The result is the
  // session's own (valid while it lives: nothing of this size is copied onto the camera thread's stack).
  const SensorResult &run(Sensor which, const Loader &loader, const Pmic &pmic, const SurveyOptions &so, Survey &s)
  {
    begin(which, loader, pmic, so, s);
    end();
    return r_;
  }
  // Level 3's halves of run(): begin() powers the sensor and reads its ID (true: the ID matched and it stays powered, its bus up);
  // end() powers it down (always, after begin, whatever begin returned).
  bool begin(Sensor which, const Loader &loader, const Pmic &pmic, const SurveyOptions &so, Survey &s)
  {
    renew(r_);
    renew(u_);
    r_.attempted = true;
    r_.which = which;
    which_ = which;
    rear_ = which == Sensor::rear;
    board_ = &kSensorBoards[unsigned(which)];
    f_ = &kSensors[unsigned(which)];
    const unsigned cci = board_->cci;
    if (cciEnabled()) {
      const unsigned c = cci - 1, m = board_->cciMaster;
      r_.bus = c == 0 ? (m ? "CCI0 master 1" : "CCI0 master 0") : (m ? "CCI1 master 1" : "CCI1 master 0");
    } else {
      r_.bus = which == Sensor::rear ? "software I2C gpio115/116" : "software I2C gpio4/5";
    }
    found_ = s;
    bringUp(loader, pmic, so, s);
    return r_.idOk;
  }
  void end() { powerDown(); }
  const SensorResult &result() const { return r_; }
  bool cciEnabled() const { return board_->cci != 0 && (which_ != Sensor::rear || opt.rearCci); }
  unsigned cciController() const { return board_->cci - 1; }   // 0: CCI0, 1: CCI1
  bool viaCci() const { return cciEnabled(); }
  bool ownsTitan() const { return u_.titan; }   // TITAN_TOP was found collapsed and powered by this session
  void assertReset()
  {
    if (board_->resetPpid) {
      if (sensorConstructed_ && !ops.pmicGpio(board_->resetPpid, false)) ++r_.offWarnings;
    } else if (board_->resetPin != erhaicamera::kNoPin && u_.pin[board_->resetPin]) {
      pinLevel(board_->resetPin, false, "reset asserted");
    }
  }
  // A pre-ID register write (S5KJN5 needs 0xfcfc = 0x4000 before reading 0x0000).
  bool rawWrite(uint16_t reg, unsigned bytes, uint32_t value)
  {
    if (!bytes || bytes > 3) return false;
    uint8_t b[5] = {uint8_t(reg >> 8), uint8_t(reg)};
    for (unsigned i = 0; i < bytes; ++i) b[2 + i] = uint8_t(value >> (8 * (bytes - 1 - i)));
    if (viaCci()) {
      quietBus_ = true;
      r_.cci = cci_.write(f_->address, b, 2 + bytes);
      quietBus_ = false;
      return r_.cci == CciResult::ok;
    }
    r_.i2c = bit_.write(f_->address, b, 2 + bytes);
    return r_.i2c == I2c::ok;
  }
  // One register write over the sensor's bus (level 3: its tables and controls): the 16-bit register address, then `bytes` (1..3)
  // of the value, big-endian. Only while begin()'s bus is up.
  bool sensorWrite(uint16_t reg, unsigned bytes, uint32_t value)
  {
    if (!bytes || bytes > 3 || !r_.idOk) return false;
    const bool ok = rawWrite(reg, bytes, value);
    ++r_.sensorWrites;
    if (!ok) ++r_.sensorWriteFailures;
    return ok;
  }
  bool sensorRead(uint16_t reg, uint8_t *out, unsigned n)
  {
    if (!n || n > 4 || !r_.idOk) return false;
    if (viaCci()) return (r_.cci = cci_.readReg(f_->address, reg, 2, out, n)) == CciResult::ok;
    const uint8_t a[2] = {uint8_t(reg >> 8), uint8_t(reg)};
    return (r_.i2c = bit_.writeRead(f_->address, a, 2, out, n)) == I2c::ok;
  }
  // Auxiliary VCM actuator write over the active sensor's CCI master (silent bus logging, short timeout).
  bool actuatorWrite(uint8_t address, const uint8_t *bytes, unsigned count)
  {
    if (!viaCci() || !u_.cciUp || !r_.idOk || !bytes || !count || count > kCciMaxWrite) return false;
    quietBus_ = true;
    r_.cci = cci_.writeAux(address, bytes, count);
    quietBus_ = false;
    return r_.cci == CciResult::ok;
  }

  bool configureSensor(bool bin) { return sensorConstructed_ && device().configure(bin); }
  bool controlSensor(unsigned exposure, unsigned gain) {
    if (which_ == Sensor::rear) exposure &= ~1u;
    return sensorConstructed_ && device().controls(exposure, gain);
  }
  bool startSensor() { return sensorConstructed_ && device().start(); }
  bool stopSensor() { return !sensorConstructed_ || device().stop(); }
  // ------------------------------------------------------------------------------------------------------ the allowlist
  bool writable(uint64_t pa) const
  {
    const uint64_t gcc[3] = {kGccCameraAhb, kGccCameraXo, kGccMclkAhb};
    for (uint64_t o : gcc)
      if (pa == kGcc + o) return true;
    const uint64_t cc[] = {kGdscTitanTop, kCcDrvAhb, kCcDrvXo, kCcGdscClk, kCcSleepClk, kCcCamTopAhb, kCcCci0, kCcCci1,
                           kCcSlowAhbRcg, kCcSlowAhbRcg + kRcgCfg,
                           kCcCci0Rcg, kCcCci0Rcg + kRcgCfg, kCcCci0Rcg + kRcgM, kCcCci0Rcg + kRcgN, kCcCci0Rcg + kRcgD,
                           kCcCci1Rcg, kCcCci1Rcg + kRcgCfg, kCcCci1Rcg + kRcgM, kCcCci1Rcg + kRcgN, kCcCci1Rcg + kRcgD};
    for (uint64_t o : cc)
      if (pa == kCamCc + o) return true;
    const unsigned mclks[4] = {0, 1, 3, 4};
    const uint32_t rcgRegs[5] = {0, kRcgCfg, kRcgM, kRcgN, kRcgD};
    for (unsigned n : mclks) {
      for (uint32_t o : rcgRegs)
        if (pa == kMclkCc + mclkRcg(n) + o) return true;
      if (pa == kMclkCc + mclkBranch(n)) return true;
    }
    const uint32_t pllRegs[11] = {0x00, 0x04, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x24, 0x28, 0x2c, 0x30};   // Rivian ELU, MODE .. TEST_CTL_U
    for (uint32_t o : pllRegs)
      if (pa == kMclkCc + kMclkPll + o) return true;
    for (unsigned i = 0; i < kPinCount; ++i)
      if (pa == tlmmCfg(kPins[i].gpio) || pa == tlmmIo(kPins[i].gpio)) return true;
    const auto inCci = [pa](uint64_t base) { return pa >= base && pa < base + 0xc10 && !(pa & 3); };
    return inCci(kCci0) || inCci(kCci1);
  }

 private:
  // ---------------------------------------------------------------------------------------------------------- stores
  bool put(uint64_t pa, uint32_t v, const char *what)
  {
    if (!writable(pa)) {
      ++r_.refusedStores;
      ops.note("REFUSED store %08x to %#llx (%s): not on level 2's allowlist", v, (unsigned long long)pa, what);
      return false;
    }
    ++r_.writes;
    ops.wr(pa, v, what);
    return true;
  }
  bool putQuiet(uint64_t pa, uint32_t v)
  {
    if (!writable(pa)) {
      ++r_.refusedStores;
      return false;
    }
    ++r_.quietWrites;
    ops.wrQuiet(pa, v);
    return true;
  }
  bool poll(uint64_t pa, uint32_t mask, uint32_t want, unsigned us)
  {
    for (unsigned waited = 0;; ++waited) {
      r_.lastValue = ops.rd(pa);
      if ((r_.lastValue & mask) == want) return true;
      if (waited >= us) return false;
      ops.udelay(1);
    }
  }
  bool fail(int step, Failure f)
  {
    if (!r_.failedStep) {
      r_.failedStep = -step;
      r_.failure = f;
      ops.note("sensor failed step=%d reason=%s last=%08x", step, failureName(f), r_.lastValue);
    }
    return false;
  }
  bool stopHere(int step)
  {
    checkpoint(step);
    if (opt.stopAt && step >= opt.stopAt) return !fail(step, Failure::stopped);
    return false;
  }

  // Completion evidence, only from registers whose clocks this step has made
  // available. PMIC values are the actual railOn() readbacks, not vote requests.
  void checkpoint(int step) { ops.note("checkpoint step=%d sensor=%u", step, unsigned(which_) + 1); }

  // --------------------------------------------------------------------------------------------------------- branches
  bool branchOn(uint64_t cbcr, const char *what)
  {
    const uint32_t v = ops.rd(cbcr);
    if (!put(cbcr, v | kCbcrEnable, what)) return false;
    return poll(cbcr, kCbcrClkOff, 0, kBranchPollUs);
  }
  void branchOff(uint64_t cbcr, const char *what)
  {
    const uint32_t v = ops.rd(cbcr);
    if (!put(cbcr, v & ~kCbcrEnable, what)) return;
    if (!poll(cbcr, kCbcrClkOff, kCbcrClkOff, kBranchPollUs)) ++r_.offWarnings;   // a branch another vote keeps running
  }
  // GCC's camera branches: CLK_ENABLE set where clear; then, by Linux's rule, a hardware-gated branch (HW_CTL: the tablet's camera
  // and MCLK-controller AHB) counts as on without a CLK_OFF wait (it reads CLK_OFF set while idle); any other must
  // show CLK_OFF clear within 500 us.
  bool gccBranchOn(unsigned i, uint32_t off, const char *what)
  {
    const uint32_t v = ops.rd(kGcc + off);
    if (branchEnabled(v) && gccClockOn(v)) return true;
    ops.gccLock(true);
    const bool ok = put(kGcc + off, v | kCbcrEnable, what);
    ops.gccLock(false);
    if (!ok) return false;
    u_.gcc[i] = !(v & kCbcrEnable);
    if (branchHwGated(v)) return true;
    return poll(kGcc + off, kCbcrClkOff, 0, kBranchPollUs);
  }
  void gccBranchOff(unsigned i, uint32_t off, const char *what)
  {
    if (!u_.gcc[i]) return;
    ops.gccLock(true);
    put(kGcc + off, ops.rd(kGcc + off) & ~kCbcrEnable, what);
    ops.gccLock(false);
    u_.gcc[i] = false;
  }

  // An RCG to a configuration (the shared-RCG way: the root forced on for the switch, then released): CFG's source/divider/mode,
  // and M/N/D for an M/N counter. Returns false when the root does not come on or the update does not complete.
  bool rcgSet(uint64_t base, uint32_t cfg, bool mnd, uint32_t m, uint32_t n, uint32_t d, const char *what)
  {
    const uint32_t cmd = ops.rd(base);
    if (!put(base, cmd | kRcgRootEn, "RCG CMD: ROOT_EN (forced on for the switch)")) return false;
    bool ok = poll(base, kRcgRootOff, 0, kRcgUpdatePolls);
    if (ok) {
      if (mnd) {
        put(base + kRcgM, m, "RCG M");
        put(base + kRcgN, n, "RCG N (~(N - M))");
        put(base + kRcgD, d, "RCG D (~2D)");
      }
      const uint32_t old = ops.rd(base + kRcgCfg);
      ok = put(base + kRcgCfg, (old & ~kRcgCfgMask) | cfg, what);
      ok = ok && put(base, ops.rd(base) | kRcgUpdate, "RCG CMD: UPDATE");
      ok = ok && poll(base, kRcgUpdate, 0, kRcgUpdatePolls);
    }
    put(base, ops.rd(base) & ~kRcgRootEn, "RCG CMD: ROOT_EN released");
    return ok;
  }

  // ------------------------------------------------------------------------------------------------------------- pins
  void pinRecord(unsigned i)
  {
    if (u_.pin[i]) return;
    u_.pin[i] = true;
    u_.pinFound[i] = PinState{ops.rd(tlmmCfg(kPins[i].gpio)), ops.rd(tlmmIo(kPins[i].gpio))};
  }
  uint32_t pinBase(unsigned i, unsigned function, unsigned pull)
  {
    const uint32_t found = u_.pinFound[i].cfg;
    uint32_t cfg = (found & ~(kTlmmPullMask | kTlmmFuncMask | kTlmmDrvMask | kTlmmOe | kTlmmEgpioEnable)) |
                   uint32_t(function) << kTlmmFuncShift | drvField(kPins[i].driveMa) | pull;
    if (found & kTlmmEgpioPresent) cfg |= kTlmmEgpioEnable;   // this processor's TLMM owns the pin (as Linux claims it)
    return cfg;
  }
  bool pinOut(unsigned i, bool high, const char *what)
  {
    pinRecord(i);
    const uint64_t g = kPins[i].gpio;
    return put(tlmmIo(unsigned(g)), high ? kTlmmOut : 0, what) && put(tlmmCfg(unsigned(g)), pinBase(i, 0, 0) | kTlmmOe, what);
  }
  bool pinLevel(unsigned i, bool high, const char *what) { return put(tlmmIo(kPins[i].gpio), high ? kTlmmOut : 0, what); }
  bool pinFunc(unsigned i, const char *what)
  {
    pinRecord(i);
    return put(tlmmCfg(kPins[i].gpio), pinBase(i, kPins[i].function, kPins[i].pull), what);
  }
  // A software I2C line: GPIO, output value 0, released (input) until driven.
  bool pinOpenDrain(unsigned i, const char *what)
  {
    pinRecord(i);
    return put(tlmmIo(kPins[i].gpio), 0, what) && put(tlmmCfg(kPins[i].gpio), pinBase(i, 0, opt.busPullUp ? kPins[i].pull : 0u), what);
  }
  void pinRestore(unsigned i)
  {
    if (!u_.pin[i]) return;
    put(tlmmIo(kPins[i].gpio), u_.pinFound[i].io & kTlmmOut, "pin: output value as found");
    put(tlmmCfg(kPins[i].gpio), u_.pinFound[i].cfg, "pin: configuration as found");
    u_.pin[i] = false;
  }

  // ------------------------------------------------------------------------------------------------------------ rails
  bool railOn(unsigned i, int step)
  {
    RailRecord &rec = r_.rails[i];
    rec.found = found_.rails[i];
    if (rec.found.enabled() && rec.found.ready() && rec.found.mv >= kRails[i].mv) {
      ops.note("rail %s (%s): already on at %u mV: used as it is, not voted", kRails[i].supply, kRails[i].cmdDb, rec.found.mv);
      rec.on = rec.found;
      return true;
    }
    const VrmCmd cmds[3] = {{kVrmMode, kVrmModeHpm}, {kVrmVoltage, kRails[i].mv}, {kVrmEnable, 1}};
    rec.voted = true;
    rec.ours = true;
    u_.rail[i] = !sharedRail(i);
    if (ops.vrm(i, cmds, 3)) return fail(step, Failure::rail);
    ops.msleep(1);
    RailState now;
    const int rc = ops.pmic(i, now);
    rec.on = now;
    if (rc || !now.read) return opt.blind ? true : fail(step, Failure::rail);
    if (!now.enabled() || !now.ready()) return fail(step, Failure::rail);
    if (now.mv + 8 < kRails[i].mv || (!sharedRail(i) && now.mv > kRails[i].mv + 8)) return fail(step, Failure::railVoltage);
    return true;
  }
  void railOff(unsigned i)
  {
    if (sharedRail(i) || !u_.rail[i]) return;
    const VrmCmd off = {kVrmEnable, 0};
    if (ops.vrm(i, &off, 1)) ++r_.offWarnings;
    u_.rail[i] = false;
    RailState now;
    if (!ops.pmic(i, now)) r_.rails[i].off = now;
    if (now.read && now.enabled()) ++r_.offWarnings;   // another voter keeps it on
  }

  // ------------------------------------------------------------------------------------------------------------- MCLK
  // The MCLK PLL (Rivian ELU): matches Linux drivers/clk/qcom/cambistmclkcc-sm8750.c (cam_bist_mclk_cc_sm8750_regs_configure)
  // and drivers/clk/qcom/clk-alpha-pll.c (clk_rivian_evo_pll_configure / alpha_pll_lucid_5lpe_enable). Configured only once
  // when not already in standby with our 960 MHz config (never rewriting CONFIG_CTL or L_VAL while RESET_N is deasserted/high
  // on standby reopen); a PLL found running is used only at L 0x32 (960 MHz).
  bool pllOn()
  {
    const uint64_t p = kMclkCc + kMclkPll;
    const uint32_t mode = ops.rd(p), opmode = ops.rd(p + 4);
    if (pllRunning(mode, opmode)) return ops.rd(p + kPllRivianL) == 0x32;
    const bool configured = (mode & 6u) == 6u && !(mode & kPllOutctrl) && !(opmode & 1u) &&
                            ops.rd(p + kPllRivianL) == 0x32 && ops.rd(p + 0x18) == 0 && ops.rd(p + 0x28) == 0 &&
                            ops.rd(p + 0x1c) == 0x12000000 && ops.rd(p + 0x20) == 0x00890263 &&
                            ops.rd(p + 0x24) == 0x1af04237;
    if (!configured) {
      if (mode & 7u) put(p, mode & ~7u, "MCLK PLL0 MODE: assert reset before configure");
      put(p + 0x18, 0, "MCLK PLL0 USER_CTL_U");
      put(p + 0x28, 0, "MCLK PLL0 CONFIG_CTL_U2");
      put(p + 0x1c, 0x12000000, "MCLK PLL0 CONFIG_CTL");
      put(p + 0x20, 0x00890263, "MCLK PLL0 CONFIG_CTL_U");
      put(p + 0x24, 0x1af04237, "MCLK PLL0 CONFIG_CTL_U1");
      put(p + kPllRivianL, 0x32, "MCLK PLL0 L_VAL: 0x32 (960 MHz)");
      put(p + 4, 0, "MCLK PLL0 OPMODE: standby");
      put(p, (ops.rd(p) & ~7u) | 6u, "MCLK PLL0 MODE: RESET_N | BYPASSNL");
      u_.pllConfigured = true;
    }
    u_.pll = true;
    put(p, ops.rd(p) | 4u, "MCLK PLL0 MODE: RESET_N");
    put(p + 4, 1, "MCLK PLL0 OPMODE: run");
    if (!poll(p, kPllLockDet, kPllLockDet, 1500)) return false;
    put(p + kPllRivianUserCtl, ops.rd(p + kPllRivianUserCtl) | 7u, "MCLK PLL0 USER_CTL: outputs on");
    return put(p, ops.rd(p) | kPllOutctrl, "MCLK PLL0 MODE: OUTCTRL");
  }
  void pllOff()
  {
    if (!u_.pll) return;
    const uint64_t p = kMclkCc + kMclkPll;
    put(p, ops.rd(p) & ~kPllOutctrl, "MCLK PLL0 MODE: OUTCTRL off");
    put(p + kPllRivianUserCtl, ops.rd(p + kPllRivianUserCtl) & ~7u, "MCLK PLL0 USER_CTL: outputs off");
    put(p + 4, 0, "MCLK PLL0 OPMODE: standby");
    u_.pll = false;
  }
  bool mclkOn(int step)
  {
    const unsigned n = f_->mclk;
    const uint64_t rcg = kMclkCc + mclkRcg(n);
    const uint32_t cfg = ops.rd(rcg + kRcgCfg);
    u_.mclkWords[0] = cfg;
    u_.mclkWords[1] = ops.rd(rcg + kRcgM);
    u_.mclkWords[2] = ops.rd(rcg + kRcgN);
    u_.mclkWords[3] = ops.rd(rcg + kRcgD);
    u_.mclkRcg = true;
    if (f_->mclkHz == kXoHz) {
      if (!rcgSet(rcg, 0u, false, 0, 0, 0, "MCLK RCG CFG: XO / 1 (19.2 MHz)")) return fail(step, Failure::rcg);
      r_.mclkHz = kXoHz;
    } else {
      if (!pllOn()) return fail(step, Failure::pll);
      // 24 MHz = 960 MHz / 10 x 1/4: source 3, half divider 19, dual-edge M/N with M 1, N 4.
      const uint32_t m = 1, nn = 4, mask = 0xff, nReg = ~(nn - m) & mask, dReg = ~nn & mask;
      if (!rcgSet(rcg, 19u | 3u << 8 | 2u << 12, true, m, nReg, dReg, "MCLK RCG CFG: PLL0 / 10, M/N 1/4 (24 MHz)"))
        return fail(step, Failure::rcg);
      r_.mclkHz = 24000000;
    }
    u_.mclkBranch = true;
    if (!branchOn(kMclkCc + mclkBranch(n), "MCLK branch on")) {
      mclkReport(n, "its branch did not run");
      return fail(step, Failure::branch);
    }
    return true;
  }
  void mclkReport(unsigned n, const char *what)
  {
    const uint64_t rcg = kMclkCc + mclkRcg(n);
    ops.note("mclk%u: %s: branch %08x, rcg cmd %08x cfg %08x; gcc camera xo %08x, mclk-cc ahb %08x; mclk pll0 mode %08x", n, what,
             ops.rd(kMclkCc + mclkBranch(n)), ops.rd(rcg), ops.rd(rcg + kRcgCfg), ops.rd(kGcc + kGccCameraXo), ops.rd(kGcc + kGccMclkAhb),
             ops.rd(kMclkCc + kMclkPll));
  }
  void mclkOff()
  {
    const unsigned n = f_->mclk;
    const uint64_t rcg = kMclkCc + mclkRcg(n);
    if (u_.mclkBranch) branchOff(kMclkCc + mclkBranch(n), "MCLK branch off");
    u_.mclkBranch = false;
    if (u_.mclkRcg) {
      const bool mnd = rcgMode(u_.mclkWords[0]) != 0 || rcgMode(ops.rd(rcg + kRcgCfg)) != 0;
      if (!rcgSet(rcg, u_.mclkWords[0] & kRcgCfgMask, mnd, u_.mclkWords[1], u_.mclkWords[2], u_.mclkWords[3], "MCLK RCG CFG: as found"))
        ++r_.offWarnings;
      u_.mclkRcg = false;
    }
    pllOff();
  }

  // ------------------------------------------------------------------------------------------------------------- CAMCC
  bool titanOn(int step)
  {
    const uint32_t critical[4] = {kCcDrvAhb, kCcDrvXo, kCcGdscClk, kCcSleepClk};
    for (unsigned i = 0; i < 4; ++i) {
      const uint32_t v = ops.rd(kCamCc + critical[i]);
      if ((v & kCbcrEnable) && branchRunning(v)) continue;
      u_.ccCritical[i] = true;
      if (!branchOn(kCamCc + critical[i], "CAMCC critical branch on")) return fail(step, Failure::branch);
    }
    const uint64_t g = kCamCc + kGdscTitanTop;
    const uint32_t v = ops.rd(g);
    if (gdscOn(v) && gdscRequestedOn(v)) return true;
    u_.titan = true;
    u_.titanFound = v;
    const uint32_t init = (v & ~(kGdscHwControl | kGdscSwOverride | kGdscWaitMask)) | kGdscWaitValues;
    if (!put(g, init, "TITAN_TOP GDSCR: wait values, HW control and SW override off")) return fail(step, Failure::allowlist);
    if (!put(g, init & ~kGdscCollapse, "TITAN_TOP GDSCR: out of collapse")) return fail(step, Failure::allowlist);
    if (!poll(g + kGdscCfg, kGdscCfgUpDone, kGdscCfgUpDone, kGdscPollUs) || !gdscOn(ops.rd(g))) return fail(step, Failure::gdsc);
    ops.udelay(1);
    put(g, ops.rd(g) | kGdscRetainFf, "TITAN_TOP GDSCR: RETAIN_FF_ENABLE");
    return true;
  }
  void titanOff()
  {
    const uint64_t g = kCamCc + kGdscTitanTop;
    if (u_.titan) {
      put(g, ops.rd(g) | kGdscCollapse, "TITAN_TOP GDSCR: collapse");
      if (!poll(g + kGdscCfg, kGdscCfgDownDone, kGdscCfgDownDone, kGdscPollUs)) ++r_.offWarnings;
      // Collapsed again: the word as found (its wait values and RETAIN_FF), when it was found collapsed.
      if (u_.titanFound & kGdscCollapse) put(g, u_.titanFound, "TITAN_TOP GDSCR: as found (collapsed)");
      u_.titan = false;
    }
    const uint32_t critical[4] = {kCcDrvAhb, kCcDrvXo, kCcGdscClk, kCcSleepClk};
    for (int i = 3; i >= 0; --i)
      if (u_.ccCritical[i]) {
        branchOff(kCamCc + critical[i], "CAMCC critical branch off (as found)");
        u_.ccCritical[i] = false;
      }
  }
  // The CCI's clocks: the slow AHB source and the selected controller's source on the XO (their reset state; programmed only if
  // found otherwise), the top AHB branch, and that controller's branch. controller < 0: the AHB part only.
  bool cciClocksOn(int step, int controller)
  {
    const uint64_t slow = kCamCc + kCcSlowAhbRcg;
    const uint32_t slowCfg = ops.rd(slow + kRcgCfg);
    if (!rcgIsXoUndivided(slowCfg)) {
      u_.slowAhbRcg = true;
      u_.slowAhbCfg = slowCfg;
      if (!rcgSet(slow, kRcgCfgXo, false, 0, 0, 0, "slow AHB RCG CFG: XO / 1")) return fail(step, Failure::rcg);
    }
    if (controller >= 0) {
      const unsigned c = unsigned(controller & 1);
      const uint32_t rcgOff = c ? kCcCci1Rcg : kCcCci0Rcg;
      const uint64_t cci = kCamCc + rcgOff;
      const uint32_t cciCfg = ops.rd(cci + kRcgCfg);
      if (!rcgIsXoUndivided(cciCfg)) {
        u_.cciRcgChanged[c] = true;
        u_.cciRcgWords[c][0] = cciCfg;
        u_.cciRcgWords[c][1] = ops.rd(cci + kRcgM);
        u_.cciRcgWords[c][2] = ops.rd(cci + kRcgN);
        u_.cciRcgWords[c][3] = ops.rd(cci + kRcgD);
        if (!rcgSet(cci, kRcgCfgXo, false, 0, 0, 0, c ? "CCI1 RCG CFG: XO / 1 (19.2 MHz)" : "CCI0 RCG CFG: XO / 1 (19.2 MHz)"))
          return fail(step, Failure::rcg);
      }
    }
    const uint32_t top = ops.rd(kCamCc + kCcCamTopAhb);
    if (!((top & kCbcrEnable) && branchRunning(top))) {
      u_.topAhb = true;
      if (!branchOn(kCamCc + kCcCamTopAhb, "camera top AHB branch on")) return fail(step, Failure::branch);
    }
    if (controller >= 0) {
      const unsigned c = unsigned(controller & 1);
      const uint32_t off = c ? kCcCci1 : kCcCci0, v = ops.rd(kCamCc + off);
      if (!((v & kCbcrEnable) && branchRunning(v))) {
        u_.cciBranch[c] = true;
        if (!branchOn(kCamCc + off, c ? "CCI1 branch on" : "CCI0 branch on")) return fail(step, Failure::branch);
      }
    }
    return true;
  }
  void cciClocksOff()
  {
    for (int c = 1; c >= 0; --c) {
      if (u_.cciBranch[c]) branchOff(kCamCc + (c ? kCcCci1 : kCcCci0), c ? "CCI1 branch off" : "CCI0 branch off");
      if (u_.cciRcgChanged[c])
        rcgSet(kCamCc + (c ? kCcCci1Rcg : kCcCci0Rcg), u_.cciRcgWords[c][0] & kRcgCfgMask, rcgMode(u_.cciRcgWords[c][0]) != 0,
               u_.cciRcgWords[c][1], u_.cciRcgWords[c][2], u_.cciRcgWords[c][3], c ? "CCI1 RCG CFG: as found" : "CCI0 RCG CFG: as found");
      u_.cciBranch[c] = u_.cciRcgChanged[c] = false;
    }
    if (u_.topAhb) branchOff(kCamCc + kCcCamTopAhb, "camera top AHB branch off");
    if (u_.slowAhbRcg) rcgSet(kCamCc + kCcSlowAhbRcg, u_.slowAhbCfg & kRcgCfgMask, false, 0, 0, 0, "slow AHB RCG CFG: as found");
    u_.topAhb = u_.slowAhbRcg = false;
  }

  // -------------------------------------------------------------------------------------------------------------- bus
  static uint32_t cciRd(void *c, uint32_t off) { return static_cast<Session *>(c)->ops.rd(static_cast<Session *>(c)->cciBase_ + off); }
  // The CCI's register stores: logged, except during level 3's table writes (counted: several hundred transfers)
  static void cciWr(void *c, uint32_t off, uint32_t v, const char *what)
  {
    Session *s = static_cast<Session *>(c);
    const uint64_t pa = s->cciBase_ + off;
    if (s->quietBus_) s->putQuiet(pa, v);
    else s->put(pa, v, what);
  }
  static void cciDelay(void *c, unsigned us) { static_cast<Session *>(c)->ops.udelay(us); }
  unsigned sdaPin() const { return board_->sdaPin; }
  unsigned sclPin() const { return board_->sclPin; }
  void line(unsigned pin, bool release)
  {
    const uint64_t cfg = tlmmCfg(kPins[pin].gpio);
    const uint32_t v = ops.rd(cfg);
    putQuiet(cfg, release ? v & ~kTlmmOe : v | kTlmmOe);
  }
  static void sdaLine(void *c, bool release) { static_cast<Session *>(c)->line(static_cast<Session *>(c)->sdaPin(), release); }
  static void sclLine(void *c, bool release) { static_cast<Session *>(c)->line(static_cast<Session *>(c)->sclPin(), release); }
  static bool sdaRead(void *c)
  {
    Session *s = static_cast<Session *>(c);
    return s->ops.rd(tlmmIo(kPins[s->sdaPin()].gpio)) & kTlmmIn;
  }
  static bool sclRead(void *c)
  {
    Session *s = static_cast<Session *>(c);
    return s->ops.rd(tlmmIo(kPins[s->sclPin()].gpio)) & kTlmmIn;
  }
  static void lineDelay(void *c, unsigned us) { static_cast<Session *>(c)->ops.udelay(us); }

  bool busUp(int step)
  {
    if (cciEnabled()) {
      const unsigned c = cciController();
      const uint64_t base = c ? kCci1 : kCci0;
      if (!titanOn(step) || !cciClocksOn(step, int(c))) return false;
      if (!pinFunc(board_->sdaPin, "CCI SDA: cci_i2c_sda, 2 mA, pull-up") ||
          !pinFunc(board_->sclPin, "CCI SCL: cci_i2c_scl, 2 mA, pull-up"))
        return fail(step, Failure::allowlist);
      u_.cciIrqMask = ops.rd(base + kCciIrqMask);
      u_.cciUp = true;
      cciBase_ = base;
      cci_ = CciMaster(CciIo{this, cciRd, cciWr, cciDelay}, board_->cciMaster);
      const CciResult rc = cci_.init(opt.cciKhz == 100 ? kCciXo100k : kCciXo400k);
      r_.cciVersion = cci_.version;
      r_.cci = rc;
      if (rc != CciResult::ok) return fail(step, Failure::cci);
      return true;
    }
    if (opt.camss && (!titanOn(step) || !cciClocksOn(step, -1))) return false;   // level 3: CAMSS without CCI
    if (!pinOpenDrain(sdaPin(), "I2C SDA: GPIO, open drain (released)") || !pinOpenDrain(sclPin(), "I2C SCL: GPIO, open drain (released)"))
      return fail(step, Failure::allowlist);
    bit_.configure(LineIo{this, sdaLine, sclLine, sdaRead, sclRead, lineDelay}, opt.bitHalfUs, 20000);
    return true;
  }
  void busDown()
  {
    if (u_.cciUp) {
      cci_.quiesce(u_.cciIrqMask);
      u_.cciUp = false;
    }
    pinRestore(sdaPin());
    pinRestore(sclPin());
    cciClocksOff();   // each part only when it was ours
    titanOff();
  }

  // ------------------------------------------------------------------------------------------------------------ the run
  bool bringUp(const Loader &loader, const Pmic &pmic, const SurveyOptions &so, Survey &s)
  {
    const bool camcc = cciEnabled() || opt.camss;   // this path touches CAMCC
    ops.step(kStepGcc, camcc ? (opt.votes ? "CAMCC's domains (MXC, MMCX: shared votes); GCC: camera AHB, camera XO, MCLK controller AHB (on where off)"
                                          : "GCC: camera AHB, camera XO, MCLK controller AHB (on where off)")
                             : "GCC: camera XO, MCLK controller AHB (on where off)");
    if (camcc && opt.votes) {
      if (ops.mmRails(true)) return fail(kStepGcc, Failure::votes);
      u_.votes = true;
      r_.voted = true;
    }
    if (camcc && !gccBranchOn(0, kGccCameraAhb, "GCC camera AHB on")) return fail(kStepGcc, Failure::gcc);
    // GCC's camera XO on every path (Linux keeps it on from GCC's probe): the camera clock controllers' XO (inferred for the MCLK
    // controller: c2r's MCLK1 ran from the XO with it on, c2f's MCLK4 did not with it off, their RCG and branch words alike).
    if (!gccBranchOn(1, kGccCameraXo, "GCC camera XO on")) return fail(kStepGcc, Failure::gcc);
    if (!gccBranchOn(2, kGccMclkAhb, "GCC MCLK controller AHB on")) return fail(kStepGcc, Failure::gcc);
    if (stopHere(kStepGcc)) return false;
    ops.step(kStepResurvey, "the survey again, with the controllers' AHB running");
    survey(loader, pmic, so, s);   // in place (a Survey is 1.8 KiB)
    found_ = s;
    ops.surveyed(s);   // the controllers as step 201 made them readable (logged: c1 could not read them)
    checkpoint(kStepResurvey);
    ops.step(kStepRefusals, "level 2's checks");
    BusChoice bus;
    bus.rearCci = opt.rearCci;
    bus.blind = opt.blind;
    if (const char *why = sensorRefusal(s, r_.which, bus)) {
      r_.why = why;
      return fail(kStepRefusals, Failure::refused);
    }
    if (stopHere(kStepRefusals)) return false;
    // The bus first, as in Linux (the controller and its pins are up from its probe, before any sensor is powered).
    ops.step(kStepBus, cciEnabled() ? (cciController() ? "the bus: TITAN_TOP, CCI1's clocks from the XO, its pins, the controller"
                                                         : "the bus: TITAN_TOP, CCI0's clocks from the XO, its pins, the controller")
                                    : "the bus: software I2C pins (GPIO, released)");
    if (!busUp(kStepBus)) return false;
    if (stopHere(kStepBus)) return false;
    const unsigned mclkPin = board_->mclkPin;
    if (!pinFunc(mclkPin, "MCLK pin")) return fail(kStepPins, Failure::allowlist);
    if (stopHere(kStepPins)) return false;
    new (sensorStorage_) erhaicamera::SmartSens<Adapter>(adapter_, *board_, which_);
    sensorConstructed_ = true;
    if (!device().powerOn()) return fail(kStepId, r_.id && r_.id != f_->idValue ? Failure::idMismatch : Failure::idRead);
    r_.idOk = true;
    if (opt.holdMs) ops.msleep(opt.holdMs);
    return !stopHere(kStepId);
  }

  void powerDown()
  {
    ops.step(kStepDown, "power down (reverse order, only what this level changed)");
    if (sensorConstructed_) {
      if (!device().powerOff()) ++r_.offWarnings;
      device().~SmartSens();
      sensorConstructed_ = false;
    }
    busDown();
    pinRestore(board_->mclkPin);
    if (board_->resetPin != erhaicamera::kNoPin) pinRestore(board_->resetPin);
    gccBranchOff(2, kGccMclkAhb, "GCC MCLK controller AHB off (as found)");
    gccBranchOff(1, kGccCameraXo, "GCC camera XO off (as found)");
    gccBranchOff(0, kGccCameraAhb, "GCC camera AHB off (as found)");
    if (u_.votes) {   // CAMCC's domains last, as Linux's runtime suspend drops them after the clocks
      if (ops.mmRails(false)) ++r_.offWarnings;
      else u_.votes = false;
    }
    bool clean = true;
    for (bool b : u_.rail) clean = clean && !b;
    for (bool b : u_.pin) clean = clean && !b;
    clean = clean && !u_.titan && !u_.mclkBranch && !u_.pll && !u_.cciUp && !u_.votes &&
            !u_.cciBranch[0] && !u_.cciBranch[1] && !u_.cciRcgChanged[0] && !u_.cciRcgChanged[1];
    r_.cleanOff = clean && !r_.offWarnings;
    checkpoint(kStepDown);
  }

  struct Adapter {
    Session *session;
    bool vote(erhaicamera::Rail rail, bool on) {
      auto &s = *session;
      const auto &b = *s.board_;
      if (rail == erhaicamera::Rail::avdd && b.vanaPpid)
        return s.ops.pmicGpio(b.vanaPpid, on) && (!on || !s.stopHere(kStepRails));
      unsigned i = erhaicamera::kNoRail;
      switch (rail) {
      case erhaicamera::Rail::dovdd: i = b.railDovdd; break;
      case erhaicamera::Rail::dvdd: i = b.railDvdd; break;
      case erhaicamera::Rail::avdd: i = b.railAvdd; break;
      case erhaicamera::Rail::vaf: i = b.railVaf; break;
      case erhaicamera::Rail::custom1: i = b.railCustom1; break;
      case erhaicamera::Rail::custom2: i = b.railCustom2; break;
      case erhaicamera::Rail::phy09: i = b.railPhy09; break;
      case erhaicamera::Rail::phy12: i = b.railPhy12; break;
      default: return false;
      }
      if (i == erhaicamera::kNoRail) return false;
      if (on) {
        const int step = rail == erhaicamera::Rail::dovdd ? kStepRailFirst :
            rail == erhaicamera::Rail::dvdd ? kStepAvdd : kStepRails;
        if (!s.railOn(i, step)) return false;
        return sharedRail(i) || !s.stopHere(step);
      }
      unsigned before = s.r_.offWarnings; s.railOff(i); return s.r_.offWarnings == before;
    }
    bool reset(const erhaicamera::BoardSensor &b, bool high) {
      auto &s = *session;
      bool ok;
      if (b.resetPpid) {
        ok = s.ops.pmicGpio(b.resetPpid, high);
      } else if (b.resetPin != erhaicamera::kNoPin) {
        ok = !s.u_.pin[b.resetPin] ? s.pinOut(b.resetPin, high, "reset") : s.pinLevel(b.resetPin, high, "reset");
      } else {
        ok = false;
      }
      return ok && (!high || !s.stopHere(kStepReset));
    }
    bool mclk(unsigned, unsigned, bool on) {
      auto &s=*session;
      if (on) return s.mclkOn(kStepMclk) && !s.stopHere(kStepMclk);
      unsigned before=s.r_.offWarnings; s.mclkOff(); return s.r_.offWarnings==before;
    }
    void delay(unsigned us) { session->ops.udelay(us); }
    bool read(unsigned address, unsigned reg, unsigned bytes, uint32_t &value) {
      auto &s=*session; uint8_t data[4]={}; bool ok;
      if (s.viaCci()) ok=(s.r_.cci=s.cci_.readReg(address, reg, 2, data, bytes))==CciResult::ok;
      else { const uint8_t a[]={uint8_t(reg>>8),uint8_t(reg)};
        ok=(s.r_.i2c=s.bit_.writeRead(address,a,2,data,bytes))==I2c::ok; }
      value=0; for (unsigned i=0;i<bytes;++i) value=(value<<8)|data[i];
      s.r_.id=uint16_t(value); ++s.r_.tries; return ok;
    }
    bool write(unsigned, unsigned reg, unsigned bytes, unsigned value) { return session->sensorWrite(reg,bytes,value); }
    bool page(const erhaicamera::BoardSensor &, unsigned reg, unsigned bytes, unsigned value) {
      return session->rawWrite(reg, bytes, value);
    }
  } adapter_{this};
  alignas(erhaicamera::SmartSens<Adapter>) unsigned char sensorStorage_[sizeof(erhaicamera::SmartSens<Adapter>)];
  bool sensorConstructed_ = false;
  erhaicamera::SmartSens<Adapter> &device() { return *reinterpret_cast<erhaicamera::SmartSens<Adapter> *>(sensorStorage_); }
  SensorResult r_;
  Undo u_;
  Survey found_;
  Sensor which_ = Sensor::rear;
  const erhaicamera::BoardSensor *board_ = &kSensorBoards[0];
  bool rear_ = true;
  bool quietBus_ = false;
  const SensorFacts *f_ = &kSensors[0];
  uint64_t cciBase_ = kCci0;
  CciMaster cci_{CciIo{}};
  BitI2c bit_;
};

}  // namespace sm8750camera
