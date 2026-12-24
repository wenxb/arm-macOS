// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "DpExternalModes.h"
#include <Sm8750DpDisplay.h>

namespace sm8750dp {

constexpr DpExternalTiming kTest1080p60{
  {2200, 1920, 44, 148, 88, true}, {1125, 1080, 5, 36, 4, true}, 148500000, 60u << 16,
};

inline sm8750dpd::Sink displaySink(const EdidInfo &edid)
{
  return {edid.vendorCode, edid.productCode, edid.widthMm, edid.heightMm, edid.serial,
          edid.week, edid.year, edid.name};
}

struct PixelClock {
  uint32_t m, n, d, cfg;
};

// SM8750 QMP DP VCO_DIV clock parent (qmp-sm8750-dp.tbl):
//   RBR  (1.62 GHz / 2) =  810 MHz
//   HBR  (2.70 GHz / 2) = 1350 MHz
//   HBR2 (5.40 GHz / 4) = 1350 MHz
//   HBR3 (8.10 GHz / 6) = 1350 MHz
constexpr uint32_t dpVcoDivParentHz(uint32_t rateKhz)
{
  if (rateKhz == kDpRbrKhz) return 810000000u;
  if (rateKhz == kDpHbrKhz || rateKhz == kDpHbr2Khz || rateKhz == kDpHbr3Khz) return 1350000000u;
  return 0;
}

constexpr PixelClock pixelClock(DpLink link, uint32_t hz)
{
  if (!validDpLink(link) || link.rateKhz > kSm8750DpMaxRateKhz || !hz) return {};
  const uint32_t parent = dpVcoDivParentHz(link.rateKhz);
  if (!parent || hz > parent) return {};
  uint32_t a = hz, b = parent;
  while (b) {
    const uint32_t rem = a % b;
    a = b;
    b = rem;
  }
  uint32_t m = hz / a, n = parent / a;
  if (n > 0xffff) {
    // Choose the closest 16-bit fraction by walking continued-fraction
    // convergents. On the limit, also consider the last partial quotient.
    uint32_t prevM = 0, prevN = 1, nextM = 1, nextN = 0;
    while (n) {
      const uint32_t q = m / n;
      const uint32_t cap = nextN ? (0xffff - prevN) / nextN : q;
      if (q > cap) {
        prevM += cap * nextM;
        prevN += cap * nextN;
        const auto error = [hz, parent](uint32_t num, uint32_t den) {
          const int64_t difference = int64_t(hz) * den - int64_t(parent) * num;
          return uint64_t(difference < 0 ? -difference : difference);
        };
        if (error(prevM, prevN) * nextN < error(nextM, nextN) * prevN) {
          nextM = prevM;
          nextN = prevN;
        }
        break;
      }
      const uint32_t followingM = prevM + q * nextM, followingN = prevN + q * nextN;
      prevM = nextM;
      prevN = nextN;
      nextM = followingM;
      nextN = followingN;
      const uint32_t rest = m % n;
      m = n;
      n = rest;
    }
    m = nextM;
    n = nextN;
  }
  if (!m || !n) return {};
  if (m == n) return {0, 0, 0, 0x0201};
  return {m, ~(n - m) & 0xffff, ~n & 0xffff, 0x2201};
}

struct TuWords {
  uint32_t size, boundary, moderation;
};

// SM8750-verified TU / valid-boundary calculation (matching PR #533 calcTu / Linux dp_ctrl.c):
// searches TU size 32..64 for minimum fractional error, includes extra_pclk_cycles_in_link_clk
// in delay_start_link, and leaves boundary moderation (VALID_BOUNDARY_2) at 0.
constexpr uint64_t tuQ32Div(uint64_t n, uint64_t d)
{
  if (!d) return 0;
  const uint64_t q = n / d;
  uint64_t r = n % d;
  while (r >> 32) {
    r >>= 1;
    d >>= 1;
  }
  return (q << 32) | ((r << 32) / d);
}
constexpr uint32_t tuQ32Ceil(uint64_t x) { return uint32_t((x + 0xffffffffull) >> 32); }

constexpr TuWords tuWords(const DpMsaTu &s, DpLink link, uint32_t pixelHz)
{
  const uint32_t pclkKhz = pixelHz / 1000u;
  if (!s.tuSize || !pclkKhz || !s.hActive || !link.lanes || !link.rateKhz) return {};
  const uint64_t r0 = tuQ32Div(uint64_t(pclkKhz) * 24ull, uint64_t(link.rateKhz) * link.lanes * 8ull);
  uint64_t r = r0;
  if ((s.hActive % link.lanes) != 0 && r < (1ull << 32)) {
    r = (r / 1000ull) * 1001ull;
    if (r > (1ull << 32)) r = 1ull << 32;
  }
  uint32_t best = 64;
  uint64_t bestErr = ~0ull;
  for (uint32_t t = 32; t <= 64; ++t) {
    const uint64_t prod = r * t;
    const uint64_t err = (uint64_t(tuQ32Ceil(prod)) << 32) - prod;
    if (err < bestErr) {
      bestErr = err;
      best = t;
    }
  }
  uint32_t v = tuQ32Ceil(r * best);
  if (!v) v = 1;
  if (v > best) v = best;
  const uint32_t ntus = uint32_t(s.hActive) * 3u / v;
  const uint64_t s0 = r0 * best;
  uint64_t diff = (uint64_t(v) << 32) > s0 ? (uint64_t(v) << 32) - s0 : 0;
  diff *= uint64_t(ntus) + 1ull;
  const uint32_t xb = diff >= (1ull << 32) ? tuQ32Ceil(diff) : 0u;
  const uint32_t xp = (xb * 8u + 23u) / 24u;
  const uint32_t xl = xp ? uint32_t((uint64_t(xp) * link.rateKhz + pclkKhz - 1u) / pclkKhz) : 0u;
  uint32_t dl = xl + best - v + uint32_t((4ull * link.rateKhz + pclkKhz - 1u) / pclkKhz);
  if (dl > 0xffffu) dl = 0xffffu;
  return {best - 1u, v | (dl << 16), 0u};
}

} // namespace sm8750dp
