// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// SM8750 DPU external DisplayPort INTF_0 scanout lease (coexists with single-link command-mode and dual-link video panels).
#pragma once
#include "DpuHw.h"
#include "DpuDpDma.h"
#include "../../dp/DpLinkTrain.h"

namespace sm8750dpu::dp {

constexpr unsigned kDpIntf = 0;
constexpr unsigned kMaxMixerWidth = 2560;

// Saved mixer words restored on disconnect unwind.
constexpr uint32_t kMixerSavedRegs[] = {kLmBgSrcSel, lmStage(0) + kLmFgSrcSel, lmStage(0) + kLmBlendOp, lmStage(0) + kLmConstAlpha,
                                        kLmOpMode};
constexpr unsigned kMixerWords = sizeof kMixerSavedRegs / sizeof kMixerSavedRegs[0];
// Linear opaque BGRX8888 words (SRC_FORMAT, B/G/R/X unpack, pixel-extension override, SW pixel-extension groups).
constexpr uint32_t kPipeFormat = 0x236ff, kPipeUnpack = 0x03020001, kPipeOpMode = 1u << 31;
constexpr uint32_t kPipePixelExt[] = {0x100, 0x110, 0x120};
// DPU v12 opaque foreground blend (DpuOverlayPlan.h: kOpaqueBlend = 0x100, kFullForegroundAlpha = 0x03ff0000).
constexpr uint32_t kPipeStageBlend = 0x100u, kPipeStageAlpha = 0x03ff0000u;

struct Occupancy {
  uint32_t ctl = 0, lm = 0, fetch = 0, pp = 0, merge = 0, intf = 0;
  // fetch uses the CTL_FETCH_PIPE_ACTIVE bit numbering.
};

struct Budget {
  // Current non-DP requirements, including the protected panel floor.
  uint64_t reservedAverageBps = 0, reservedPeakBps = 0;
  uint32_t inheritedMdpHz = 0; // actual core rate, pinned for the lease
  uint64_t maxAverageBps = 0, maxPeakBps = 0;
  uint32_t maxMdpHz = 0;
  // SSPPs another owner holds by configuration, not by a CTL bit (CTL_FETCH_PIPE_ACTIVE numbering).
  uint32_t reservedFetch = 0;
};

struct Vote {
  uint64_t activeBps = 0, addedAverageBps = 0, aggregateAverageBps = 0, aggregatePeakBps = 0;
  uint32_t minimumMdpHz = 0, dpPixelHz = 0;
};

struct Connection {
  sm8750dpd::Sink sink;
  sm8750dp::DpExternalTiming mode;
  sm8750dp::DpLink link;
  uint32_t timingId = sm8750dp::kFirstExternalTimingId;
  uint8_t modeCount = 0;
  uint8_t activeMode = 0;
  sm8750dp::DpExternalTiming modes[sm8750dpd::kMaxHeadModes]{};
  uint32_t timingIds[sm8750dpd::kMaxHeadModes]{};
};

struct Pipeline {
  unsigned ctl = 0, firstLm = 0, merge = 0, count = 0, pipe[2]{};
};

struct Timing {
  uint32_t hsync = 0, period = 0, pulse = 0, hctl = 0, vstart = 0, vend = 0, activeVend = 0, polarity = 0;
};

struct Plan {
  Pipeline path;
  Vote vote;
  Timing timing;
  sm8750dp::DpMsaTu stream;
  uint32_t width = 0, height = 0;
};

struct Frame {
  uint32_t stride = 0, mappedBytes = 0; // contiguous mapping starting at slotIova(slot), excluding guard pages
  uint32_t flagsStride = 0, flagsBytes = 0; // compressed UBWC when flagsStride: flags at slotIova, tiles at +flagsBytes
};

sm8750dpd::Result plan(const Connection &, const Occupancy &, const Budget &, Plan &);

struct Backend {
  void *context = nullptr;
  bool (*current)(void *, uint64_t) = nullptr;
  bool (*inspect)(void *, Occupancy &, Budget &) = nullptr;
  bool (*read)(void *, uint32_t, uint32_t &) = nullptr;  // MDP-relative; MDSS writes use writeMdss
  bool (*write)(void *, uint32_t, uint32_t) = nullptr;
  bool (*writeMdss)(void *, uint32_t, uint32_t) = nullptr;
  void (*barrier)(void *) = nullptr;
  void (*delayUs)(void *, unsigned) = nullptr;

  bool (*acquire)(void *, uint64_t, const Plan &) = nullptr;
  bool (*prepareFrame)(void *, uint64_t, unsigned, Frame &) = nullptr;
  bool (*sendVideo)(void *, uint64_t) = nullptr;
  bool (*idle)(void *, uint64_t) = nullptr;
  bool (*retireFrames)(void *, uint64_t) = nullptr;
  bool (*release)(void *, uint64_t, bool wasStaged) = nullptr;

  bool valid() const;
};

class Scanout {
 public:
  bool ownsLease() const { return state != State::free; }
  bool isOnline() const { return state == State::online; }
  uint32_t heldPipes() const
  {
    if (state != State::staged && state != State::online) return 0;
    uint32_t mask = 0;
    for (unsigned i = 0; i < active.path.count; ++i) mask |= 1u << active.path.pipe[i];
    return mask;
  }
  sm8750dpd::Result connect(uint64_t generation, const Connection &, const Backend &);
  sm8750dpd::Result present(uint64_t generation, unsigned slot);
  sm8750dpd::Result disconnect(uint64_t generation);
  sm8750dpd::Head head();
  void revoke() { if (state == State::online) state = State::staged; }
  const char *lastPhase() const { return phase; }

 private:
  enum class State : uint8_t { free, acquired, staged, online, retired, stopped, unbound };
  State state = State::free;
  bool videoAttempted = false;
  bool writeFailed = false;
  uint64_t epoch = 0;
  uint32_t muxFlags = 0;
  const char *phase = "idle";
  Backend io;
  Plan active;
  sm8750dpd::Head info;
  uint32_t mixer[2][kMixerWords]{};

  bool current() const { return io.current(io.context, epoch); }
  sm8750dpd::Result unwind(sm8750dpd::Result error);
  uint32_t read(uint32_t reg) const
  {
    uint32_t value;
    return io.read(io.context, reg, value) ? value : UINT32_MAX;
  }
  void write(uint32_t reg, uint32_t value) { writeFailed |= !io.write(io.context, reg, value); }
  sm8750dpd::Result inspect(Occupancy &) const;
  void saveMixers();
  void stage();
  void restoreMixers();
  void route(bool enable);
  void stageFrame(unsigned slot, const Frame &);
  bool flush(bool full);
  bool latch(unsigned slot, const Frame &, uint32_t &frame, bool waitNextFrame = true) const;
  bool stopTiming() const;
};

}  // namespace sm8750dpu::dp
