// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// Physical removable DisplayPort head state machine for NativeGopDisplay.
#pragma once
#include <Sm8750DpDisplay.h>

namespace gopdp {

constexpr bool physicalEnabled(uint32_t arg, bool fake) { return sm8750dpd::enabled(arg) && !fake; }

constexpr unsigned dotPitch(unsigned pixels, unsigned widthMm)
{
  return widthMm ? unsigned((uint64_t(pixels) * 2546 + widthMm * 50) / (widthMm * 100)) : 96;
}

constexpr bool publishable(const sm8750dpd::Head &head)
{
  return head.generation && head.sink.manufacturer && head.timingId && head.frontSlot < sm8750dpd::kBufferSlots &&
         head.mode.horizontal.active && head.mode.vertical.active && head.mode.refresh16_16;
}

struct Change {
  bool unplug = false, plug = false, vblank = false;
};

// Observe successful queries on the physical IOMFB instance's work loop.
// Publish sink attributes and the timing before plug. Cancel queued swaps
// before unplug. A skipped disconnect still yields unplug then plug on the
// next live generation.
class HeadState {
 public:
  Change observe(const sm8750dpd::Head &next)
  {
    if (!publishable(next)) {
      const bool wasOnline = current.generation != 0;
      current = {};
      return {.unplug = wasOnline};
    }
    if (next.generation < lastGeneration) return {};
    if (next.generation == lastGeneration) {
      if (!current.generation || next.mode != current.mode || next.sink != current.sink || next.timingId != current.timingId)
        return {};
      const uint32_t frames = next.frame - current.frame;
      if (frames >= 0x80000000u || (!frames && next.frontSlot != current.frontSlot)) return {};
      current = next;
      return {.vblank = frames != 0};
    }
    const bool wasOnline = current.generation != 0;
    current = next;
    lastGeneration = next.generation;
    return {.unplug = wasOnline, .plug = true};
  }

  bool accepts(uint64_t generation, unsigned slot) const
  {
    return generation && generation == current.generation && slot < sm8750dpd::kBufferSlots && slot != current.frontSlot;
  }

 private:
  uint64_t lastGeneration = 0;
  sm8750dpd::Head current;
};

}  // namespace gopdp
