// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// SM8750 DPU external DisplayPort INTF_0 scanout state machine.
// Adapted for both OnePlus 13 single-link command-mode DSC panels (INTF_1, CTL_TOP bit 17=1)
// and dual-link video-mode panels (INTF_1|2, CTL_TOP bit 17=0).
#include "DpuDpScanout.h"
#include "DpuBandwidth.h"
#include "DpuSmmu.h"
#include "DpuSurvey.h"
#include "DpuUbwc.h"
#include "SurfacePixels.h"
#include "../../dp/DpExternalModes.h"

namespace sm8750dpu::dp {

using sm8750dpd::Result;

namespace {

constexpr uint32_t bit(unsigned i) { return 1u << i; }
constexpr uint32_t ctl(unsigned i) { return kCtlBase + i * kCtlStride; }
constexpr uint32_t lm(unsigned i) { return kLmBase + i * kLmStride; }
constexpr uint32_t intf(unsigned i) { return kIntfBase + i * kIntfStride; }
constexpr uint32_t pack(uint32_t hi, uint32_t lo) { return hi << 16 | lo; }
constexpr uint64_t roundUp(uint64_t n, uint64_t d) { return n / d + (n % d != 0); }
constexpr uint32_t kIntfDp = intf(kDpIntf);
constexpr uint32_t kDpInterfaces = bit(0) | bit(3);  // DP0 SST and its MST companion
constexpr uint32_t kPanelInterfaces = kPanelLinks == 1 ? bit(1) : (bit(1) | bit(2));
constexpr uint32_t kPanelMixerRange = 0xfu;          // LM0..LM3 belong to the panel; DP leases LM4..LM7
constexpr unsigned kDpDmaFirst = 8;                  // kPipes indices for DMA4/5
constexpr uint64_t kCatalogMaxAverageBps = 28500000000ull; // 28,500,000 kB/s, SM8750 max_bw_high
constexpr uint64_t kMinDramPeakBps = 800000000;
constexpr uint32_t kMaxMdpHz = 575000000;
constexpr uint32_t kMdpOppHz[] = {156000000, 207000000, 337000000, 417000000, 532000000, kMaxMdpHz};
constexpr unsigned kPolls = 120, kPollUs = 1000;
constexpr uint32_t kNoSource = 0xc0c0;
static_assert(kPipes[kDpDmaFirst].id == 4 && kPipes[kDpDmaFirst + 1].id == 5);
static_assert(kIntfDp == 0x34000);

uint32_t mdpOpp(uint32_t minHz)
{
  for (uint32_t hz : kMdpOppHz)
    if (hz >= minHz) return hz;
  return 0;
}

bool validAxis(const sm8750dp::DpExternalAxis &a)
{
  return a.active && a.syncWidth && a.total == uint32_t(a.active) + a.syncWidth + a.backPorch + a.frontPorch;
}

bool makeTiming(const Connection &c, Plan &p)
{
  const auto &t = c.mode;
  const auto &h = t.horizontal;
  const auto &v = t.vertical;
  const uint32_t framePixels = uint32_t(h.total) * v.total;
  const unsigned vblank = unsigned(v.syncWidth) + v.backPorch + v.frontPorch;
  // Match PR #533 (verified live on SM8750 DPU 12.0 + QMP DP): 1 px/clk non-widebus
  // with non-folded porches so activeVEnd stays strictly inside vsyncPeriod and
  // INTF_0 + DP_P0 run at the exact full pixel clock without widebus porch folding.
  if (!validAxis(h) || !validAxis(v) || h.active > 3840 || v.active > 2160 ||
      vblank < 24 ||
      t.pixelHz % 1000 || t.pixelHz > sm8750dp::kDpExternalMaxPixelKhz * 1000 ||
      t.pixelHz < uint64_t(framePixels) * 30 || t.pixelHz > uint64_t(framePixels) * 144 ||
      t.refresh16_16 != ((uint64_t(t.pixelHz) << 16) + framePixels / 2) / framePixels ||
      c.link.rateKhz > sm8750dp::kSm8750DpMaxRateKhz)
    return false;
  const sm8750dp::DpTiming wire{t.pixelHz / 1000u,
    h.active, uint16_t(h.total - h.active), h.frontPorch, h.syncWidth,
    v.active, uint16_t(vblank), v.frontPorch, v.syncWidth, h.positiveSync, v.positiveSync};
  if (!sm8750dp::computeDpMsaTu(wire, c.link, p.stream)) return false;

  const uint32_t hTotal = h.total;
  const uint32_t hStart = uint32_t(h.syncWidth) + h.backPorch;
  const uint32_t hEnd = hTotal - h.frontPorch - 1u;
  const uint32_t period = uint32_t(v.total) * hTotal;
  const uint32_t vStart = (uint32_t(v.syncWidth) + v.backPorch) * hTotal + hStart;
  const uint32_t vEnd = (uint32_t(v.total) - v.frontPorch) * hTotal - 1u - h.frontPorch;
  const uint32_t activeVEnd = vStart + uint32_t(v.active) * hTotal - 1u;
  p.timing = {pack(hTotal, h.syncWidth), period, uint32_t(v.syncWidth) * hTotal,
              pack(hEnd, hStart), vStart, vEnd, activeVEnd,
              uint32_t(!h.positiveSync) | (uint32_t(!v.positiveSync) << 1)};
  p.width = h.active;
  p.height = v.active;
  return true;
}

bool choosePipeline(const Occupancy &busy, Plan &p)
{
  if (busy.intf & kDpInterfaces) return false;
  auto &path = p.path;
  // CTL0 stays exclusively reserved for the internal panel.
  for (path.ctl = 1; path.ctl < kCtlCount && (busy.ctl & bit(path.ctl)); ++path.ctl) {}
  if (path.ctl == kCtlCount) return false;
  path.count = p.width > kMaxMixerWidth ? 2 : 1;
  // Prefer the first free LM pair outside the panel's active mixers.
  // On single-link panels (OnePlus 13 uses LM0+LM1), LM2/LM3 + MERGE_3D_1 + PP_2 are free
  // and match SM8750 Linux's DP topology (avoiding SM8750 LM4/5 blank-output issue).
  // On dual-link 4-LM panels (LM0..LM3 busy), busy.lm automatically skips to LM4/LM5.
  constexpr unsigned kFirstDpLm = kPanelLinks == 1 ? 2u : 4u;
  for (path.firstLm = kFirstDpLm; path.firstLm < kLmCount; path.firstLm += 2) {
    path.merge = path.firstLm / 2;
    if (!((busy.lm | busy.pp) & (3u << path.firstLm)) && !(busy.merge & bit(path.merge))) break;
  }
  if (path.firstLm == kLmCount) return false;

  unsigned count = 0;
  // DMA4/5 support ordinary linear RGB scanout and stay disjoint from VIG0..3 / DMA0..3.
  for (unsigned i = kDpDmaFirst; i < kPipeCount && count < path.count; ++i)
    if (!(busy.fetch & bit(kPipes[i].activeBit))) path.pipe[count++] = i;
  return count == path.count;
}

bool makeVote(const Connection &c, const Budget &b, Plan &p)
{
  const uint64_t pixelHz = c.mode.pixelHz;
  const uint32_t htotal = c.mode.horizontal.total, vtotal = c.mode.vertical.total;
  const uint32_t vblank = vtotal - p.height;
  const uint64_t fetch = uint64_t(p.width) * pixelHz * 4;

  auto &v = p.vote;
  v.activeBps = roundUp(fetch * p.height, uint64_t(htotal) * vtotal);
  const uint32_t prefill = vblank < 35 ? 35 : vblank;
  v.addedAverageBps = roundUp(fetch * 120 * prefill, uint64_t(htotal) * 100 * vblank);
  v.dpPixelHz = c.mode.pixelHz;
  // In dual-LM split mode (width > kMaxMixerWidth, e.g. 4K60), two layer mixers process the line in parallel.
  const uint32_t mdp = uint32_t(roundUp(uint64_t(p.width / p.path.count) * pixelHz * 105, uint64_t(htotal) * 100));
  v.minimumMdpHz = mdpOpp(mdp);

  const uint64_t ceiling = b.maxAverageBps < kCatalogMaxAverageBps ? b.maxAverageBps : kCatalogMaxAverageBps;
  const uint64_t dpPeak = v.addedAverageBps > kMinDramPeakBps ? v.addedAverageBps : kMinDramPeakBps;
  v.aggregatePeakBps = b.reservedPeakBps > dpPeak ? b.reservedPeakBps : dpPeak;
  const uint64_t panelFloorBps = uint64_t(modes::scanoutAvgKBps(modes::panelMaxMode())) * 1000;
  if (b.reservedAverageBps < panelFloorBps ||
      b.reservedPeakBps < uint64_t(modes::kSplashPeakKBps) * 1000 ||
      b.reservedAverageBps > ceiling || v.addedAverageBps > ceiling - b.reservedAverageBps ||
      v.aggregatePeakBps > b.maxPeakBps || !v.minimumMdpHz || v.minimumMdpHz > b.inheritedMdpHz ||
      b.inheritedMdpHz > b.maxMdpHz || b.inheritedMdpHz > kMaxMdpHz)
    return false;
  v.aggregateAverageBps = b.reservedAverageBps + v.addedAverageBps;
  return true;
}

bool validFrame(Frame f, const Plan &p)
{
  if (!f.stride || f.stride > UINT16_MAX || (f.stride & 63u) || f.mappedBytes > kMaxPages * kDmaPage) return false;
  if (f.flagsStride) {
    if (p.path.count != 1) return false; // tile addressing has no per-pipe crop
    const SurfaceUbwc layout = surfaceUbwcLayout(p.width, p.height);
    return f.stride == layout.row && f.flagsStride == layout.flagsRow && !(f.flagsStride & 63u) &&
           f.flagsStride <= UINT16_MAX && f.flagsBytes == layout.flags && layout.bytes() <= f.mappedBytes;
  }
  return f.stride >= p.width * 4 && uint64_t(f.stride) * p.height <= f.mappedBytes;
}

uint32_t fetchMask(const Pipeline &path)
{
  uint32_t fetch = 0;
  for (unsigned i = 0; i < path.count; ++i) fetch |= bit(kPipes[path.pipe[i]].activeBit);
  return fetch;
}

}  // namespace

Result plan(const Connection &c, const Occupancy &busy, const Budget &budget, Plan &out)
{
  out = {};
  if (!c.sink.manufacturer || !makeTiming(c, out)) return Result::mode;
  Occupancy taken = busy;
  taken.fetch |= budget.reservedFetch;
  if (!choosePipeline(taken, out)) return Result::resources;
  if (!makeVote(c, budget, out)) return Result::budget;
  return Result::ok;
}

bool Backend::valid() const
{
  return current && inspect && read && write && writeMdss && barrier && delayUs && acquire && prepareFrame &&
         sendVideo && idle && retireFrames && release;
}

Result Scanout::inspect(Occupancy &busy) const
{
  uint32_t panelLayers = 0;
  for (unsigned i = 0; i < kCtlCount; ++i) {
    const uint32_t b = ctl(i);
    const uint32_t interfaces = read(b + kCtlIntfActive), layers = read(b + kCtlLayerActive);
    const uint32_t fetch = read(b + kCtlFetchActive), pipes = read(b + kCtlPipeActive);
    const uint32_t merge = read(b + kCtlMerge3dActive), pending = read(b + kCtlFlush);
    const uint32_t wb = read(b + kCtlWbActive), cwb = read(b + kCtlCwbActive);
    const uint32_t dsc = read(b + kCtlDscActive), cdm = read(b + kCtlCdmActive);
    const uint32_t master = read(b + kCtlIntfMaster), reset = read(b + kCtlSwReset);
    if (interfaces > 0xf || master > 0xf || layers > 0xff || merge > 0x3f || fetch == UINT32_MAX ||
        pipes == UINT32_MAX || pending == UINT32_MAX || wb == UINT32_MAX || cwb == UINT32_MAX ||
        dsc == UINT32_MAX || cdm == UINT32_MAX || reset == UINT32_MAX)
      return Result::backend;
    // Require the firmware's panel CTL0 route (single-link command mode on OnePlus 13,
    // or dual-link video mode on dual-DSI panels) using only LM0..LM3 before leasing LM4..LM7.
    if (i == 0) {
      const uint32_t top = read(b + kCtlTop);
      if (top == UINT32_MAX) return Result::backend;
      const bool commandMode = (top & bit(17)) != 0;
      const bool masterOk = kPanelLinks == 1 ? (master == 0 || master == bit(1)) : (master == bit(1));
      if (interfaces != kPanelInterfaces || !masterOk || !layers || (layers & ~kPanelMixerRange) ||
          reset || commandMode != kPanelCommandMode)
        return Result::resources;
      panelLayers = layers;
    } else if ((interfaces | master) & kPanelInterfaces) {
      return Result::resources;
    }
    if (interfaces || master || layers || fetch || pipes || merge || pending || wb || cwb || dsc || cdm || reset)
      busy.ctl |= bit(i);
    busy.intf |= interfaces | master;
    busy.lm |= layers;
    busy.pp |= layers; // fixed LM[n] -> PP[n]
    busy.fetch |= fetch | pipes;
    busy.merge |= merge;
    for (const auto &p : kPipes)
      if (pending & bit(p.flushBit)) busy.fetch |= bit(p.activeBit);
    for (unsigned j = 0; j < kLmCount; ++j)
      if (pending & bit(kLmFlushBit[j])) busy.lm |= bit(j);
    if (pending & bit(23)) {
      const uint32_t mask = read(b + kCtlMerge3dFlush);
      if (mask > 0x3f) return Result::backend;
      busy.merge |= mask;
    }
    if (pending & bit(31)) {
      const uint32_t mask = read(b + kCtlIntfFlush);
      if (mask > 0xf) return Result::backend;
      busy.intf |= mask;
    }
  }
  // Any active primary LM may name a pipe whose CTL bits are transitioning.
  for (unsigned i = 0; i < 4; ++i) {
    if (!(panelLayers & bit(i))) continue;
    for (unsigned stage = 0; stage <= kLmStages; ++stage) {
      const uint32_t offset = stage ? lmStage(stage - 1) + kLmFgSrcSel : kLmBgSrcSel;
      const uint32_t sources = read(lm(i) + offset);
      if (sources == UINT32_MAX) return Result::backend;
      for (unsigned entry = 0; entry < 2; ++entry) {
        const int pipe = stagedPipe(sources, entry, nullptr);
        if (pipe >= 0) busy.fetch |= bit(kPipes[pipe].activeBit);
      }
    }
  }
  // Dormant or transitioning INTFs can be bound with no CTL yet visible.
  for (unsigned i = 0; i < kIntfCount; ++i) {
    const uint32_t b = intf(i);
    const uint32_t en = read(b + kIntfEn), status = read(b + kIntfStatus), mux = read(b + kIntfMux);
    if (en == UINT32_MAX || status == UINT32_MAX || mux == UINT32_MAX) return Result::backend;
    if (kPanelInterfaces & bit(i)) {
      // Video-mode panels run the INTF timing generator; command-mode panels (OnePlus 13 AA569)
      // trigger via PINGPONG/TE and leave TIMING_ENGINE_EN clear while CTL0 owns INTF_1.
      if (!kPanelCommandMode && (!(en & status & 1u) || (mux & 0xf) >= 4)) return Result::resources;
      busy.intf |= bit(i);
    } else if ((en | status) & 1u) {
      busy.intf |= bit(i);
    }
    if ((busy.intf & bit(i)) && (mux & 0xf) < kLmCount) busy.pp |= bit(mux & 0xf);
  }
  return Result::ok;
}

void Scanout::saveMixers()
{
  for (unsigned i = 0; i < active.path.count; ++i) {
    const uint32_t m = lm(active.path.firstLm + i);
    for (unsigned w = 0; w < kMixerWords; ++w) {
      const uint32_t found = read(m + kMixerSavedRegs[w]);
      mixer[i][w] = found;
      writeFailed |= found == UINT32_MAX;
    }
  }
}

void Scanout::stage()
{
  const auto &p = active.path;
  const uint32_t w = active.width / p.count;
  const uint32_t size = pack(active.height, w);
  for (unsigned i = 0; i < p.count; ++i) {
    const auto &pipe = kPipes[p.pipe[i]];
    const uint32_t s = pipe.base, m = lm(p.firstLm + i);
    write(s + kSrc1Addr, 0);
    write(s + kSrc2Addr, 0);
    write(s + kSrc3Addr, 0);
    write(s + kYStride1, 0);
    write(s + kMultirect, 0);
    write(s + kConstColor, 0);
    write(s + kUbwcStatic, 0);
    write(s + kFetchConfig, 0x00000087u);
    write(s + kDangerLut, 0x0003ffffu);
    write(s + kSafeLut, 0x0000fe00u);
    write(s + kCreqLut0, 0x22335777u);
    write(s + kCreqLut1, 0x00112222u);
    write(s + kCdpCntl, 0x00000009u);
    write(s + kQosCtrl, 0x00000001u);
    write(s + kUbwcError, 1u << 31);
    write(s + kOpMode, kPipeOpMode);
    write(s + kSrcFormat, kPipeFormat);
    write(s + kUnpack, kPipeUnpack);
    for (uint32_t ext : kPipePixelExt) {
      write(s + ext, 0);
      write(s + ext + 4, 0);
      write(s + ext + 8, size);
    }
    write(s + kSrcSize, size);
    write(s + kSrcXy, i * w);
    write(s + kOutSize, size);
    write(s + kOutXy, 0);
    const uint32_t opMode = mixer[i][kMixerWords - 1];
    write(m + kLmOpMode, (opMode == UINT32_MAX ? 0 : opMode & ~bit(31)) | (i ? bit(31) : 0));
    write(m + kLmOutSize, size);
    write(m + kLmBorder0, 0);
    write(m + kLmBorder1, 0);
    write(m + kLmBgSrcSel, kNoSource);
    for (unsigned stage = 0; stage < kLmStages; ++stage) {
      const uint32_t st = m + lmStage(stage);
      write(st + kLmFgSrcSel, kNoSource);
      write(st + kLmBlendOp, 0);
      write(st + kLmConstAlpha, 0);
    }
    write(m + lmStage(0) + kLmConstAlpha, kPipeStageAlpha);
    write(m + lmStage(0) + kLmBlendOp, kPipeStageBlend);
    write(m + lmStage(0) + kLmFgSrcSel, (kNoSource & 0xff00u) | pipe.id);
  }

  const auto &t = active.timing;
  write(kIntfDp + kIntfHsyncCtl, t.hsync);
  write(kIntfDp + kIntfVsyncPeriod, t.period);
  write(kIntfDp + kIntfVsyncWidth, t.pulse);
  write(kIntfDp + kIntfDispHctl, t.hctl);
  write(kIntfDp + kIntfActHctl, t.hctl);
  write(kIntfDp + kIntfDispVStart, t.vstart);
  write(kIntfDp + kIntfDispVEnd, t.vend);
  write(kIntfDp + kIntfActVStart, t.vstart);
  write(kIntfDp + kIntfActVEnd, t.activeVend);
  write(kIntfDp + kIntfBorder, 0);
  write(kIntfDp + kIntfUnderflowColor, 0xff);
  write(kIntfDp + kIntfHsyncSkew, 0);
  write(kIntfDp + kIntfPolarity, t.polarity);
  write(kIntfDp + kIntfCountEn, 3);
  const uint32_t intfCfg = read(kIntfDp + kIntfConfig);
  write(kIntfDp + kIntfConfig, ((intfCfg == UINT32_MAX ? 0u : intfCfg) & ~bit(31)) | bit(29) | bit(30));
  write(kIntfDp + kIntfConfig2, bit(4));  // DATA_HCTL_EN only (1 px/clk non-widebus)
  write(kIntfDp + kIntfDataHctl, t.hctl);
  write(kIntfDp + 0x068, 0); // ACTIVE_DATA_HCTL
  write(kIntfDp + kIntfPanelFormat, 0x213f);
  route(true);
}

void Scanout::restoreMixers()
{
  static_assert(kMixerWords == 5);
  for (unsigned i = 0; i < active.path.count; ++i) {
    const uint32_t m = lm(active.path.firstLm + i);
    write(m + kLmBgSrcSel, kNoSource);
    write(m + lmStage(0) + kLmFgSrcSel, kNoSource);
    for (unsigned w = 2; w < kMixerWords; ++w)
      if (mixer[i][w] != UINT32_MAX) write(m + kMixerSavedRegs[w], mixer[i][w]);
  }
}

void Scanout::route(bool enable)
{
  const auto &p = active.path;
  const uint32_t c = ctl(p.ctl);
  const uint32_t lanes = p.count == 2 ? 3 : 1;
  const uint32_t fetch = fetchMask(p);
  const uint32_t merge = kMerge3dBase[p.merge];
  write(merge, 0);
  write(merge + 4, enable && p.count == 2 ? 3 : 0); // H_ROW_INT
  write(kIntfDp + kIntfMux, muxFlags | (enable ? p.firstLm : 0xf));
  write(c + kCtlTop, enable ? 0xf0000000 : 0);
  write(c + kCtlIntfActive, enable ? bit(kDpIntf) : 0);
  write(c + kCtlIntfMaster, 0);
  write(c + kCtlMerge3dActive, enable && p.count == 2 ? bit(p.merge) : 0);
  write(c + kCtlLayerActive, enable ? lanes << p.firstLm : 0);
  write(c + kCtlFetchActive, enable ? fetch : 0);
  write(c + kCtlPipeActive, enable ? fetch : 0);
}

void Scanout::stageFrame(unsigned slot, const Frame &frame)
{
  if (frame.flagsStride) {
    for (const ubwc::Word &w : ubwc::kMdssWords)
      writeFailed |= !io.writeMdss(io.context, w.offset, w.value);
    for (unsigned i = 0; i < active.path.count; ++i) {
      const uint32_t s = kPipes[active.path.pipe[i]].base;
      for (const ubwc::Word &w : ubwc::kPipeWords) write(s + w.offset, w.value);
      write(s + kOpMode, kPipeOpMode | ubwc::kOpModeDecompress);
      write(s + kSrcFormat, (kPipeFormat & ~ubwc::kFormatFrameMask) | ubwc::kFormatFrameUbwc);
      write(s + kSrc2Addr, slotIova(slot));
      write(s + kYStride1, frame.flagsStride);
      write(s + kUbwcError, ubwc::kErrorClear);
      write(s + kSrc0Addr, slotIova(slot) + frame.flagsBytes);
      write(s + kYStride0, frame.stride);
    }
    return;
  }
  for (unsigned i = 0; i < active.path.count; ++i) {
    const uint32_t s = kPipes[active.path.pipe[i]].base;
    write(s + kUnpack, kPipeUnpack);
    write(s + kUbwcStatic, 0);
    write(s + kFetchConfig, 0x00000087u);
    write(s + kCdpCntl, 0x00000009u);
    write(s + kCreqLut0, 0x22335777u);
    write(s + kCreqLut1, 0x00112222u);
    write(s + kOpMode, kPipeOpMode);
    write(s + kSrcFormat, kPipeFormat);
    write(s + kSrc2Addr, 0);
    write(s + kYStride1, 0);
    write(s + kUbwcError, 1u << 31);
    write(s + kSrc0Addr, slotIova(slot));
    write(s + kYStride0, frame.stride);
  }
}

bool Scanout::flush(bool full)
{
  const auto &p = active.path;
  const uint32_t c = ctl(p.ctl);
  uint32_t bits = bit(17);
  for (unsigned i = 0; i < p.count; ++i)
    bits |= bit(kPipes[p.pipe[i]].flushBit);
  if (full) {
    bits |= bit(31);
    write(c + kCtlIntfFlush, bit(kDpIntf));
    if (p.count == 2) {
      bits |= bit(23);
      write(c + kCtlMerge3dFlush, bit(p.merge));
    }
    for (unsigned i = 0; i < p.count; ++i) bits |= bit(kLmFlushBit[p.firstLm + i]);
  }
  io.barrier(io.context);
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if (writeFailed || !current()) return false;
    write(c + kCtlFlush, bits);
    io.barrier(io.context);
    if (writeFailed) return false;
    if (full) return true;
    const uint32_t pending = read(c + kCtlFlush);
    if (pending == UINT32_MAX) return false;
    if ((pending & bits) == bits || pending == 0) return true;
    io.delayUs(io.context, kPollUs);
  }
  return false;
}

bool Scanout::latch(unsigned slot, const Frame &next, uint32_t &frame, bool waitNextFrame) const
{
  constexpr unsigned kPresentPollUs = 250;
  constexpr unsigned kPresentPolls = 200; // 50 ms budget at 250 us resolution
  const unsigned pollUs = waitNextFrame ? kPollUs : kPresentPollUs;
  const unsigned maxPolls = waitNextFrame ? kPolls : kPresentPolls;
  bool sawFlushedFrame = false;
  uint32_t before = 0;
  for (unsigned i = 0; i < maxPolls && current(); ++i) {
    const uint32_t status = read(kIntfDp + kIntfStatus);
    uint32_t sample;
    if (status != UINT32_MAX && (status & 1u) && read(ctl(active.path.ctl) + kCtlFlush) == 0 &&
        io.read(io.context, kIntfDp + kIntfFrameCount, sample)) {
      const uint32_t advance = sample - before;
      if (!waitNextFrame || (sawFlushedFrame && advance && advance < 0x80000000u)) {
        for (unsigned j = 0; j < active.path.count; ++j) {
          const uint32_t s = kPipes[active.path.pipe[j]].base;
          if (read(s + kSrc0Addr) != slotIova(slot) + next.flagsBytes || read(s + kYStride0) != next.stride) return false;
          if (next.flagsStride &&
              (read(s + kSrc2Addr) != slotIova(slot) || read(s + kYStride1) != next.flagsStride))
            return false;
        }
        frame = sample;
        return current();
      }
      sawFlushedFrame = true;
      before = sample;
    } else {
      sawFlushedFrame = false;
    }
    io.delayUs(io.context, pollUs);
  }
  return false;
}

bool Scanout::stopTiming() const
{
  for (unsigned i = 0; i < kPolls; ++i) {
    if (read(kIntfDp + kIntfEn) == 0 && !(read(kIntfDp + kIntfStatus) & 1u)) return true;
    io.delayUs(io.context, kPollUs);
  }
  return false;
}

Result Scanout::unwind(Result error)
{
  revoke();
  if (state == State::staged) {
    phase = "unwind-idle";
    if (videoAttempted && !io.idle(io.context, epoch)) return Result::held;
    videoAttempted = false;
    writeFailed = false;
    phase = "unwind-stop";
    write(kIntfDp + kIntfEn, 0);
    io.barrier(io.context);
    if (writeFailed || !stopTiming()) return Result::held;
    state = State::stopped;
  }
  if (state == State::stopped) {
    // Stop INTF_0 before halting VBIF XIN so DMA finishes cleanly at frame boundary
    // with zero stalled mid-frame transactions left to fault when VBIF unhalts.
    phase = "unwind-retire";
    if (!io.retireFrames(io.context, epoch)) return Result::held;
    state = State::retired;
  }
  if (state == State::retired) {
    writeFailed = false;
    // SM8750 DPU 12.0 CTL_SW_RESET does not self-clear once INTF_0 timing is stopped,
    // and CTL_FLUSH does not clear while INTF_0 is off; unbind active routes directly.
    phase = "unwind-unbind";
    route(false);
    restoreMixers();
    for (unsigned i = 0; i < active.path.count; ++i) write(kPipes[active.path.pipe[i]].base + kSrc0Addr, 0);
    io.barrier(io.context);
    const uint32_t c = ctl(active.path.ctl);
    if (writeFailed || read(kIntfDp + kIntfMux) != (muxFlags | 0xfu) || read(c + kCtlIntfActive) || read(c + kCtlIntfMaster) ||
        read(c + kCtlLayerActive) || read(c + kCtlPipeActive) || read(c + kCtlFetchActive) ||
        read(c + kCtlMerge3dActive))
      return Result::held;
    phase = "unwind-unbind-lm";
    for (unsigned i = 0; i < active.path.count; ++i) {
      const uint32_t m = lm(active.path.firstLm + i);
      if (read(m + kLmBgSrcSel) != kNoSource || read(m + lmStage(0) + kLmFgSrcSel) != kNoSource ||
          read(kPipes[active.path.pipe[i]].base + kSrc0Addr))
        return Result::held;
      for (unsigned w = 2; w < kMixerWords; ++w)
        if (mixer[i][w] != UINT32_MAX && read(m + kMixerSavedRegs[w]) != mixer[i][w]) return Result::held;
    }
    state = State::unbound;
  }
  phase = "unwind-release";
  if (!io.release(io.context, epoch, state == State::unbound)) return Result::held;
  phase = "free";
  state = State::free;
  info = {};
  for (auto &row : mixer)
    for (auto &word : row) word = 0;
  io = {};
  return error;
}

Result Scanout::connect(uint64_t generation, const Connection &c, const Backend &backend)
{
  phase = "busy";
  if (ownsLease()) return Result::busy;
  phase = "gen";
  if (!generation || generation <= epoch) return Result::stale;
  phase = "backend";
  if (!backend.valid()) return Result::backend;
  io = backend;
  Occupancy busy;
  Budget budget;
  phase = "current0";
  if (!io.current(io.context, generation)) {
    io = {};
    return Result::stale;
  }
  phase = "inspect-io";
  const bool ioInspected = io.inspect(io.context, busy, budget);
  if (ioInspected) phase = "inspect-dpu";
  const Result observed = ioInspected ? inspect(busy) : Result::backend;
  if (observed != Result::ok) {
    io = {};
    return observed;
  }
  phase = "plan";
  const Result admit = plan(c, busy, budget, active);
  if (admit != Result::ok) {
    io = {};
    return admit;
  }
  phase = "current1";
  if (!io.current(io.context, generation)) {
    io = {};
    return Result::stale;
  }
  epoch = generation;
  state = State::acquired;
  Frame first;
  phase = "acquire";
  if (!io.acquire(io.context, epoch, active)) return unwind(current() ? Result::backend : Result::stale);
  phase = "current2";
  if (!current()) return unwind(Result::stale);
  phase = "prepare";
  const bool prepared = io.prepareFrame(io.context, epoch, 0, first);
  if (!current()) return unwind(Result::stale);
  if (!prepared || !validFrame(first, active)) return unwind(Result::backend);

  Occupancy verified = busy;
  phase = "recheck";
  const Result rechecked = inspect(verified);
  if (rechecked != Result::ok) return unwind(rechecked);
  const auto &p = active.path;
  if ((verified.ctl & bit(p.ctl)) || (verified.intf & kDpInterfaces) ||
      ((verified.lm | verified.pp) & (3u << p.firstLm)) || (verified.merge & bit(p.merge)) ||
      (verified.fetch & fetchMask(p))) {
    phase = "recheck-busy";
    return unwind(Result::resources);
  }
  phase = "mux";
  const uint32_t mux = read(kIntfDp + kIntfMux);
  if (mux == UINT32_MAX) return unwind(Result::backend);
  if (!current()) return unwind(Result::stale);

  muxFlags = mux & ~0xfu;
  state = State::staged;
  writeFailed = false;
  phase = "save-mixers";
  saveMixers();
  if (writeFailed) return unwind(Result::backend);
  stage();
  stageFrame(0, first);
  phase = "flush";
  if (!flush(true) || !current()) return unwind(current() ? Result::backend : Result::stale);
  phase = "intf-en";
  write(kIntfDp + kIntfEn, 1);
  io.barrier(io.context);
  if (!current()) return unwind(Result::stale);
  if (writeFailed) return unwind(Result::backend);
  videoAttempted = true;
  uint32_t frame;
  phase = "send-video";
  const bool videoOk = io.sendVideo(io.context, epoch);
  if (videoOk) phase = "latch";
  if (!videoOk || !latch(0, first, frame))
    return unwind(current() ? Result::backend : Result::stale);

  phase = "online";
  info = {};
  info.generation = epoch;
  info.sink = c.sink;
  info.mode = c.mode;
  info.timingId = c.timingId ? c.timingId : sm8750dp::kFirstExternalTimingId;
  info.frame = frame;
  info.frontSlot = 0;
  if (c.modeCount && c.modeCount <= sm8750dpd::kMaxHeadModes) {
    info.modeCount = c.modeCount;
    info.activeMode = c.activeMode < c.modeCount ? c.activeMode : 0;
    for (unsigned i = 0; i < c.modeCount; ++i) {
      info.modes[i] = c.modes[i];
      info.timingIds[i] = c.timingIds[i];
    }
  } else {
    info.modeCount = 1;
    info.activeMode = 0;
    info.modes[0] = c.mode;
    info.timingIds[0] = info.timingId;
  }
  state = State::online;
  return Result::ok;
}

Result Scanout::present(uint64_t generation, unsigned slot)
{
  if (generation != epoch || !generation) return Result::stale;
  if (state != State::online) return Result::offline;
  if (!current()) return unwind(Result::stale);
  if (slot >= kSlotCount || slot == info.frontSlot) return Result::busy;
  Frame frame;
  const bool prepared = io.prepareFrame(io.context, epoch, slot, frame);
  if (!current()) return unwind(Result::stale);
  if (!prepared || !validFrame(frame, active)) return Result::backend;
  writeFailed = false;
  stageFrame(slot, frame);
  if (!flush(false) || !latch(slot, frame, info.frame, false)) return unwind(current() ? Result::backend : Result::stale);
  info.frontSlot = uint8_t(slot);
  return Result::ok;
}

Result Scanout::disconnect(uint64_t generation)
{
  if (!generation || generation != epoch) return Result::stale;
  return ownsLease() ? unwind(Result::ok) : Result::ok;
}

sm8750dpd::Head Scanout::head()
{
  if (state != State::online || !current()) return {};
  uint32_t frame;
  const uint32_t status = read(kIntfDp + kIntfStatus);
  if (status == UINT32_MAX || !(status & 1u)) return {};
  if (io.read(io.context, kIntfDp + kIntfFrameCount, frame)) info.frame = frame;
  return current() ? info : sm8750dpd::Head{};
}

}  // namespace sm8750dpu::dp
