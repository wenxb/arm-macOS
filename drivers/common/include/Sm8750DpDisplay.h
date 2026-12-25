// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
#pragma once
#include "Sm8750DpTiming.h"

namespace sm8750dpd {

constexpr char kBootArg[] = "sm8750-dpu-dp";
constexpr char kScanoutFunction[] = "Sm8750DpuDpScanout";
constexpr char kHeadFunction[] = "NativeGopDisplayDpHead";
constexpr char kSubmitFunction[] = "Sm8750DpSubmit";
constexpr char kModeFunction[] = "Sm8750DpSetTiming";
constexpr char kStreamArg[] = "sm8750-dp-stream";
constexpr uint32_t kVersion = 5;

constexpr bool enabled(uint32_t arg) { return arg == 1; }

enum class Stream : uint32_t { off, pattern, desktop };

constexpr bool streamRequested(uint32_t arg)
{
  return arg == uint32_t(Stream::pattern) || arg == uint32_t(Stream::desktop);
}

// External DisplayPort scanout arena coexists with the primary internal display
// (disjoint DPU pipes: INTF_0 / CTL1 / LM4-5 / DMA4-5, SMMU slots at 0x24000000+).
template <class Read>
Stream streamProfile(Read arg)
{
  const unsigned stream = arg(kStreamArg, 0);
  if (!streamRequested(stream) || !enabled(arg(kBootArg, 1)) || arg("sm8750-dpu", 0) != 2 ||
      arg("sm8750-dpu-flip", 1) != 4 || arg("sm8750-dpu-smmu", 2) < 2 ||
      arg("sm8750-dp", 0) != 2 || arg("sm8750-dp-train", 1) != 1 ||
      arg("sm8750-dp-live", 1) != 1 || arg("sm8750-dp-fake", 0) || arg("sm8750-dp-fake-boot", 0))
    return Stream::off;
  return Stream(stream);
}

constexpr unsigned kBufferSlots = 2;
constexpr unsigned kMaxHeadModes = 16;

// From the validated sink EDID. Generation is a nonzero, increasing session
// number, including after retrain on the same attachment. Timing ID is local
// to this generation.
struct Sink {
  uint16_t manufacturer = 0, product = 0, widthMm = 0, heightMm = 0;
  uint32_t serial = 0;
  uint8_t week = 0;
  uint16_t year = 0;
  struct Name {
    char text[14]{};
    constexpr bool operator==(const Name &) const = default;
  } name{};
  constexpr bool operator==(const Sink &) const = default;
};

struct Head {
  uint64_t generation = 0;
  Sink sink;
  sm8750dp::DpExternalTiming mode{};
  uint32_t timingId = 0;
  uint32_t frame = 0;    // INTF_0 counter, modulo 2^32
  uint8_t frontSlot = 0; // only the other slot may be written by the producer
  uint8_t modeCount = 0;
  uint8_t activeMode = 0;
  sm8750dp::DpExternalTiming modes[kMaxHeadModes]{};
  uint32_t timingIds[kMaxHeadModes]{};
};

enum class Action : uint32_t { query, connect, present, disconnect };
enum class Result : uint32_t { offline, ok, stale, busy, mode, resources, budget, backend, held };

// Borrowed kernel RAM for one synchronous submit. The caller owns the
// composed pixels until return. DPU copies into its inactive wired slot.
// flagsStride is zero for plain rows; otherwise the buffer holds the UBWC
// flags at offset 0 followed by the tiles at flagsBytes (SurfacePixels.h).
struct Pixels {
  const void *address = nullptr;
  uint32_t stride = 0, bytes = 0;
  uint32_t flagsStride = 0, flagsBytes = 0;
  uint32_t width = 0, height = 0;
};

struct Request {
  uint32_t size = sizeof(Request), version = kVersion;
  Action action = Action::query;
  uint64_t generation = 0;
  uint8_t slot = 0;
  Result result = Result::offline;
  Head head;
};

constexpr bool valid(const Request &request)
{
  return request.size == sizeof(Request) && request.version == kVersion;
}

}  // namespace sm8750dpd
