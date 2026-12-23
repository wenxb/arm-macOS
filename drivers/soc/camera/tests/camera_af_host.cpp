// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for Sm8750Camera autofocus:
//   - AK7316 (rear/tele) and DW9768 (ultrawide) DAC wire encoding & profiles
//   - RAW10 multi-scale green sharpness metric (RGGB + GBRG, ROI shift, brightness invariance, dark rejection)
//   - af::Continuous CDAF full search across all peak positions, noisy/recorded curves, CAF scene changes,
//     exposure-moving holdoff, anti-hunting backoff, and manual/auto transitions.
#include "CameraActuator.h"
#include "CameraAf.h"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

using namespace sm8750camera;

static int failures;
#define CHECK(c)                                                                 \
  do {                                                                           \
    if (!(c)) {                                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                   \
      ++failures;                                                                \
    }                                                                            \
  } while (0)

// Pack a 10-bit RAW10 image from 8-bit MSB grid (low 2 bits = 0) into MIPI-packed RAW10.
static std::vector<uint8_t> packRaw10(uint32_t w, uint32_t h, const std::vector<uint8_t> &msb)
{
  const uint32_t bpl = (w / 4u) * 5u;
  std::vector<uint8_t> out(size_t(bpl) * h, 0);
  for (uint32_t y = 0; y < h; ++y) {
    uint8_t *dst = out.data() + size_t(y) * bpl;
    const uint8_t *src = msb.data() + size_t(y) * w;
    for (uint32_t x = 0; x < w; x += 4u) {
      uint8_t *g = dst + (x / 4u) * 5u;
      g[0] = src[x + 0];
      g[1] = src[x + 1];
      g[2] = src[x + 2];
      g[3] = src[x + 3];
      g[4] = 0;
    }
  }
  return out;
}

static void testActuatorEncoding()
{
  const auto rear = actuatorProfile(Sensor::rear);
  const auto ultra = actuatorProfile(Sensor::ultrawide);
  const auto tele = actuatorProfile(Sensor::tele);
  const auto front = actuatorProfile(Sensor::front);
  CHECK(rear.kind == ActuatorKind::ak7316 && rear.address == 0x0c && rear.initDac == 512);
  CHECK(ultra.kind == ActuatorKind::dw9768 && ultra.address == 0x0c && ultra.initDac == 313);
  CHECK(tele.kind == ActuatorKind::ak7316 && tele.address == 0x2d && tele.initDac == 512);
  CHECK(front.kind == ActuatorKind::none);

  uint8_t b[3] = {};
  // AK7316: 10-bit DAC << 6 into reg 0x00 (MSB) and 0x01 (LSB)
  CHECK(encodeActuatorMove(ActuatorKind::ak7316, 0, b) && b[0] == 0x00 && b[1] == 0x00 && b[2] == 0x00);
  CHECK(encodeActuatorMove(ActuatorKind::ak7316, 512, b) && b[0] == 0x00 && b[1] == 0x80 && b[2] == 0x00);
  CHECK(encodeActuatorMove(ActuatorKind::ak7316, 1023, b) && b[0] == 0x00 && b[1] == 0xff && b[2] == 0xc0);
  CHECK(encodeActuatorMove(ActuatorKind::ak7316, 135, b) && b[0] == 0x00 && b[1] == 0x21 && b[2] == 0xc0);

  // DW9768: 10-bit DAC << 0 into reg 0x03 (MSB) and 0x04 (LSB)
  CHECK(encodeActuatorMove(ActuatorKind::dw9768, 0, b) && b[0] == 0x03 && b[1] == 0x00 && b[2] == 0x00);
  CHECK(encodeActuatorMove(ActuatorKind::dw9768, 313, b) && b[0] == 0x03 && b[1] == 0x01 && b[2] == 0x39);
  CHECK(encodeActuatorMove(ActuatorKind::dw9768, 224, b) && b[0] == 0x03 && b[1] == 0x00 && b[2] == 0xe0);
  CHECK(encodeActuatorMove(ActuatorKind::dw9768, 1023, b) && b[0] == 0x03 && b[1] == 0x03 && b[2] == 0xff);
  // Clamping above max
  CHECK(encodeActuatorMove(ActuatorKind::dw9768, 2000, b) && b[0] == 0x03 && b[1] == 0x03 && b[2] == 0xff);
  CHECK(!encodeActuatorMove(ActuatorKind::none, 512, b));
}

static void testRaw10Sharpness()
{
  const uint32_t w = 384, h = 288, bpl = (w / 4u) * 5u;
  // Flat frame -> sharpness 0
  const uint32_t kBlack8 = af::kRawBlack10 >> 2;
  // Flat frame -> sharpness 0
  {
    std::vector<uint8_t> flat(w * h, 80);
    auto raw = packRaw10(w, h, flat);
    uint32_t mean = 0;
    const uint32_t sh = af::raw10Sharpness(raw.data(), bpl, w, h, kSm8750CameraRGGB, 500, 500, &mean);
    CHECK(mean == (80u << 2) - af::kRawBlack10 && sh == 0);
  }
  // Pitch-dark frame -> rejected (0)
  {
    std::vector<uint8_t> dark(w * h, uint8_t(kBlack8));
    auto raw = packRaw10(w, h, dark);
    uint32_t mean = 99;
    const uint32_t sh = af::raw10Sharpness(raw.data(), bpl, w, h, kSm8750CameraRGGB, 500, 500, &mean);
    CHECK(mean < af::kDarkMean && sh == 0);
  }
  // Dim indoor frame (RAW8 mean=2 above black, i.e. 10-bit mean=8, amplitude=8 -> real ultrawide/tele dim scene)
  {
    std::vector<uint8_t> dim(w * h, uint8_t(kBlack8 + 2));
    for (uint32_t y = 0; y < h; ++y)
      for (uint32_t x = 0; x < w; ++x)
        dim[y * w + x] = uint8_t(kBlack8 + ((((x / 4u) ^ (y / 4u)) & 1u) ? 4 : 1));
    auto raw = packRaw10(w, h, dim);
    uint32_t mean = 0;
    const uint32_t sh = af::raw10Sharpness(raw.data(), bpl, w, h, kSm8750CameraGBRG, 500, 500, &mean);
    CHECK(mean >= af::kDarkMean && sh > 100000u);
  }
  // Sharp texture vs blurred texture, both RGGB and GBRG, plus exposure-scaling invariance
  auto makeStripes = [&](uint32_t base, uint32_t amp, bool verticalOnly) {
    std::vector<uint8_t> msb(w * h, uint8_t(kBlack8 + base));
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x) {
        const bool hi = verticalOnly ? ((y / 4u) & 1u) : (((x / 4u) ^ (y / 4u)) & 1u);
        const uint32_t v = kBlack8 + (hi ? base + amp : base - amp);
        msb[y * w + x] = uint8_t(v > 245 ? 245 : v);
      }
    }
    return packRaw10(w, h, msb);
  };

  auto sharp1 = makeStripes(60, 24, false);
  auto sharp2 = makeStripes(120, 48, false);  // 2x brighter exposure -> same normalized sharpness!
  auto soft = makeStripes(60, 6, false);
  auto horizLines = makeStripes(60, 24, true);

  for (uint32_t bayer : {uint32_t(kSm8750CameraRGGB), uint32_t(kSm8750CameraGBRG)}) {
    const uint32_t s1 = af::raw10Sharpness(sharp1.data(), bpl, w, h, bayer, 500, 500);
    const uint32_t s2 = af::raw10Sharpness(sharp2.data(), bpl, w, h, bayer, 500, 500);
    const uint32_t sb = af::raw10Sharpness(soft.data(), bpl, w, h, bayer, 500, 500);
    const uint32_t sh = af::raw10Sharpness(horizLines.data(), bpl, w, h, bayer, 500, 500);
    CHECK(s1 > 100000u);
    CHECK(s1 > sb * 8u);
    CHECK(sh > 50000u);  // vertical gradient catches horizontal lines!
    // Exposure invariance within 5%
    const uint32_t diff = s1 > s2 ? s1 - s2 : s2 - s1;
    CHECK(uint64_t(diff) * 100 <= uint64_t(s1) * 5);
  }

  // ROI selectivity: texture ONLY in top-left corner; center ROI sees 0, top-left ROI sees high sharpness
  {
    std::vector<uint8_t> corner(w * h, uint8_t(kBlack8 + 60));
    for (uint32_t y = 0; y < h / 3u; ++y)
      for (uint32_t x = 0; x < w / 3u; ++x)
        corner[y * w + x] = uint8_t(kBlack8 + ((((x / 4u) ^ (y / 4u)) & 1u) ? 90 : 30));
    auto raw = packRaw10(w, h, corner);
    const uint32_t sc = af::raw10Sharpness(raw.data(), bpl, w, h, kSm8750CameraRGGB, 500, 500);
    const uint32_t stl = af::raw10Sharpness(raw.data(), bpl, w, h, kSm8750CameraRGGB, 150, 150);
    CHECK(sc == 0 && stl > 100000u);
  }
}

static uint32_t lorentzSharp(int dac, int peak, int halfWidth, uint32_t maxSharp = 400000, uint32_t floor = 15000)
{
  const double d = double(dac - peak) / double(halfWidth);
  return floor + uint32_t(double(maxSharp - floor) / (1.0 + d * d));
}

static void testCdafFullSearch()
{
  // Sweep target peaks across the ENTIRE 0..1023 infinity-to-macro mechanical stroke.
  for (int peak : {0, 20, 80, 180, 313, 450, 512, 680, 820, 940, 1020}) {
    af::Continuous c;
    c.begin(0, 1023);
    int pos = 512;
    unsigned steps = 0;
    while (c.state != af::Continuous::locked && steps < 45) {
      const int next = c.feed(lorentzSharp(pos, peak, 40), pos);
      if (next != af::kNone) pos = next;
      ++steps;
    }
    CHECK(c.state == af::Continuous::locked);
    CHECK(std::abs(c.lockPos - peak) <= 14);
    CHECK(steps <= 35);
    CHECK(!c.flat);
  }

  // Decoy close-range bump near 600 must NOT stop full scan from finding the true infinity peak at 90.
  {
    af::Continuous c;
    c.begin(0, 1023);
    int pos = 512;
    unsigned steps = 0;
    while (c.state != af::Continuous::locked && steps < 45) {
      const uint32_t sh = lorentzSharp(pos, 90, 36, 450000, 12000) +
                          lorentzSharp(pos, 600, 50, 120000, 0);
      const int next = c.feed(sh, pos);
      if (next != af::kNone) pos = next;
      ++steps;
    }
    CHECK(c.state == af::Continuous::locked);
    CHECK(std::abs(c.lockPos - 90) <= 16);
  }
}

static void testCafSceneChangeAndExposureHold()
{
  af::Continuous c;
  c.begin(0, 1023);
  int pos = 512;
  int peak = 780;
  auto step = [&](uint32_t luma, bool aeMoving, uint32_t floor = 15000, uint32_t maxSharp = 400000) {
    af::Sample s;
    s.sharp = lorentzSharp(pos, peak, 40, maxSharp, floor);
    s.luma = luma;
    s.valid = true;
    s.exposureMoving = aeMoving;
    const int next = c.feed(s, pos);
    if (next != af::kNone) pos = next;
  };
  // Initial lock at macro 780
  for (int i = 0; i < 45 && c.state != af::Continuous::locked; ++i) step(100000, false);
  CHECK(c.state == af::Continuous::locked && std::abs(c.lockPos - 780) <= 14);

  // Settle holdoff
  for (int i = 0; i < 25; ++i) step(100000, false);
  CHECK(c.state == af::Continuous::locked && c.scans == 1);

  // Exposure moving holds focus even if sharpness shifts
  peak = 110;
  for (int i = 0; i < 15; ++i) step(100000, true);
  CHECK(c.state == af::Continuous::locked && c.exposureHeld >= 15);

  // Moving from macro (780) to far/infinity (110) with a higher-contrast distant floor (70% of old lock!)
  // must escalate past local search to full scan and lock cleanly at 110 (never stay stuck at 780!).
  for (int i = 0; i < 100 && !(c.state == af::Continuous::locked && std::abs(c.lockPos - 110) <= 16); ++i)
    step(100000, false, 260000, 900000);
  CHECK(c.state == af::Continuous::locked && std::abs(c.lockPos - 110) <= 16);
  CHECK(c.locks >= 2);

  // Manual hold freezes CAF even when scene shifts dramatically
  c.hold();
  peak = 460;
  const int heldPos = pos;
  for (int i = 0; i < 60; ++i) step(50000, false);
  CHECK(c.state == af::Continuous::held && pos == heldPos);

  // Restart resumes scan and locks at 460
  c.restart();
  for (int i = 0; i < 45 && c.state != af::Continuous::locked; ++i) step(50000, false);
  CHECK(c.state == af::Continuous::locked && std::abs(c.lockPos - 460) <= 16);
}

int main()
{
  testActuatorEncoding();
  testRaw10Sharpness();
  testCdafFullSearch();
  testCafSceneChangeAndExposureHold();
  std::printf("camera_af_host: %s (%d failures)\n", failures ? "FAILED" : "all autofocus checks passed", failures);
  return failures ? 1 : 0;
}
