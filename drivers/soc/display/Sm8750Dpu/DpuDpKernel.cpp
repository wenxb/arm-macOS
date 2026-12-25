// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// Kernel glue for Sm8750Dpu external DisplayPort INTF_0 scanout.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOLocks.h>
#include <libkern/c++/OSObject.h>
#include <Sm8750Irq.h>
#include "DpuBandwidth.h"
#include "DpuClockRead.h"
#include "DpuCursor.h"
#include "DpuDpKernel.h"
#include "Sm8750DpuFlipClient.h"
#include "SurfacePixels.h"

namespace sm8750dpu::dp {

namespace {

using namespace sm8750dpd;
using sm8750irq::dsb;
using sm8750irq::rd32;
using sm8750irq::wr32;
constexpr uint32_t kVbifHaltRequest = 0x200, kVbifHaltStatus = 0x204;
constexpr unsigned kFirstDpXin = 14;  // SM8750 VBIF XIN 14 = DMA4, XIN 15 = DMA5

IOLock *gLock;
Scanout gScanout;
OSObject *gOwner;
IOService *gService;
bool gPanelReady;
Stream gStream;

IOMemoryMap *mapRange(uint64_t base, uint32_t bytes)
{
  auto *memory = IODeviceMemory::withRange(base, bytes);
  auto *mapping = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  OSSafeReleaseNULL(memory);
  return mapping;
}

uintptr_t map(uint64_t base, uint32_t bytes)
{
  auto *mapping = mapRange(base, bytes);
  return mapping ? mapping->getVirtualAddress() : 0; // shared MMIO, held for this boot profile
}

void delay(void *, unsigned us)
{
  if (us >= 1000) IOSleep(us / 1000);
  if (us % 1000) IODelay(us % 1000);
}

uint32_t rpmhRead(void *base, uint32_t off) { return rd32(uintptr_t(base) + off); }
void rpmhWrite(void *base, uint32_t off, uint32_t value) { wr32(uintptr_t(base) + off, value); }

struct Bandwidth {
  uint32_t addr = 0, unit = 0, saved = 0, target = 0;
  uint16_t width = 0;
  uintptr_t drv = 0;
  bool pending = false;
  bool transportFailed = false;

  bool discover()
  {
    if (drv) return true;
    auto *mapping = mapRange(0x81c60000, Sm8750CmdDbBytes);
    if (!mapping) return false;
    const uintptr_t base = mapping->getVirtualAddress();
    auto *db = static_cast<Sm8750CmdDb *>(IOMallocData(sizeof(Sm8750CmdDb)));
    const Sm8750RpmhIo io{reinterpret_cast<void *>(base), rpmhRead, nullptr, nullptr};
    uint8_t vcd;
    const bool ok = base && db && !Sm8750CmdDbCopy(&io, db) &&
                    !Sm8750CmdDbBcm(db, "MM0", &addr, &unit, &width, &vcd) && unit && width;
    if (db) IOFreeData(db, sizeof(*db));
    mapping->release();
    if (ok) drv = map(0x16520000, 0x10000);
    return drv != 0;
  }

  Sm8750RpmhIo io() const { return {reinterpret_cast<void *>(drv), rpmhRead, rpmhWrite, delay}; }

  bool read(uint32_t &value)
  {
    const auto bus = io();
    Sm8750RpmhResult result{};
    const int rc = Sm8750RpmhReadActive(&bus, addr, &value, &result);
    transportFailed |= rc == Sm8750RpmhTimeout || rc == Sm8750RpmhIoError;
    if (rc)
      IOLog("Sm8750Dpu: dp MM0 read %#x failed (rc=%d step=%u tcs=%u busy=%#x reg=%#x)\n",
            addr, rc, result.step, result.tcs, result.busy, result.reg);
    return !rc && value != UINT32_MAX;
  }

  bool set(uint32_t value)
  {
    const auto bus = io();
    const Sm8750RpmhCmd cmd{addr, value | (1u << 30)};
    Sm8750RpmhResult result{};
    const int rc = Sm8750RpmhWriteActive(&bus, &cmd, 1, 1, &result);
    transportFailed |= rc == Sm8750RpmhTimeout || rc == Sm8750RpmhIoError;
    if (rc)
      IOLog("Sm8750Dpu: dp MM0 write %#x=%#x failed (rc=%d step=%u tcs=%u busy=%#x)\n",
            addr, value | (1u << 30), rc, result.step, result.tcs, result.busy);
    uint32_t actual = 0;
    if (rc || !read(actual)) return false;
    if ((actual ^ value) & 0x3fffffffu) {
      IOLog("Sm8750Dpu: dp MM0 readback mismatch: want=%#x actual=%#x\n", value & 0x3fffffffu, actual);
      return false;
    }
    return true;
  }

  bool raise(const Vote &vote)
  {
    if (transportFailed || !discover() || !read(saved)) return false;
    const uint32_t peak = modes::mm0Field(uint32_t(vote.aggregatePeakBps / 1000), unit, width, 1);
    const uint32_t add = modes::mm0Field(uint32_t(vote.addedAverageBps / 1000), unit, width, 2);
    const uint32_t floor = modes::mm0Field(modes::scanoutAvgKBps(modes::panelMaxMode()), unit, width, 2);
    const uint32_t inherited = clkread::bcmValid(saved) ? clkread::bcmX(saved) : 0;
    const uint32_t inheritedPeak = clkread::bcmValid(saved) ? clkread::bcmY(saved) : 0;
    const uint32_t average = (inherited > floor ? inherited : floor) + add;
    if (!add || !peak || average > Sm8750RpmhBcmVoteMask || peak == Sm8750RpmhBcmVoteMask) return false;
    target = Sm8750BcmCommand(1, 1, average, peak > inheritedPeak ? peak : inheritedPeak);
    pending = true;
    return set(target);
  }

  bool restore()
  {
    if (!pending) return true;
    uint32_t actual;
    if (transportFailed || !read(actual)) return false;
    if ((actual ^ saved) & 0x3fffffffu) {
      if (((actual ^ target) & 0x3fffffffu) || !set(saved & 0x3fffffffu)) return false;
    }
    pending = false;
    return true;
  }
};

struct Live {
  Source source{};
  const Pixels *producer = nullptr;
  uintptr_t mdp = 0, vbif = 0, disp = 0, gcc = 0, mdss = 0;
  void *frames[kSlotCount]{};
  uint32_t stride = 0, width = 0, height = 0, haltMask = 0, slotBytes = 0;
  bool querying = false, queryBusy = false;
  bool dmaPinned = false, streamAttempted = false, haltRequested = false, haltAcknowledged = false;
  char failDetail[128] = "none";
  uint32_t lastMdpHz = 0;
  Bandwidth bandwidth;

  uint32_t clocks(uint64_t reg) const
  {
    if (reg == kGcc + kGccDispAhb) return rd32(gcc);
    if (reg == kGcc + kGccDispHfAxi) return rd32(gcc + kGccDispHfAxi - kGccDispAhb);
    if (reg >= kDispCc && reg < kDispCc + 0xd000) return rd32(disp + reg - kDispCc);
    return UINT32_MAX;
  }

  ClockGate gate() const
  {
    ClockGate g;
    g.gccDispAhb = clocks(kGcc + kGccDispAhb);
    if (!branchOn(g.gccDispAhb) && !branchHwGated(g.gccDispAhb)) return g;
    g.gdsc = clocks(kDispCc + kCcMdssGdsc);
    g.ahb = clocks(kDispCc + kCcAhb);
    g.mdp = clocks(kDispCc + kCcMdp);
    g.nonGdscAhb = clocks(kDispCc + kCcNonGdscAhb);
    g.readable = gdscOn(g.gdsc) && branchOn(g.ahb) && branchOn(g.mdp);
    return g;
  }

  bool inspect(Budget &budget)
  {
    if (!gcc) {
      const auto base = map(kGcc + (kGccDispAhb & ~4095u), 4096);
      if (base) gcc = base + (kGccDispAhb & 4095u);
    }
    if (!disp) disp = map(kDispCc, 0xd000);
    if (!mdp) mdp = map(kMdp, kMdpBytes);
    if (!vbif) vbif = map(kVbif, 4096);
    if (!mdss) mdss = map(kMdss, 4096);
    if (!mdp || !vbif || !disp || !gcc || !mdss) {
      snprintf(failDetail, sizeof failDetail, "map(m=%d v=%d d=%d g=%d u=%d)", mdp != 0, vbif != 0, disp != 0, gcc != 0, mdss != 0);
      return false;
    }
    if (dpDmaHealth(true) != kIOReturnSuccess) {
      snprintf(failDetail, sizeof failDetail, "dma(%s)", dpDmaHealthDetail());
      return false;
    }
    const auto clk = clkread::capture(gate(), [this](uint64_t reg) { return clocks(reg); });
    const auto rate = clk.mdpHz;
    lastMdpHz = uint32_t(rate);
    if (!rate || rate > 575001000) {
      snprintf(failDetail, sizeof failDetail, "mdp(%s/%s rate=%llu)", clk.status, clk.pllStatus, (unsigned long long)rate);
      return false;
    }
    budget = {uint64_t(modes::scanoutAvgKBps(modes::panelMaxMode())) * 1000,
              uint64_t(modes::kSplashPeakKBps) * 1000,
              uint32_t(rate > 575000000 ? 575000000 : rate),
              18900000000ull, 28500000000ull, 575000000, 0};
    return true;
  }

  bool acquire(const Plan &plan)
  {
    stride = (plan.width * 4 + 63u) & ~63u;
    width = plan.width;
    height = plan.height;
    const uint32_t compressed = uint32_t(surfaceUbwcBytes(width, height));
    slotBytes = compressed > stride * height ? compressed : stride * height;
    haltMask = 0;
    for (unsigned i = 0; i < plan.path.count; ++i)
      haltMask |= 1u << (kFirstDpXin + kPipes[plan.path.pipe[i]].id - 4);
    if (!vbifReady()) {
      snprintf(failDetail, sizeof failDetail, "vbif-not-ready");
      return false;
    }
    const auto halt = rd32(vbif + kVbifHaltRequest), status = rd32(vbif + kVbifHaltStatus);
    if ((halt | status) & haltMask) {
      snprintf(failDetail, sizeof failDetail, "vbif-halt(%#x/%#x m=%#x)", halt, status, haltMask);
      return false;
    }
    if (!bandwidth.raise(plan.vote)) {
      snprintf(failDetail, sizeof failDetail, "mm0-raise(saved=%#x tgt=%#x tf=%u)", bandwidth.saved, bandwidth.target,
               bandwidth.transportFailed ? 1u : 0u);
      return false;
    }
    streamAttempted = true;
    if (!source.configure(source.context, plan.vote.dpPixelHz, plan.stream)) {
      snprintf(failDetail, sizeof failDetail, "dp-configure(pclk=%u)", plan.vote.dpPixelHz);
      return false;
    }
    dmaPinned = true;
    for (unsigned i = 0; i < kSlotCount; ++i)
      if (!mapDpDma(i, slotBytes, frames[i])) {
        snprintf(failDetail, sizeof failDetail, "map-dma(slot=%u bytes=%u %s)", i, slotBytes, dpDmaHealthDetail());
        return false;
      }
    if (gStream == Stream::pattern) {
      constexpr uint32_t bars[] = {0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0};
      auto *pixels = static_cast<uint32_t *>(frames[0]);
      for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
          pixels[y * (stride / 4) + x] = bars[x * 8 / width];
    }
    return true;
  }

  bool prepare(unsigned slot, Frame &frame)
  {
    if (slot >= kSlotCount || !frames[slot]) return false;
    if (producer) {
      const auto &p = *producer;
      if (p.flagsStride) {
        const SurfaceUbwc layout = surfaceUbwcLayout(width, height);
        if (!p.address || p.width != width || p.height != height ||
            p.stride != layout.row || p.flagsStride != uint32_t(layout.flagsRow) ||
            p.flagsBytes != uint32_t(layout.flags) || uint64_t(p.bytes) != layout.bytes() ||
            p.bytes > slotBytes)
          return false;
        memcpy(frames[slot], p.address, p.bytes);
        cleanDpDma(frames[slot], p.bytes);
        frame = {p.stride, p.bytes, p.flagsStride, p.flagsBytes};
        return true;
      }
      if (!p.address || p.stride < width * 4 || uint64_t(p.stride) * height != p.bytes) return false;
      const auto *src = static_cast<const uint8_t *>(p.address);
      auto *dst = static_cast<uint8_t *>(frames[slot]);
      if (p.stride == stride) {
        memcpy(dst, src, size_t(stride) * height);
      } else {
        for (unsigned y = 0; y < height; ++y)
          memcpy(dst + y * stride, src + y * p.stride, width * 4);
      }
    }
    cleanDpDma(frames[slot], stride * height);
    frame = {stride, stride * height};
    return true;
  }

  bool vbifReady() const
  {
    const uint32_t axi = clocks(kGcc + kGccDispHfAxi);
    const ClockGate g = gate();
    // Live SM8750 register capture on disconnect while panel is blank/static:
    //   GCC_DISP_HF_AXI_CLK = 0x8a200001 (CLK_OFF=1, CLK_ENABLE=1, HW-idled without bit 1),
    //   DISP_CC_MDSS_GDSC   = 0xfa22f800 (PWR_ON=1),
    //   DISP_CC_MDSS_AHB    = 0x08000001 (CLK_OFF=0),
    //   DISP_CC_MDSS_MDP    = 0x08000001 (CLK_OFF=0).
    // VBIF MMIO sits behind MDSS GDSC + AHB + MDP; AXI CBCR stays SW-enabled (bit 0) and
    // self-gates CLK_OFF=1 whenever no DPU master is fetching.
    auto clkUsable = [](uint32_t cbcr) {
      return cbcr != UINT32_MAX && (branchOn(cbcr) || (cbcr & (kCbcrEnable | kCbcrHwCtl)) != 0);
    };
    const bool mdss = gdscOn(g.gdsc) && clkUsable(g.ahb) && clkUsable(g.mdp);
    return clkUsable(axi) && mdss;
  }

  bool retire()
  {
    if (!vbifReady()) {
      snprintf(failDetail, sizeof failDetail, "retire-vbif");
      return false;
    }
    const auto reg = vbif + kVbifHaltRequest;
    const auto before = rd32(reg);
    if (before == UINT32_MAX) {
      snprintf(failDetail, sizeof failDetail, "retire-rd-ff");
      return false;
    }
    haltRequested = true;
    wr32(reg, before | haltMask);
    dsb();
    const uint32_t requested = rd32(reg);
    if (requested == UINT32_MAX || (requested & haltMask) != haltMask) {
      snprintf(failDetail, sizeof failDetail, "retire-req(%#x/%#x)", requested, haltMask);
      return false;
    }
    for (unsigned i = 0; i < 100; ++i) {
      const auto status = rd32(vbif + kVbifHaltStatus);
      if (status != UINT32_MAX && (status & haltMask) == haltMask) {
        haltAcknowledged = true;
        return true;
      }
      delay(nullptr, 1000);
    }
    snprintf(failDetail, sizeof failDetail, "retire-timeout(req=%#x st=%#x m=%#x)",
             rd32(reg), rd32(vbif + kVbifHaltStatus), haltMask);
    return false;
  }

  bool release(bool wasStaged)
  {
    if (dmaPinned) {
      bool quiescent = !wasStaged;
      if (wasStaged && haltAcknowledged && vbifReady()) {
        const auto request = rd32(vbif + kVbifHaltRequest), status = rd32(vbif + kVbifHaltStatus);
        quiescent = request != UINT32_MAX && status != UINT32_MAX && (request & status & haltMask) == haltMask;
      }
      if (!retireDpDma(quiescent)) {
        snprintf(failDetail, sizeof failDetail, "release-dma(q=%u %s)", quiescent ? 1u : 0u, dpDmaHealthDetail());
        return false;
      }
    }
    dmaPinned = false;
    for (auto &p : frames) p = nullptr;
    slotBytes = 0;
    // Unhalt VBIF XIN immediately after DMA pages are retired while MDSS clocks & MM0 vote
    // are still held, before unconfiguring the stream or dropping the bandwidth vote.
    if (haltRequested) {
      if (!vbifReady()) {
        const ClockGate g = gate();
        snprintf(failDetail, sizeof failDetail, "release-vbif(axi=%#x ahb=%#x gdsc=%#x dahb=%#x mdp=%#x)",
                 clocks(kGcc + kGccDispHfAxi), g.gccDispAhb, g.gdsc, g.ahb, g.mdp);
        return false;
      }
      const auto reg = vbif + kVbifHaltRequest;
      const auto before = rd32(reg);
      if (before == UINT32_MAX) {
        snprintf(failDetail, sizeof failDetail, "release-unhalt-ff");
        return false;
      }
      wr32(reg, before & ~haltMask);
      dsb();
      const uint32_t reqNow = rd32(reg), stNow = rd32(vbif + kVbifHaltStatus);
      if ((reqNow | stNow) & haltMask) {
        snprintf(failDetail, sizeof failDetail, "release-unhalt(%#x/%#x m=%#x)", reqNow, stNow, haltMask);
        return false;
      }
      haltRequested = false;
      haltAcknowledged = false;
    }
    if (streamAttempted && !source.unconfigure(source.context)) {
      snprintf(failDetail, sizeof failDetail, "release-unconfig");
      return false;
    }
    streamAttempted = false;
    if (!bandwidth.restore()) {
      snprintf(failDetail, sizeof failDetail, "release-mm0(saved=%#x tgt=%#x tf=%u)",
               bandwidth.saved, bandwidth.target, bandwidth.transportFailed ? 1u : 0u);
      return false;
    }
    return true;
  }
};

Live gLive;
uint32_t gHeldPipes = 0;

const Backend kBackend{
  &gLive,
  [](void *p, uint64_t gen) {
    auto &s = *static_cast<Live *>(p);
    if (!s.source.current(s.source.context, gen)) {
      snprintf(s.failDetail, sizeof s.failDetail, "ticket-lost");
      return false;
    }
    const auto health = dpDmaHealth(!s.querying);
    s.queryBusy = health == kIOReturnBusy;
    if (health != kIOReturnSuccess)
      snprintf(s.failDetail, sizeof s.failDetail, "dma-health(%#x %s)", unsigned(health), dpDmaHealthDetail());
    return health == kIOReturnSuccess;
  },
  [](void *p, Occupancy &, Budget &budget) { return static_cast<Live *>(p)->inspect(budget); },
  [](void *p, uint32_t reg, uint32_t &value) {
    auto &s = *static_cast<Live *>(p);
    if (reg >= kMdpBytes || (reg & 3) || !s.gate().readable) return false;
    value = rd32(s.mdp + reg);
    return true;
  },
  [](void *p, uint32_t reg, uint32_t value) {
    auto &s = *static_cast<Live *>(p);
    if (reg >= kMdpBytes || (reg & 3) || !s.gate().readable) return false;
    wr32(s.mdp + reg, value);
    return true;
  },
  [](void *p, uint32_t reg, uint32_t value) {
    auto &s = *static_cast<Live *>(p);
    if (reg >= 4096 || (reg & 3) || !s.mdss || !s.gate().readable) return false;
    wr32(s.mdss + reg, value);
    return true;
  },
  [](void *) { dsb(); },
  delay,
  [](void *p, uint64_t gen, const Plan &plan) {
    IOLog("Sm8750Dpu: dp connect gen=%llu acquire %ux%u ctl%u lm%u count=%u pclk=%u\n",
          (unsigned long long)gen, plan.width, plan.height, plan.path.ctl, plan.path.firstLm,
          plan.path.count, plan.vote.dpPixelHz);
    return static_cast<Live *>(p)->acquire(plan);
  },
  [](void *p, uint64_t, unsigned slot, Frame &frame) { return static_cast<Live *>(p)->prepare(slot, frame); },
  [](void *p, uint64_t gen) {
    IOLog("Sm8750Dpu: dp connect gen=%llu sendVideo\n", (unsigned long long)gen);
    const auto &s = static_cast<Live *>(p)->source;
    return s.video(s.context);
  },
  [](void *p, uint64_t) { const auto &s = static_cast<Live *>(p)->source; return s.idle(s.context); },
  [](void *p, uint64_t) { return static_cast<Live *>(p)->retire(); },
  [](void *p, uint64_t, bool wasStaged) { return static_cast<Live *>(p)->release(wasStaged); },
};

}  // namespace

bool startDpScanout(IOService *service)
{
  gStream = streamProfile(sm8750irq::bootArg);
  if (service) gService = service;
  if (gStream != Stream::off && !gLock) gLock = IOLockAlloc();
  return gLock != nullptr;
}

bool dpScanoutEnabled()
{
  return gLock != nullptr;
}

void dpPanelReady()
{
  __atomic_store_n(&gPanelReady, true, __ATOMIC_RELEASE);
}

IOReturn dpScanoutRequest(void *request, const void *connection, const void *sourceOrPixels, OSObject *owner)
{
  if (!gLock) return kIOReturnUnsupported;
  auto *r = static_cast<Request *>(request);
  if (!r || !valid(*r)) return kIOReturnBadArgument;
  if (!IOLockTryLock(gLock)) return kIOReturnBusy;
  OSObject *release = nullptr;
  IOReturn status = kIOReturnSuccess;
  char publishStatus[224] = "";
  r->head = {};
  r->result = Result::offline;
  switch (r->action) {
  case Action::query: {
    const bool wasOnline = gScanout.isOnline();
    gLive.querying = true;
    gLive.queryBusy = false;
    if (wasOnline) snprintf(gLive.failDetail, sizeof gLive.failDetail, "intf-or-state");
    r->head = gScanout.head();
    gLive.querying = false;
    if (gLive.queryBusy) status = kIOReturnBusy;
    else if (!r->head.generation) {
      if (wasOnline) {
        const uint32_t intfSt = gLive.mdp && gLive.gate().readable ? rd32(gLive.mdp + kIntfBase + kIntfStatus) : UINT32_MAX;
        const uint32_t intfFr = gLive.mdp && gLive.gate().readable ? rd32(gLive.mdp + kIntfBase + kIntfFrameCount) : UINT32_MAX;
        IOLog("Sm8750Dpu: dp query revoked: detail=%s intfSt=%#x frame=%u\n", gLive.failDetail, intfSt, intfFr);
      }
      gScanout.revoke();
    }
    r->result = r->head.generation ? Result::ok : Result::offline;
    break;
  }
  case Action::connect: {
    const auto *source = static_cast<const Source *>(sourceOrPixels);
    if (!connection || !source || !source->current || !source->configure || !source->video ||
        !source->idle || !source->unconfigure || !owner) {
      status = kIOReturnBadArgument;
      break;
    }
    if (!__atomic_load_n(&gPanelReady, __ATOMIC_ACQUIRE) || gOwner) {
      r->result = Result::busy;
      break;
    }
    owner->retain();
    gOwner = owner;
    gLive.source = *source;
    snprintf(gLive.failDetail, sizeof gLive.failDetail, "none");
    const auto &conn = *static_cast<const Connection *>(connection);
    r->result = gScanout.connect(r->generation, conn, kBackend);
    snprintf(publishStatus, sizeof publishStatus, "%s gen=%llu %ux%u@%ukHz phase=%s mdp=%uMHz detail=%s",
             r->result == Result::ok ? "online" : "refused", (unsigned long long)r->generation,
             conn.mode.horizontal.active, conn.mode.vertical.active, conn.mode.pixelHz / 1000,
             gScanout.lastPhase(), gLive.lastMdpHz / 1000000, gLive.failDetail);
    IOLog("Sm8750Dpu: dp connect done: %s\n", publishStatus);
    if (r->result == Result::ok && gLive.mdp && gLive.gate().readable) {
      const uint32_t ctl1 = kCtlBase + kCtlStride;
      const uint32_t lm2 = kLmBase + kLmStride * 2;
      const uint32_t dma4 = kPipes[8].base;
      IOLog("Sm8750Dpu: dp hw: top=%#x ctl1(top=%#x intf=%#x lm=%#x fetch=%#x fl=%#x) intf0(en=%#x cfg=%#x cfg2=%#x mux=%#x st=%#x fr=%u ln=%u) lm2(op=%#x out=%#x s0=%#x/%#x/%#x) dma4(src0=%#x str=%u fmt=%#x err=%#x)\n",
            rd32(gLive.mdp + kTopIntrStatus),
            rd32(gLive.mdp + ctl1 + kCtlTop), rd32(gLive.mdp + ctl1 + kCtlIntfActive),
            rd32(gLive.mdp + ctl1 + kCtlLayerActive), rd32(gLive.mdp + ctl1 + kCtlFetchActive),
            rd32(gLive.mdp + ctl1 + kCtlFlush),
            rd32(gLive.mdp + kIntfBase + kIntfEn), rd32(gLive.mdp + kIntfBase + kIntfConfig),
            rd32(gLive.mdp + kIntfBase + kIntfConfig2), rd32(gLive.mdp + kIntfBase + kIntfMux),
            rd32(gLive.mdp + kIntfBase + kIntfStatus), rd32(gLive.mdp + kIntfBase + kIntfFrameCount),
            rd32(gLive.mdp + kIntfBase + kIntfLineCount),
            rd32(gLive.mdp + lm2 + kLmOpMode), rd32(gLive.mdp + lm2 + kLmOutSize),
            rd32(gLive.mdp + lm2 + lmStage(0) + kLmFgSrcSel), rd32(gLive.mdp + lm2 + lmStage(0) + kLmBlendOp),
            rd32(gLive.mdp + lm2 + lmStage(0) + kLmConstAlpha),
            rd32(gLive.mdp + dma4 + kSrc0Addr), rd32(gLive.mdp + dma4 + kYStride0),
            rd32(gLive.mdp + dma4 + kSrcFormat), rd32(gLive.mdp + dma4 + kUbwcError));
    }
    break;
  }
  case Action::present: {
    if (!gOwner || gOwner != owner || gStream != Stream::desktop || !sourceOrPixels) {
      status = kIOReturnNotPermitted;
      break;
    }
    const auto head = gScanout.head();
    if (!head.generation || head.generation != r->generation) {
      r->result = Result::stale;
      break;
    }
    gLive.producer = static_cast<const Pixels *>(sourceOrPixels);
    r->slot = head.frontSlot ^ 1;
    r->result = gScanout.present(r->generation, r->slot);
    gLive.producer = nullptr;
    break;
  }
  case Action::disconnect:
    if (gOwner && gOwner != owner) {
      status = kIOReturnNotPermitted;
      break;
    }
    snprintf(gLive.failDetail, sizeof gLive.failDetail, "none");
    r->result = gScanout.disconnect(r->generation);
    snprintf(publishStatus, sizeof publishStatus, "disconnect gen=%llu res=%u phase=%s detail=%s",
             (unsigned long long)r->generation, unsigned(r->result), gScanout.lastPhase(), gLive.failDetail);
    IOLog("Sm8750Dpu: dp %s\n", publishStatus);
    break;
  default:
    status = kIOReturnBadArgument;
    break;
  }
  if (!gScanout.ownsLease()) {
    release = gOwner;
    gOwner = nullptr;
    gLive.source = {};
  }
  __atomic_store_n(&gHeldPipes, gScanout.heldPipes(), __ATOMIC_RELEASE);
  IOLockUnlock(gLock);
  if (gService && publishStatus[0]) gService->setProperty("sm8750-dpu-dp-status", publishStatus);
  OSSafeReleaseNULL(release);
  return status;
}

bool dpScanoutHoldsPipe(unsigned pipe)
{
  return (__atomic_load_n(&gHeldPipes, __ATOMIC_ACQUIRE) >> pipe) & 1u;
}

}  // namespace sm8750dpu::dp
