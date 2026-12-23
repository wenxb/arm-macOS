// SPDX-License-Identifier: BSD-2-Clause-Patent
// VCM autofocus actuator control over CCI (AK7316 on rear/tele, DW9768/GT9764 on ultrawide).
// Register tables and DAC bit shifts match OnePlus 13 stock sensormodule binaries:
//   - dodgemain.bin:        AK7316, CCI0 M1, 7-bit 0x0c (8-bit 0x18), 10-bit DAC << 6 at reg 0x00..0x01
//   - dodgetele2_MP.bin:    AK7316, CCI1 M0, 7-bit 0x2d (8-bit 0x5a), 10-bit DAC << 6 at reg 0x00..0x01
//   - dodgeultrawideL.bin:  DW9768, CCI0 M0, 7-bit 0x0c (8-bit 0x18), 10-bit DAC << 0 at reg 0x03..0x04
//   - dodgefront.bin:       IMX615 fixed focus (no actuator)
#pragma once
#include <stdint.h>
#include "CameraHw.h"
#include "Sm8750CameraABI.h"

namespace sm8750camera {

enum class ActuatorKind : uint8_t { none = 0, ak7316, dw9768 };

struct ActuatorProfile {
  ActuatorKind kind = ActuatorKind::none;
  const char *chip = "none";
  uint8_t address = 0;       // 7-bit I2C slave address on sensor's CCI master
  uint16_t initDac = 0;      // starting DAC after init
  uint16_t parkDac = 0;      // rest DAC before standby/power-down
  uint16_t scanMin = 0;      // lower CDAF search bound (0..1023)
  uint16_t scanMax = 0;      // upper CDAF search bound (0..1023)
  uint32_t settleUs = 20000; // mechanical settling time after a DAC step
};

constexpr ActuatorProfile actuatorProfile(Sensor s)
{
  switch (s) {
  case Sensor::rear:
    return {ActuatorKind::ak7316, "AK7316", 0x0cu, 512u, 512u, 0u, 1023u, 20000u};
  case Sensor::ultrawide:
    return {ActuatorKind::dw9768, "DW9768", 0x0cu, 313u, 224u, 0u, 1023u, 25000u};
  case Sensor::tele:
    return {ActuatorKind::ak7316, "AK7316", 0x2du, 512u, 512u, 0u, 1023u, 20000u};
  case Sensor::front:
    return {};
  }
  return {};
}

// Encodes a 10-bit DAC position (0..1023) into the 3-byte register write payload.
inline bool encodeActuatorMove(ActuatorKind kind, uint16_t dac, uint8_t out[3])
{
  if (dac > kSm8750CameraFocusMax) dac = kSm8750CameraFocusMax;
  switch (kind) {
  case ActuatorKind::ak7316:
    out[0] = 0x00u;
    out[1] = uint8_t((dac >> 2) & 0xffu);
    out[2] = uint8_t((dac & 0x03u) << 6);
    return true;
  case ActuatorKind::dw9768:
    out[0] = 0x03u;
    out[1] = uint8_t((dac >> 8) & 0x03u);
    out[2] = uint8_t(dac & 0xffu);
    return true;
  case ActuatorKind::none:
    return false;
  }
  return false;
}

class CameraActuator {
 public:
  struct RegStep {
    uint8_t reg, val;
    uint16_t delayUs;
  };

  bool available() const { return profile_.kind != ActuatorKind::none; }
  bool ready() const { return ready_ && !failed_; }
  bool failed() const { return failed_; }
  uint32_t position() const { return ready_ ? uint32_t(position_) : uint32_t(kSm8750CameraFocusUnknown); }
  const ActuatorProfile &profile() const { return profile_; }
  unsigned moves() const { return moves_; }
  unsigned errors() const { return errors_; }
  uint64_t lastMoveUs() const { return lastMoveUs_; }

  void reset() { *this = CameraActuator{}; }

  template <class SessionT, class OpsT>
  bool init(SessionT &session, OpsT &ops, Sensor which)
  {
    reset();
    profile_ = actuatorProfile(which);
    if (profile_.kind == ActuatorKind::none) return false;

    static constexpr RegStep kAk7316Init[] = {
      {0x02, 0x40, 2800},
      {0xae, 0x3b, 100},
      {0x09, 0x00, 100},
      {0xae, 0x00, 50},
      {0x00, 0x80, 50},
      {0x01, 0x00, 50},
      {0x02, 0x00, 50},
    };
    static constexpr RegStep kDw9768Init[] = {
      {0x02, 0x00, 1000},
      {0x02, 0x02, 100},
      {0x06, 0x40, 100},
      {0x07, 0x63, 100},
      {0x08, 0x01, 1000},
    };

    const RegStep *seq = profile_.kind == ActuatorKind::ak7316 ? kAk7316Init : kDw9768Init;
    const unsigned count = profile_.kind == ActuatorKind::ak7316
                               ? unsigned(sizeof kAk7316Init / sizeof kAk7316Init[0])
                               : unsigned(sizeof kDw9768Init / sizeof kDw9768Init[0]);
    for (unsigned i = 0; i < count; ++i) {
      const uint8_t b[2] = {seq[i].reg, seq[i].val};
      if (!session.actuatorWrite(profile_.address, b, 2)) {
        failed_ = true;
        ++errors_;
        ops.note("af: %s init write %u/%u failed (addr=%#x reg=%#x cci=%s)", profile_.chip, i + 1, count,
                 profile_.address, seq[i].reg, cciName(session.result().cci));
        return false;
      }
      if (seq[i].delayUs) ops.udelay(seq[i].delayUs);
    }

    if (profile_.kind == ActuatorKind::dw9768) {
      uint8_t mv[3] = {};
      encodeActuatorMove(profile_.kind, profile_.initDac, mv);
      if (!session.actuatorWrite(profile_.address, mv, 3)) {
        failed_ = true;
        ++errors_;
        ops.note("af: %s initial DAC %u write failed (cci=%s)", profile_.chip, profile_.initDac,
                 cciName(session.result().cci));
        return false;
      }
      ops.udelay(1000);
    }

    position_ = profile_.initDac;
    ready_ = true;
    lastMoveUs_ = ops.nowUs();
    ops.note("af: %s ready addr=%#x initDac=%u scan=%u..%u settleUs=%u", profile_.chip, profile_.address,
             position_, profile_.scanMin, profile_.scanMax, profile_.settleUs);
    return true;
  }

  template <class SessionT, class OpsT>
  bool move(SessionT &session, OpsT &ops, uint16_t dac)
  {
    if (!ready_ || failed_) return false;
    if (dac > kSm8750CameraFocusMax) dac = kSm8750CameraFocusMax;
    if (dac == position_) return true;
    uint8_t b[3] = {};
    if (!encodeActuatorMove(profile_.kind, dac, b)) return false;
    if (!session.actuatorWrite(profile_.address, b, 3)) {
      failed_ = true;
      ++errors_;
      ops.note("af: %s move to %u failed (addr=%#x cci=%s)", profile_.chip, dac, profile_.address,
               cciName(session.result().cci));
      return false;
    }
    position_ = dac;
    ++moves_;
    lastMoveUs_ = ops.nowUs();
    return true;
  }

  template <class SessionT, class OpsT>
  void park(SessionT &session, OpsT &ops)
  {
    if (!ready_) return;
    if (!failed_) {
      // Ramp gently toward parkDac before entering standby/power-down so the lens does not click.
      const uint16_t step = profile_.kind == ActuatorKind::ak7316 ? 128u : 64u;
      for (unsigned i = 0; i < 16 && position_ != profile_.parkDac && !failed_; ++i) {
        uint16_t next = profile_.parkDac;
        if (position_ > profile_.parkDac + step) next = uint16_t(position_ - step);
        else if (profile_.parkDac > position_ + step) next = uint16_t(position_ + step);
        if (!move(session, ops, next)) break;
        ops.udelay(4000);
      }
      if (!failed_) {
        if (profile_.kind == ActuatorKind::ak7316) {
          const uint8_t standby[2] = {0x02u, 0x20u};
          (void)session.actuatorWrite(profile_.address, standby, 2);
          ops.udelay(200);
        } else if (profile_.kind == ActuatorKind::dw9768) {
          uint8_t parkPos[3] = {};
          encodeActuatorMove(profile_.kind, profile_.parkDac, parkPos);
          (void)session.actuatorWrite(profile_.address, parkPos, 3);
          ops.udelay(100);
          const uint8_t pd[2] = {0x02u, 0x01u};
          (void)session.actuatorWrite(profile_.address, pd, 2);
          ops.udelay(100);
        }
      }
    }
    ready_ = false;
  }

 private:
  ActuatorProfile profile_;
  bool ready_ = false;
  bool failed_ = false;
  uint16_t position_ = 0;
  unsigned moves_ = 0;
  unsigned errors_ = 0;
  uint64_t lastMoveUs_ = 0;
};

}  // namespace sm8750camera
