// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// Kernel glue interface between Sm8750Dpu, Sm8750Dp, and NativeGopDisplay external DP scanout.
#pragma once
#include <IOKit/IOTypes.h>
#include "DpuDpScanout.h"

class IOService;
class OSObject;

namespace sm8750dpu {
namespace dp {

// Callbacks are borrowed up to disconnect acknowledgement. The port
// service serializes link reconfiguration with scanout mutations.
struct Source {
  void *context;
  bool (*current)(void *, uint64_t);
  bool (*configure)(void *, uint32_t, const sm8750dp::DpMsaTu &);
  bool (*video)(void *);
  bool (*idle)(void *);
  bool (*unconfigure)(void *);
};

bool startDpScanout(IOService *service = nullptr);
bool dpScanoutEnabled();
void dpPanelReady();
// True while the DP scanout routes that kPipes index (a staged or online lease).
bool dpScanoutHoldsPipe(unsigned pipe);
IOReturn dpDmaHealth(bool wait);
const char *dpDmaHealthDetail();
bool mapDpDma(unsigned slot, uint32_t bytes, void *&pixels);
bool retireDpDma(bool fetchRetired);
void cleanDpDma(const void *, size_t);
IOReturn dpScanoutRequest(void *request, const void *connection, const void *sourceOrPixels, OSObject *owner);

}  // namespace dp
}  // namespace sm8750dpu
