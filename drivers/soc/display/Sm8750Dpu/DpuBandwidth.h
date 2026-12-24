// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// SM8750 DPU bandwidth & RPMh MM0 BCM vote math for internal panel + external DP.
#pragma once
#include "DpuSurvey.h"
#include "../../gpu/Sm8750Gpu/adreno830/platform/sm8750/Sm8750Rpmh.h"

namespace sm8750dpu::modes {

// Highest-refresh panel mode from ErhaiDpuBoard.h (works for 1-mode OnePlus 13 AA569 120 Hz and multi-mode boards).
constexpr Mode panelMaxMode()
{
  Mode best = kModes[0];
  for (unsigned i = 1; i < sizeof kModes / sizeof kModes[0]; ++i)
    if (kModes[i].hz > best.hz) best = kModes[i];
  return best;
}

// SM8750 DPU perf for the internal panel and one linear 32-bpp surface at unity scale.
// The 35-line prefill fits into VBP + VSYNC, so the base fetch sets the vote (20% catalog margin).
constexpr uint32_t scanoutAvgKBps(const Mode &mode)
{
  return uint32_t(uint64_t(kPanelWidth) * 4 * modeVtotal(mode) * mode.hz * 120 / 100 / 1000);
}

// Keep at least the Qualcomm KMS/splash peak floor when voting MM0 on DRV-2.
constexpr uint32_t kSplashPeakKBps = 800000;
constexpr uint32_t kKmsPeakKBps = 800000;
constexpr uint32_t kMm0PeakKBps = kSplashPeakKBps > kKmsPeakKBps ? kSplashPeakKBps : kKmsPeakKBps;

constexpr uint64_t bcmDivide(uint64_t value, uint32_t divisor)
{
  return value && value < divisor ? 1 : value / divisor;
}

// qns_mem_noc_hf is two 32-byte channels. The Qualcomm BCM voter divides AB
// across channels and IB by the bus width alone, then scales by command-db unit.
constexpr uint32_t mm0Field(uint32_t kbps, uint32_t unit, uint16_t auxWidth, unsigned channels)
{
  const uint64_t scaled = bcmDivide(uint64_t(kbps) * auxWidth, 32 * channels) * 1000;
  const uint64_t vote = bcmDivide(scaled, unit);
  return vote > Sm8750RpmhBcmVoteMask ? Sm8750RpmhBcmVoteMask : uint32_t(vote);
}

struct Mm0Vote {
  uint32_t average = 0, peak = 0;
};

constexpr Mm0Vote mm0Vote(const Mode &mode, uint32_t unit, uint16_t auxWidth)
{
  if (!unit || !auxWidth) return {};
  return {mm0Field(scanoutAvgKBps(mode), unit, auxWidth, 2), mm0Field(kMm0PeakKBps, unit, auxWidth, 1)};
}

}  // namespace sm8750dpu::modes
