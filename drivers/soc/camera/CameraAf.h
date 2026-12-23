// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro (CameraAf.h) adapted for SM8750 RAW10 Bayer frames.
// Pure integer contrast-detection autofocus (CDAF) + continuous autofocus (CAF) state machine.
// Computes normalized same-color green horizontal + vertical gradient energy on a configurable ROI
// in MIPI-packed RAW10 buffers, then drives the lens via coarse hill-climb, quarter-step refinement,
// parabolic vertex interpolation, verification, and hysteresis-backed continuous scene watching.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "Sm8750CameraABI.h"

namespace sm8750camera {
namespace af {

// Linear 10-bit RAW above black: black10 = 64, saturated10 = 1008.
// Mean of 4 in 10-bit linear RAW corresponds to ~1.0 in RAW8 (~20 in sRGB gamma-encoded luma),
// allowing CDAF to focus reliably on smaller-aperture ultrawide/tele lenses in dim indoor light.
constexpr uint32_t kRawBlack10 = 64;
constexpr uint32_t kRawSat10 = 1008;
constexpr uint32_t kDarkMean = 4;
constexpr int kNone = -1;

// Normalized multi-scale green-channel gradient energy (x 2^24) over a 1/3 x 1/3 ROI centered at
// (roiX, roiY) in [0..1000] within a MIPI-packed RAW10 frame.
// Unpacks full 10-bit same-color green pixels from the already-fetched 5-byte MIPI group (noise deadzone |d| <= 3).
// Returns 0 when the frame is too small or too dark to judge.
inline uint32_t raw10Sharpness(const uint8_t *buf, uint32_t stride, uint32_t width, uint32_t height,
                               uint32_t bayer, uint32_t roiX = 500, uint32_t roiY = 500,
                               uint32_t *meanOut = nullptr)
{
  if (meanOut) *meanOut = 0;
  const uint32_t bpl = (width / 4u) * 5u;
  if (!buf || width < 128 || height < 96 || (width & 3u) || stride < bpl) return 0;

  if (roiX > 1000u) roiX = 1000u;
  if (roiY > 1000u) roiY = 1000u;

  const uint32_t bw = (width / 3u) & ~7u;
  const uint32_t bh = (height / 3u) & ~7u;
  if (bw < 32 || bh < 32) return 0;

  const uint32_t cx = uint32_t((uint64_t(width) * roiX) / 1000u);
  const uint32_t cy = uint32_t((uint64_t(height) * roiY) / 1000u);
  uint32_t x0 = cx > bw / 2u ? cx - bw / 2u : 0u;
  if (x0 + bw + 8u > width) x0 = width - bw - 8u;
  x0 &= ~3u;  // 4-pixel MIPI RAW10 group alignment
  const uint32_t x1 = x0 + bw;

  uint32_t y0 = cy > bh / 2u ? cy - bh / 2u : 0u;
  if (y0 + bh + 8u > height) y0 = height - bh - 8u;
  y0 &= ~1u;  // even row alignment so green column parity is constant
  const uint32_t y1 = y0 + bh;

  // On even rows: GRBG/GBRG have green at pixel offsets 0 & 2; RGGB/BGGR have green at 1 & 3.
  const unsigned goff = (bayer == kSm8750CameraGRBG || bayer == kSm8750CameraGBRG) ? 0u : 1u;

  uint64_t grad = 0, luma = 0, n = 0;
  for (uint32_t y = y0; y < y1; y += 8u) {
    const uint8_t *row = buf + size_t(y) * stride;
    const uint8_t *row2 = buf + size_t(y + 2u) * stride;
    const uint8_t *row4 = buf + size_t(y + 4u) * stride;
    for (uint32_t x = x0; x < x1; x += 8u) {
      const size_t gOff = size_t(x / 4u) * 5u;
      const uint8_t *g = row + gOff;
      const uint8_t *gNext = g + 5;
      const uint8_t *gDown2 = row2 + gOff;
      const uint8_t *gDown4 = row4 + gOff;

      const uint32_t ra = (uint32_t(g[goff]) << 2) | ((g[4] >> (2u * goff)) & 3u);
      const uint32_t rb = (uint32_t(g[goff + 2u]) << 2) | ((g[4] >> (2u * (goff + 2u))) & 3u);
      const uint32_t rc = (uint32_t(gNext[goff]) << 2) | ((gNext[4] >> (2u * goff)) & 3u);
      const uint32_t rd2 = (uint32_t(gDown2[goff]) << 2) | ((gDown2[4] >> (2u * goff)) & 3u);
      const uint32_t rd4 = (uint32_t(gDown4[goff]) << 2) | ((gDown4[4] >> (2u * goff)) & 3u);

      const int a = ra > kRawBlack10 ? int(ra - kRawBlack10) : 0;
      luma += uint64_t(a);
      ++n;

      if (ra >= kRawSat10) continue;
      if (rb < kRawSat10) {
        const int b = rb > kRawBlack10 ? int(rb - kRawBlack10) : 0;
        const int d2 = b - a;
        if (d2 > 2 || d2 < -2) grad += 2ull * uint64_t(d2 * d2);
      }
      if (rc < kRawSat10) {
        const int c = rc > kRawBlack10 ? int(rc - kRawBlack10) : 0;
        const int d4 = c - a;
        if (d4 > 2 || d4 < -2) grad += uint64_t(d4 * d4);
      }
      if (rd2 < kRawSat10) {
        const int d = rd2 > kRawBlack10 ? int(rd2 - kRawBlack10) : 0;
        const int dv2 = d - a;
        if (dv2 > 2 || dv2 < -2) grad += 2ull * uint64_t(dv2 * dv2);
      }
      if (rd4 < kRawSat10) {
        const int d = rd4 > kRawBlack10 ? int(rd4 - kRawBlack10) : 0;
        const int dv4 = d - a;
        if (dv4 > 2 || dv4 < -2) grad += uint64_t(dv4 * dv4);
      }
    }
  }

  const uint64_t mean = n ? luma / n : 0;
  if (meanOut) *meanOut = uint32_t(mean);
  if (mean < kDarkMean) return 0;
  const uint64_t s = (grad * 65536ull / n) * 256ull / (mean * mean);
  return s > 0xffffffffull ? 0xffffffffu : uint32_t(s);
}

// Exposure-compensated scene luminance from linear RAW8 mean and exposure * gain product.
inline uint32_t sceneLuminance(uint32_t rawMean8, uint32_t exposure, uint32_t gain)
{
  const uint64_t ev = uint64_t(exposure) * uint64_t(gain);
  if (rawMean8 < kDarkMean || !ev) return 0;
  const uint64_t scaled = (uint64_t(rawMean8) * 100000000000ull) / ev;
  if (!scaled) return 1;
  return scaled > 0xffffffffull ? 0xffffffffu : uint32_t(scaled);
}

struct Sample {
  uint32_t sharp = 0;
  uint32_t luma = 0;           // exposure-compensated scene luminance; 0 = unknown
  bool valid = true;           // false when too dark to judge
  bool exposureMoving = false; // true while AE is changing/settling
};

class Continuous {
 public:
  enum State : uint8_t { off, wait, scan, fine, verify, locked, held, local, changed };
  enum Kind : uint8_t { kindNone, kindFull, kindLocal };
  enum Reason : uint8_t { reasonNone, reasonSharp, reasonLuma, reasonBoth, reasonDark, reasonEnable };

  static constexpr unsigned kHist = 48;
  static constexpr unsigned kSteps = 18;
  static constexpr unsigned kHoldoff = 15;
  static constexpr unsigned kEnter = 4;
  static constexpr unsigned kStable = 8;
  static constexpr unsigned kChangedMax = 45;
  static constexpr unsigned kExposureHoldMax = 45;
  static constexpr unsigned kQuiet = 600;
  static constexpr unsigned kPersist = 90;
  static constexpr unsigned kLocalMax = 10;
  static constexpr int kSameCodes = 20;
  static constexpr uint32_t kSharpFloor = 8192;
  static constexpr unsigned kBackoffMax = 2;

  State state = off;
  Kind kind = kindNone;
  Reason reason = reasonNone;
  unsigned scans = 0, locks = 0, relocks = 0;
  unsigned fulls = 0, locals = 0, escalations = 0;
  unsigned changes = 0, recoveries = 0;
  unsigned exposureHeld = 0;
  unsigned futile = 0;
  unsigned samples = 0;
  int lockPos = kNone;
  uint32_t lockSharp = 0, lockLuma = 0, best = 0, floor = 0;
  uint32_t lastSharp = 0, lastLuma = 0, filteredSharp = 0, filteredLuma = 0;
  bool flat = false;
  bool continuous = true;

  void begin(int minPos, int maxPos)
  {
    *this = Continuous{};
    min_ = minPos;
    max_ = maxPos > minPos ? maxPos : minPos + 1;
    localStep_ = (max_ - min_) / 28;
    if (localStep_ < 16) localStep_ = 16;
    state = wait;
  }
  void end() { state = off; }
  void hold() { if (state != off) state = held; }
  void restart() { if (state != off) state = wait; }
  bool searching() const { return state == scan || state == fine || state == verify || state == local; }
  bool waiting() const { return state == wait; }
  unsigned backoff() const { return futile < kBackoffMax ? futile : kBackoffMax; }

  void setContinuous(bool on)
  {
    if (on == continuous) return;
    continuous = on;
    if (!on && state == changed) {
      state = locked;
      disturbed_ = 0;
    } else if (on && state == locked) {
      enterChanged(reasonEnable);
    }
  }

  static const char *name(State s)
  {
    static const char *const names[] = {"off", "wait", "scan", "fine", "verify", "locked", "held", "local", "changed"};
    return s <= changed ? names[s] : "?";
  }

  uint32_t abiState() const
  {
    switch (state) {
    case off: return kSm8750CameraFocusStateOff;
    case wait:
    case scan:
    case fine:
    case verify:
    case local: return kSm8750CameraFocusStateSearching;
    case locked:
    case changed: return kSm8750CameraFocusStateLocked;
    case held: return kSm8750CameraFocusStateManual;
    }
    return kSm8750CameraFocusStateOff;
  }

  int feed(uint32_t sh, int pos)
  {
    Sample s;
    s.sharp = sh;
    return feed(s, pos);
  }

  int feed(const Sample &s, int pos)
  {
    lastSharp = s.sharp;
    lastLuma = s.luma;
    switch (state) {
    case off:
    case held:
      return kNone;
    case locked:
    case changed:
      if (!watch(s, pos)) return kNone;
      if (state == scan && seekStart_ && pos != sweepStart_) return sweepStart_;
      break;
    case verify:
      if (uint64_t(s.sharp) * 100 < uint64_t(best) * 85 && pos != bestPos_) return bestPos_;
      lockAt(s, pos);
      return kNone;
    case wait:
      fromChange_ = false;
      startFull(pos);
      if (seekStart_ && pos != sweepStart_) return sweepStart_;
      break;
    case scan:
    case fine:
    case local:
      break;
    }
    seekStart_ = false;
    record(s.sharp, pos);
    return state == local ? stepLocal(s.sharp, pos) : stepFull(pos);
  }

  unsigned histCount() const { return n_; }
  int histPos(unsigned i) const { return histPos_[i]; }
  uint32_t histVal(unsigned i) const { return histVal_[i]; }

 private:
  int min_ = 0, max_ = 1023, localStep_ = 32;
  int step_ = 1, dir_ = 1, origin_ = 0, bestPos_ = 0, sweepStart_ = 0;
  unsigned drops_ = 0, n_ = 0, fineStage_ = 0;
  bool seekStart_ = false, haveBest_ = false, haveFloor_ = false;
  int fine_[2] = {kNone, kNone};
  int histPos_[kHist] = {};
  uint32_t histVal_[kHist] = {};
  unsigned age_ = 0, disturbed_ = 0, stable_ = 0, waited_ = 0, exposureRun_ = 0, quiet_ = 0, persist_ = 0;
  Reason pending_ = reasonNone;
  bool fromChange_ = false;
  int prevLockPos_ = kNone;
  unsigned phase_ = 0, plateau_ = 0;
  uint32_t originVal_ = 0, prevLockSharp_ = 0;
  bool prevFlat_ = false;

  int clamp(int pos) const { return pos < min_ ? min_ : pos > max_ ? max_ : pos; }
  static int moveTo(int next, int pos) { return next == pos ? kNone : next; }
  static uint32_t atLeast(uint32_t v) { return v < kSharpFloor ? kSharpFloor : v; }
  static bool inBand(uint32_t v, uint32_t ref, uint32_t lo, uint32_t hi)
  {
    return uint64_t(v) * 100 >= uint64_t(ref) * lo && uint64_t(v) * 100 <= uint64_t(ref) * hi;
  }
  static bool near(uint32_t v, uint32_t ref, uint32_t percent)
  {
    const uint64_t d = v > ref ? v - ref : ref - v;
    return d * 100 <= uint64_t(ref) * percent;
  }
  static uint32_t ema(uint32_t f, uint32_t v) { return uint32_t(int64_t(f) + (int64_t(v) - int64_t(f)) / 4); }
  void filter(const Sample &s)
  {
    filteredSharp = ema(filteredSharp, s.sharp);
    filteredLuma = !s.luma ? 0 : filteredLuma ? ema(filteredLuma, s.luma) : s.luma;
  }

  void enterChanged(Reason r, const Sample *s = nullptr)
  {
    if (s && s->valid) {
      filteredSharp = s->sharp;
      filteredLuma = s->luma;
    }
    state = changed;
    reason = r;
    pending_ = reasonNone;
    ++changes;
    stable_ = waited_ = disturbed_ = quiet_ = persist_ = 0;
  }

  bool watch(const Sample &s, int pos)
  {
    if (!continuous) return false;
    if (s.exposureMoving && exposureRun_ < kExposureHoldMax) {
      ++exposureRun_;
      ++exposureHeld;
      stable_ = 0;
      return false;
    }
    if (!s.exposureMoving) exposureRun_ = 0;
    if (state == locked) {
      if (s.valid) filter(s);
      if (age_ < kHoldoff) {
        if (++age_ == kHoldoff && s.valid) {
          lockSharp = filteredSharp;
          lockLuma = filteredLuma;
        }
        return false;
      }
      const Reason narrow = s.valid ? departure(0) : reasonDark, r = s.valid ? departure(backoff()) : reasonDark;
      quiet_ = narrow == reasonNone ? quiet_ + 1 : 0;
      if (quiet_ >= kQuiet) futile = 0;
      persist_ = narrow != reasonNone && r == reasonNone ? persist_ + 1 : 0;
      if (r != reasonNone) pending_ = r;
      disturbed_ = r != reasonNone ? disturbed_ + 1 : 0;
      if (disturbed_ >= kEnter) enterChanged(pending_, &s);
      else if (persist_ >= kPersist) enterChanged(narrow, &s);
      return false;
    }
    if (!s.valid) {
      stable_ = 0;
      return false;
    }
    ++waited_;
    const uint32_t ps = filteredSharp, pl = filteredLuma;
    filter(s);
    const bool steady = near(s.sharp, ps, 12) && (!s.luma || !pl || near(s.luma, pl, 6));
    stable_ = steady ? stable_ + 1 : 0;
    if (stable_ < kStable && waited_ < kChangedMax) return false;
    const uint32_t ref = atLeast(lockSharp), cur = atLeast(filteredSharp);
    if (inBand(cur, ref, 85, 118)) {
      state = locked;
      ++recoveries;
      disturbed_ = 0;
      lockLuma = filteredLuma;
      return false;
    }
    const bool lumaBig = lockLuma && filteredLuma && !inBand(filteredLuma, lockLuma, 60, 165);
    ++relocks;
    fromChange_ = true;
    if (!inBand(cur, ref, 65, 160) || lumaBig) startFull(pos);
    else startLocal(pos);
    return true;
  }

  Reason departure(unsigned b) const
  {
    static constexpr uint32_t lo[] = {70, 55, 40}, hi[] = {145, 180, 250}, lumaLo[] = {75, 65, 55}, lumaHi[] = {133, 154, 182};
    const bool sh = !inBand(atLeast(filteredSharp), atLeast(lockSharp), lo[b], hi[b]);
    const bool lu = lockLuma && filteredLuma && !inBand(filteredLuma, lockLuma, lumaLo[b], lumaHi[b]);
    return sh && lu ? reasonBoth : sh ? reasonSharp : lu ? reasonLuma : reasonNone;
  }

  void lockAt(const Sample &s, int pos)
  {
    if (fromChange_ && prevLockPos_ != kNone && (pos > prevLockPos_ ? pos - prevLockPos_ : prevLockPos_ - pos) <= kSameCodes)
      ++futile;
    else
      futile = 0;
    if (kind == kindFull) flat = uint64_t(best) * 10 <= uint64_t(floor) * 16;
    else flat = prevFlat_ && uint64_t(best) * 100 < uint64_t(floor) * 108;
    lockSharp = filteredSharp = s.sharp;
    lockLuma = filteredLuma = s.luma;
    lockPos = prevLockPos_ = pos;
    age_ = disturbed_ = exposureRun_ = quiet_ = persist_ = 0;
    state = locked;
    ++locks;
  }

  void resetSearch(int pos)
  {
    origin_ = pos;
    seekStart_ = haveBest_ = haveFloor_ = false;
    drops_ = n_ = samples = fineStage_ = 0;
    best = floor = 0;
    fine_[0] = fine_[1] = kNone;
    prevLockSharp_ = lockSharp;
    prevFlat_ = flat;
  }
  void startFull(int pos)
  {
    resetSearch(pos);
    step_ = (max_ - min_) / int(kSteps);
    if (step_ < 1) step_ = 1;
    // Start monotonically from whichever end is closer (preferring min_/infinity on midpoint tie)
    // so every coarse sweep covers the entire infinity-to-macro range in one backlash-free pass.
    sweepStart_ = (pos - min_) <= (max_ - pos) + 1 ? min_ : max_;
    dir_ = sweepStart_ == min_ ? 1 : -1;
    seekStart_ = (pos != sweepStart_);
    state = scan;
    kind = kindFull;
    ++scans;
    ++fulls;
  }
  void startLocal(int pos)
  {
    resetSearch(pos);
    phase_ = plateau_ = 0;
    state = local;
    kind = kindLocal;
    ++scans;
    ++locals;
  }

  void record(uint32_t sh, int pos)
  {
    if (n_ < kHist) {
      histPos_[n_] = pos;
      histVal_[n_] = sh;
      ++n_;
    }
    ++samples;
    if (!haveBest_ || sh > best) {
      best = sh;
      bestPos_ = pos;
      haveBest_ = true;
      drops_ = 0;
    } else if (uint64_t(sh) * 100 < uint64_t(best) * 65) {
      ++drops_;
    }
    if (!haveFloor_ || sh < floor) {
      floor = sh;
      haveFloor_ = true;
    }
  }

  int stepFull(int pos)
  {
    if (state == fine) {
      for (int &f : fine_) {
        if (f < 0) continue;
        const int next = f;
        f = kNone;
        if (next != pos) return next;
      }
      if (fineStage_ == 0) {
        const int q = step_ / 4 > 4 ? step_ / 4 : 4;
        fineStage_ = 1;
        fine_[0] = clamp(bestPos_ - q);
        fine_[1] = clamp(bestPos_ + q);
        for (int &f : fine_) {
          if (f < 0) continue;
          const int next = f;
          f = kNone;
          if (next != pos) return next;
        }
      }
      state = verify;
      return moveTo(peak(), pos);
    }
    const int span = max_ - min_;
    const int covered = dir_ > 0 ? (pos - sweepStart_) : (sweepStart_ - pos);
    const bool strongPeak = uint64_t(best) * 10 >= uint64_t(floor) * 30;
    const bool earlyDone = covered * 10 >= span * 6 && strongPeak && drops_ >= 3;
    int next = clamp(pos + dir_ * step_);
    if (next != pos && n_ + 6 < kHist && !earlyDone) return next;
    const int half = step_ / 2 > 8 ? step_ / 2 : 8;
    fineStage_ = 0;
    fine_[0] = clamp(bestPos_ - half);
    fine_[1] = clamp(bestPos_ + half);
    state = fine;
    for (int &f : fine_) {
      if (f < 0) continue;
      const int fn = f;
      f = kNone;
      if (fn != pos) return fn;
    }
    state = verify;
    return moveTo(peak(), pos);
  }

  int stepLocal(uint32_t sh, int pos)
  {
    const auto rose = [](uint32_t v, uint32_t than) { return uint64_t(v) * 100 > uint64_t(than) * 105; };
    switch (phase_) {
    case 0: {
      originVal_ = sh;
      phase_ = 1;
      dir_ = pos + localStep_ <= max_ ? 1 : -1;
      const int next = clamp(origin_ + dir_ * localStep_);
      return next != pos ? next : finishLocal(sh, pos);
    }
    case 1:
    case 2: {
      if (rose(sh, originVal_)) {
        phase_ = 3;
        return climb(sh, pos);
      }
      if (phase_ == 2) return finishLocal(sh, pos);
      phase_ = 2;
      dir_ = -dir_;
      const int next = clamp(origin_ + dir_ * localStep_);
      return next != origin_ ? moveTo(next, pos) : finishLocal(sh, pos);
    }
    default:
      if (sh == best && pos == bestPos_) {
        plateau_ = 0;
        return climb(sh, pos);
      }
      if (uint64_t(sh) * 100 < uint64_t(best) * 90 || ++plateau_ >= 2) return finishLocal(sh, pos);
      return climb(sh, pos);
    }
  }
  int climb(uint32_t sh, int pos)
  {
    const int next = clamp(pos + dir_ * localStep_);
    if (next == pos) return finishLocal(sh, pos);
    if (samples >= kLocalMax) return escalate(sh, pos);
    return next;
  }
  int finishLocal(uint32_t sh, int pos)
  {
    const bool noPeak = uint64_t(best) * 100 < uint64_t(floor) * 108 || bestPos_ == origin_;
    if (noPeak) return escalate(sh, pos);
    state = verify;
    return moveTo(peak(), pos);
  }
  int escalate(uint32_t sh, int pos)
  {
    ++escalations;
    startFull(pos);
    if (seekStart_ && pos != sweepStart_) return sweepStart_;
    record(sh, pos);
    return stepFull(pos);
  }

  int peak() const
  {
    int l = -1, r = -1;
    for (unsigned i = 0; i < n_; ++i) {
      if (histPos_[i] < bestPos_ && (l < 0 || histPos_[i] > histPos_[l])) l = int(i);
      if (histPos_[i] > bestPos_ && (r < 0 || histPos_[i] < histPos_[r])) r = int(i);
    }
    if (l < 0 || r < 0) return bestPos_;
    const int64_t x0 = histPos_[l], x1 = bestPos_, x2 = histPos_[r];
    const int64_t d0 = int64_t(best) - int64_t(histVal_[l]), d2 = int64_t(best) - int64_t(histVal_[r]);
    const int64_t a = x1 - x0, b = x2 - x1;
    const int64_t den = 2 * (a * d2 + b * d0);
    if (den <= 0) return bestPos_;
    const int64_t num = a * a * d2 - b * b * d0;
    int64_t v = x1 - (num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den));
    if (v < x0) v = x0;
    if (v > x2) v = x2;
    return int(v);
  }
};

}  // namespace af
}  // namespace sm8750camera
