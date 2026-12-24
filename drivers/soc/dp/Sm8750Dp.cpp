// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Dp: USB-C DisplayPort Alt Mode controller for OnePlus 13 (SM8750).
// Supports direct DisplayPort sinks and USB-C-to-HDMI branch devices / multi-port docks
// (Pin C/E 4-lane and Pin D/F 2-lane + USB2/Ethernet host coexistence), routing SBU/AUX
// through ErhaiPump's WCD9395 USBSS switch and scanning out on Sm8750Dpu INTF_0.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <Sm8750AdspContract.h>
#include <Sm8750PowerContract.h>
#include <Sm8750UsbcArbiter.h>
#include "DpSurvey.h"
#include "DpPort.h"
#include "DpAuxEngine.h"
#include "DpExternalModes.h"
#include "DpConnector.h"
#include "DpSleepGate.h"
#include "DpSm8750.h"
#include "DpSm8750Kernel.h"
#include "DpSession.h"
#include "../display/Sm8750Dpu/DpuDpKernel.h"

using namespace sm8750dp;

extern "C" {
volatile int32_t sm8750_dp_stage = 0;
}

namespace {

struct Args {
  uint32_t level, survey, raw, delay, train;
  bool hwGatedAhb;
};
Args gArgs;

uint32_t bootArg(const char *name, uint32_t fallback)
{
  uint32_t v = fallback;
  if (!PE_parse_boot_argn(name, &v, sizeof v)) v = fallback;
  return v;
}

void readArgs()
{
  gArgs.level = bootArg("sm8750-dp", 2);
  gArgs.train = gArgs.level > 1 ? bootArg("sm8750-dp-train", 1) : 0;
  gArgs.survey = bootArg("sm8750-dp-survey", 1);
  gArgs.raw = bootArg("sm8750-dp-raw", 16);
  if (gArgs.raw > 1000) gArgs.raw = 1000;
  gArgs.delay = bootArg("sm8750-dp-delay", 0);
  if (gArgs.delay > 600) gArgs.delay = 600;
  const uint32_t dpu = bootArg("sm8750-dpu", 2);
  gArgs.hwGatedAhb = bootArg("sm8750-dpu-ahb-vote", dpu >= 2 ? 1 : 0) == 1;
}

void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void note(const char *fmt, ...)
{
  char line[480];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  IOLog("Sm8750Dp: %s\n", line);
}

void stage(int32_t value, const char *what)
{
  sm8750_dp_stage = value;
  note("%s %d: %s", value < 0 ? "FAILED at stage" : "stage", value < 0 ? -value : value, what);
}

uint64_t nowMs()
{
  uint64_t ns = 0;
  absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
  return ns / 1000000;
}

bool dpSleepBlocked(bool joined)
{
  bool disabled = false;
  if (bootArg("sm8750-sleep", 0) == 1) {
    IOService *root = IOService::getPMRootDomain();
    OSObject *value = root ? root->copyProperty("SleepDisabled") : nullptr;
    disabled = value == kOSBooleanTrue;
    if (value) value->release();
  }
  return sm8750dp::sleepGateRefuses(bootArg("sm8750-sleep", 0) == 1, joined, bootArg("sm8750-sleep-cancel", 0) == 1, disabled);
}

bool liveWitness(uint64_t epoch, uint8_t orientation)
{
  const int gpio = dpBoardOrientation();
  Sm8750UsbcDpObservation sample{};
  sm8750_usbc_dp_observation(&sample);
  return sample.epoch == epoch && dpWitness(sample, nowMs(), gpio, orientation);
}

inline uint32_t rd32(uintptr_t a)
{
  uint32_t v;
  __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
  return v;
}

struct Page {
  uint64_t pa;
  IOMemoryMap *map;
  uintptr_t va;
};
constexpr unsigned kMaxPages = 48;
Page gPages[kMaxPages];
unsigned gPageCount, gMapFailures;
uint64_t gLoads;

uintptr_t pageVa(uint64_t pa)
{
  const uint64_t base = pa & ~0xfffull;
  for (unsigned i = 0; i < gPageCount; ++i)
    if (gPages[i].pa == base) return gPages[i].va;
  if (gPageCount == kMaxPages) return 0;
  IODeviceMemory *m = IODeviceMemory::withRange(base, 0x1000);
  IOMemoryMap *map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  if (m) m->release();
  if (!map) return 0;
  gPages[gPageCount] = {base, map, uintptr_t(map->getVirtualAddress())};
  return gPages[gPageCount++].va;
}

uint32_t load(uint64_t pa)
{
  const uintptr_t va = pageVa(pa);
  if (!va) {
    ++gMapFailures;
    return 0xffffffffu;
  }
  ++gLoads;
  return rd32(va + uintptr_t(pa & 0xfff));
}

void unmapAll()
{
  for (unsigned i = 0; i < gPageCount; ++i) gPages[i].map->release();
  gPageCount = 0;
}

const char *onOff(uint32_t cbcr) { return sm8750dpu::branchOn(cbcr) ? "on" : "off"; }

const char *scanoutResultName(sm8750dpd::Result result)
{
  using sm8750dpd::Result;
  switch (result) {
    case Result::offline: return "Sm8750Dpu has no DP scanout (its arena is off this boot)";
    case Result::ok: return "accepted";
    case Result::stale: return "generation retired during connect";
    case Result::busy: return "scanout busy (panel not ready or lock taken)";
    case Result::mode: return "timing does not fit (wide bus, link cap, refresh)";
    case Result::resources: return "DPU path taken (CTL, LM pair, MERGE_3D, or free pipe)";
    case Result::budget: return "MDP clock or bandwidth vote cannot carry it beside panel";
    case Result::backend: return "provider or DPU failed while bringing it up";
    case Result::held: return "previous lease still held";
  }
  return "?";
}
constexpr unsigned kConnectTries = 4;

void reportGate(const Survey &s)
{
  const sm8750dpu::ClockGate &g = s.mdss;
  note("gate: %s (gcc disp ahb %08x, dispcc mdss gdsc %08x ahb %08x mdp %08x)", g.why, g.gccDispAhb, g.gdsc, g.ahb, g.mdp);
  if (!s.clocks.read) return;
  const DpClocks &c = s.clocks;
  note("dispcc dp branches: aux %08x (%s) link %08x (%s) link_intf %08x (%s) pixel0 %08x (%s)",
       c.aux, onOff(c.aux), c.link, onOff(c.link), c.linkIntf, onOff(c.linkIntf), c.pixel0, onOff(c.pixel0));
}

void reportCtrl(const Survey &s)
{
  const DpCtrl &d = s.ctrl;
  if (!d.core) {
    note("dp controller: %s", d.why);
    return;
  }
  const Version v = hwVersion(d.hwVersion);
  note("dp ahb: hw version %08x (%u.%u.%u), phy ctrl %08x, clk active %08x; aux ctrl %08x",
       d.hwVersion, v.major, v.minor, v.step, d.phyCtrl, d.clkActive, d.auxCtrl);
}

void reportPhy(const Survey &s)
{
  if (!s.phy.read) {
    note("qmp: not read (usb3 phy gdsc %08x, aux %08x, com_aux %08x)", s.usb.phyGdsc, s.usb.aux, s.usb.comAux);
    return;
  }
  const DpPhy &p = s.phy;
  char pd[64];
  pdCtlText(p.pdCtl, pd, sizeof pd);
  note("qmp dp_com: mode %08x (%s), typec %08x; dp pd_ctl %08x (%s: %s)",
       p.com.phyMode, sm8750usbhost::qmpModeName(p.com.phyMode), p.com.typec, p.pdCtl, pd, pdCtlVerdict(p.pdCtl));
}

void reportPath(const Survey &s, char *summary, size_t size)
{
  const SecondPath &p = s.path;
  if (!p.read) {
    snprintf(summary, size, "dpu not read");
    return;
  }
  const PathView v = viewPath(p);
  if (!v.readable) {
    snprintf(summary, size, "dpu resource state unknown");
    return;
  }
  note("dpu: panel ctl%d (intf %#x, lm %#x); dp ctl%d lm pair %d merge_3d1 %s intf0 %s",
       v.panelCtl, v.panelIntfs, v.panelLms, v.dpCtl, v.dpLmPair,
       v.merge3d1Free ? "free" : "taken", v.intf0Running ? "running" : v.intf0Free ? "free" : "taken");
  snprintf(summary, size, "panel ctl%d lm %#x; dp ctl%d lm pair %d merge_3d1 %s intf0 %s", v.panelCtl, v.panelLms,
           v.dpCtl, v.dpLmPair, v.merge3d1Free ? "free" : "taken",
           v.intf0Running ? "running" : v.intf0Free ? "free" : "taken");
}

} // namespace

class Sm8750Dp : public IOService {
  OSDeclareDefaultStructors(Sm8750Dp)

  static constexpr unsigned kRing = 16;
  IOSimpleLock *fLock = nullptr;
  Sm8750PortEvent fRing[kRing];
  DpConnector fConnector;
  bool fTrainingAvailable = false;
  sm8750dpd::Stream fStream = sm8750dpd::Stream::off;
  IOLock *fStreamLock = nullptr;
  IOService *fDpu = nullptr;
  DpAuxEngine *fAux = nullptr;
  StreamSession fSession;
  DpTrainingTicket fTicket;
  DpDiscovery fDiscovery;
  DpLink fLink{};
  sm8750dpd::Sink fSink;
  DpExternalModes fModes;
  uint64_t fNextConnect = 0;
  unsigned fConnectRetries = 0, fConnectTries = 0;
  bool fStreamOnline = false;
  uint32_t fActiveTimingId = 0, fRequestedTimingId = 0;
  uint32_t fFrame = 0;
  uint64_t fLastFrameMs = 0, fFrameReportDue = 0;
  unsigned fHead = 0, fCount = 0;
  uint32_t fDropped = 0, fDroppedLogged = 0;
  PortState fPorts[kPorts];
  uint32_t fEvents = 0, fInvalid = 0;
  bool fResurveyed = false;
  DpComboPhy *fCombo = nullptr;
  sm8750dp::SleepGate fSleep;
  bool fPowerJoined = false;
  PortEvent fLastRoute{};
  DpTrainingTicket fLastTicket;
  bool fHaveLast = false, fKeepUsb2 = true, fRefused = false;
  unsigned fAppliedLevel = 0;
  uint32_t fAppliedKey = ~0u;
  int32_t fLanes = 0;
  const char *fLevelWhy = "";
  uint64_t fReportedEpoch = ~0ull;
  uint32_t fReported = ~0u;

  static void thread(void *self, wait_result_t);
  unsigned liveLevel();
  void reportPlan(const DpAuxEngine &aux, unsigned level);
  static void portEvent(void *context, const Sm8750PortEvent *event);
  void run();
  void runSurvey(bool full);
  void handle(const Sm8750PortEvent &e);
  bool trainLink(const PortEvent &e, DpAuxEngine &aux, const DpTrainingTicket &ticket);
  void logRaw(const Sm8750PortEvent &e);
  void publishPort(unsigned port);
  void connectStream();
  bool drainStream();
  bool serviceStream();
  IOReturn scanout(sm8750dpd::Request &, const void *connection = nullptr, const void *data = nullptr);

 public:
  IOService *probe(IOService *provider, SInt32 *score) override;
  bool start(IOService *provider) override;
  IOReturn setPowerState(unsigned long state, IOService *device) override;
  using IOService::callPlatformFunction;
  IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) override;
};

OSDefineMetaClassAndStructors(Sm8750Dp, IOService)

IOService *Sm8750Dp::probe(IOService *provider, SInt32 *score)
{
  readArgs();
  if (!gArgs.level || !OSDynamicCast(IOPlatformExpertDevice, provider)) return nullptr;
  return IOService::probe(provider, score);
}

bool Sm8750Dp::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  note("start: sm8750-dp=%u train=%u survey=%u (WCD9395 USBSS via ErhaiPump)",
       gArgs.level, gArgs.train, gArgs.survey);
  setProperty("sm8750-dp", gArgs.level, 32);
  fLock = IOSimpleLockAlloc();
  if (!fLock) {
    stage(-1, "no port lock");
    return true;
  }
  fStream = sm8750dpd::streamProfile(bootArg);
  if (fStream != sm8750dpd::Stream::off) {
    fStreamLock = IOLockAlloc();
    if (!fStreamLock) fStream = sm8750dpd::Stream::off;
  }
  thread_t t = nullptr;
  retain();
  if (kernel_thread_start(&Sm8750Dp::thread, this, &t) != KERN_SUCCESS) {
    stage(-1, "no thread");
    IOSimpleLockFree(fLock);
    fLock = nullptr;
    if (fStreamLock) IOLockFree(fStreamLock);
    fStreamLock = nullptr;
    fStream = sm8750dpd::Stream::off;
    release();
    return true;
  }
  thread_deallocate(t);
  registerService();
  return true;
}

void Sm8750Dp::thread(void *self, wait_result_t)
{
  thread_set_thread_name(current_thread(), "sm8750-dp");
  auto *service = static_cast<Sm8750Dp *>(self);
  service->run();
  service->release();
}

IOReturn Sm8750Dp::setPowerState(unsigned long state, IOService *)
{
  if (state == sm8750power::kOff) {
    if (!fPowerJoined || !fTrainingAvailable) return sm8750power::kAckNow;
    fSleep.suspend();
    thread_wakeup((event_t)this);
    const uint64_t deadline = nowMs() + 700;
    while (!fSleep.mayFreeze() && nowMs() < deadline) IOSleep(20);
    if (!fSleep.mayFreeze()) {
      const IOReturn result = sm8750power::cancelSystemSleep("Sm8750Dp", "DP route did not close for suspend");
      if (result == kIOReturnSuccess) note("DP suspend cancelled: route closes while awake");
      else note("DP suspend cancellation refused (%#x)", result);
    }
    return sm8750power::kAckNow;
  }
  if (fPowerJoined && fTrainingAvailable) {
    fSleep.resume();
    thread_wakeup((event_t)this);
  }
  return sm8750power::kAckNow;
}

void Sm8750Dp::portEvent(void *context, const Sm8750PortEvent *event)
{
  Sm8750Dp *self = static_cast<Sm8750Dp *>(context);
  IOSimpleLockLock(self->fLock);
  if (self->fTrainingAvailable && (event->length < 13 || event->data[12] == 0)) {
    Sm8750UsbcDpObservation sample{};
    sm8750_usbc_dp_observation(&sample);
    self->fConnector.ingest(decodeLivePortEvent(event->data, event->length), sample, nowMs());
  }
  if (self->fCount < kRing) {
    const unsigned slot = (self->fHead + self->fCount) % kRing;
    self->fRing[slot] = *event;
    self->fCount++;
  } else {
    self->fDropped++;
  }
  IOSimpleLockUnlock(self->fLock);
  thread_wakeup((event_t)self);
}

void Sm8750Dp::runSurvey(bool full)
{
  Survey s;
  survey(s, load, gArgs.hwGatedAhb);
  if (full) {
    reportGate(s);
    reportCtrl(s);
    reportPhy(s);
    char summary[160];
    reportPath(s, summary, sizeof summary);
    char line[240];
    snprintf(line, sizeof line, "dp %s; qmp %s; %s", s.ctrl.core ? "clocked" : "not clocked",
             s.phy.read ? sm8750usbhost::qmpModeName(s.phy.com.phyMode) : "not read", summary);
    setProperty("sm8750-dp-survey", line);
    note("summary: %s", line);
  }
  unmapAll();
}

void Sm8750Dp::logRaw(const Sm8750PortEvent &e)
{
  const uint8_t *d = e.data;
  char hex[3 * SM8750_PORT_EVENT_MAX + 1];
  unsigned at = 0;
  const uint32_t n = e.length < SM8750_PORT_EVENT_MAX ? e.length : SM8750_PORT_EVENT_MAX;
  for (uint32_t i = 0; i < n && at + 4 < sizeof hex; ++i) {
    static const char digits[] = "0123456789abcdef";
    if (i && (i % 4) == 0) hex[at++] = ' ';
    hex[at++] = digits[d[i] >> 4];
    hex[at++] = digits[d[i] & 15];
  }
  hex[at] = 0;
  note("event #%u: %u bytes: %s", e.sequence, e.length, hex);
}

void Sm8750Dp::publishPort(unsigned port)
{
  const PortState &s = fPorts[port];
  char key[24], value[128];
  snprintf(key, sizeof key, "sm8750-dp-port%u", port);
  snprintf(value, sizeof value, "%s, mux %u, %s, pin %c, HPD %s; %u events, %u plugs, %u unplugs, %u IRQ_HPD",
           s.attached ? (s.dp ? "DisplayPort" : "attached") : "detached", s.mux, orientationName(s.orientation),
           pinInfo(s.pin).letter, s.hpd ? "high" : "low", s.events, s.plugs, s.unplugs, s.irqs);
  setProperty(key, value);
  if (port == 0) {
    const auto plan = plugPlan(s);
    setProperty("HPD", s.hpd ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("AltMode", s.dp ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("LaneCount", plan.lanes, 32);
    setProperty("Orientation", s.orientation, 32);
  }
}

IOReturn Sm8750Dp::scanout(sm8750dpd::Request &request, const void *connection, const void *data)
{
  return fDpu->callPlatformFunction(sm8750dpd::kScanoutFunction, false, &request, const_cast<void *>(connection),
                                    const_cast<void *>(data), this);
}

IOReturn Sm8750Dp::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
  using namespace sm8750dpd;
  if (!name) return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
  if (name->isEqualTo(kModeFunction)) {
    const uint32_t requested = uint32_t(uintptr_t(p1));
    if (!requested || fStream != Stream::desktop) return kIOReturnBadArgument;
    if (!fStreamLock) return kIOReturnNotReady;
    IOLockLock(fStreamLock);
    bool validTiming = false;
    for (size_t i = 0; i < fModes.count; ++i) {
      if (fModes.timingId(i) == requested) {
        validTiming = true;
        break;
      }
    }
    if (validTiming) fRequestedTimingId = requested;
    IOLockUnlock(fStreamLock);
    if (!validTiming) return kIOReturnBadArgument;
    thread_wakeup((event_t)this);
    return kIOReturnSuccess;
  }
  if (!name->isEqualTo(kSubmitFunction))
    return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
  auto *r = static_cast<Request *>(p1);
  if (!r || !valid(*r) || r->action != sm8750dpd::Action::present || !p2) return kIOReturnBadArgument;
  if (fStream != Stream::desktop) return kIOReturnUnsupported;
  if (!IOLockTryLock(fStreamLock)) return kIOReturnBusy;
  r->result = Result::offline;
  IOReturn status = kIOReturnSuccess;
  if (fStreamOnline && fSession.current(r->generation))
    status = scanout(*r, nullptr, p2);
  IOLockUnlock(fStreamLock);
  return status;
}

void Sm8750Dp::connectStream()
{
  using namespace sm8750dpd;
  using namespace sm8750dpu::dp;
  fNextConnect = 0;
  if (!fTicket.current()) return;
  if (!fDpu) {
    auto *dict = IOService::serviceMatching("Sm8750Dpu");
    if (dict) {
      fDpu = IOService::copyMatchingService(dict);
      dict->release();
    }
  }
  const Source source{
    this,
    [](void *p, uint64_t gen) { return static_cast<Sm8750Dp *>(p)->fSession.current(gen); },
    [](void *p, uint32_t hz, const DpMsaTu &msa) {
      return dpBoard().startStream(static_cast<Sm8750Dp *>(p)->fLink, hz, msa);
    },
    [](void *p) { return static_cast<Sm8750Dp *>(p)->fAux->sendVideo(); },
    [](void *p) { return static_cast<Sm8750Dp *>(p)->fAux->pushIdle(); },
    [](void *) { return dpBoard().stopStream(); },
  };
  Result reason = Result::busy;
  if (fDpu) {
    reason = Result::mode;
    size_t order[DpExternalModes::kMaxModes]{};
    size_t orderCount = 0;
    if (fRequestedTimingId) {
      for (size_t i = 0; i < fModes.count; ++i)
        if (fModes.timingId(i) == fRequestedTimingId) order[orderCount++] = i;
    }
    for (size_t i = 0; i < fModes.count; ++i)
      if (!fRequestedTimingId || fModes.timingId(i) != fRequestedTimingId) order[orderCount++] = i;
    for (size_t idx = 0; idx < orderCount && fTicket.current(); ++idx) {
      const size_t i = order[idx];
      const auto &timing = fModes.modes[i];
      const uint32_t timingId = fModes.timingId(i);
      if (fStream == Stream::pattern && timing != kTest1080p60) continue;
      fSession.begin(fTicket);
      Request request{.action = sm8750dpd::Action::connect, .generation = fSession.generation()};
      Connection connection{fSink, timing, fLink, timingId};
      // Collect all admitted same-resolution EDID refresh rates so macOS Settings shows a native Refresh Rate menu.
      const uint32_t maxSingleMdpHz = 337000000u;
      for (size_t j = 0; j < fModes.count && connection.modeCount < kMaxHeadModes; ++j) {
        const auto &cand = fModes.modes[j];
        if (cand.horizontal.active != timing.horizontal.active || cand.vertical.active != timing.vertical.active) continue;
        const uint32_t candHz = (cand.refresh16_16 + 32768u) >> 16;
        if (candHz < 30 || candHz > 144) continue;
        const uint32_t maxPclk = cand.horizontal.active > 2560 ? maxSingleMdpHz * 2u : maxSingleMdpHz;
        if (cand.pixelHz > maxPclk) continue;
        bool dup = false;
        for (unsigned k = 0; k < connection.modeCount; ++k)
          if (((connection.modes[k].refresh16_16 + 32768u) >> 16) == candHz) dup = true;
        if (dup) continue;
        connection.modes[connection.modeCount] = cand;
        connection.timingIds[connection.modeCount] = fModes.timingId(j);
        ++connection.modeCount;
      }
      // Sort same-resolution modes highest refresh rate first; ensure active timing is included.
      for (unsigned a = 0; a < connection.modeCount; ++a) {
        for (unsigned b = a + 1; b < connection.modeCount; ++b) {
          if (connection.modes[b].refresh16_16 > connection.modes[a].refresh16_16) {
            const auto tm = connection.modes[a]; connection.modes[a] = connection.modes[b]; connection.modes[b] = tm;
            const auto ti = connection.timingIds[a]; connection.timingIds[a] = connection.timingIds[b]; connection.timingIds[b] = ti;
          }
        }
      }
      bool foundActive = false;
      for (unsigned k = 0; k < connection.modeCount; ++k) {
        if (connection.timingIds[k] == timingId) {
          connection.activeMode = uint8_t(k);
          foundActive = true;
          break;
        }
      }
      if (!foundActive) {
        connection.modeCount = 1;
        connection.activeMode = 0;
        connection.modes[0] = timing;
        connection.timingIds[0] = timingId;
      }
      ++fConnectTries;
      const IOReturn status = scanout(request, &connection, &source);
      reason = status == kIOReturnBusy ? Result::busy :
               status == kIOReturnSuccess ? request.result : Result::backend;
      if (reason != Result::ok && reason != Result::busy)
        note("D5: %ux%u@%u refused (try %u of %u): %s", timing.horizontal.active, timing.vertical.active,
             (timing.refresh16_16 + 32768) >> 16, fConnectTries, kConnectTries, scanoutResultName(reason));
      if (reason == Result::ok) {
        fStreamOnline = true;
        fActiveTimingId = timingId;
        fRequestedTimingId = timingId;
        fLastFrameMs = nowMs();
        fFrameReportDue = fLastFrameMs + 1000;
        fFrame = 0;
        setProperty("sm8750-dp-stream-generation", fSession.generation(), 64);
        char st[160];
        snprintf(st, sizeof st, "online gen %llu %ux%u@%u Hz (%u kHz, %u rates)",
                 (unsigned long long)fSession.generation(), timing.horizontal.active, timing.vertical.active,
                 (timing.refresh16_16 + 32768u) >> 16, timing.pixelHz / 1000, unsigned(connection.modeCount));
        setProperty("sm8750-dp-stream-status", st);
        note("D%u: generation %llu, INTF_0 latched %ux%u@%u Hz (%u kHz, %u timing modes)",
             fStream == Stream::pattern ? 4 : 5, fSession.generation(), timing.horizontal.active,
             timing.vertical.active, (timing.refresh16_16 + 32768u) >> 16, timing.pixelHz / 1000,
             unsigned(connection.modeCount));
        return;
      }
      fSession.revoke();
      if (reason == Result::held) break;
      fSession.drained();
      if (reason == Result::busy || reason == Result::stale || (reason == Result::backend && fConnectTries >= kConnectTries)) break;
    }
  }
  if (reason == Result::busy && fConnectRetries) {
    --fConnectRetries;
    fNextConnect = nowMs() + 100;
  } else {
    char st[200];
    snprintf(st, sizeof st, "refused: %s (%u modes, %u tries, board=%s)", scanoutResultName(reason),
             unsigned(fModes.count), fConnectTries, dpBoard().lastFailure());
    setProperty("sm8750-dp-stream-status", st);
    note("DP stream refused: %s (%u mode(s) admitted, %u connect attempt(s))", scanoutResultName(reason),
         unsigned(fModes.count), fConnectTries);
  }
}

bool Sm8750Dp::drainStream()
{
  using namespace sm8750dpd;
  fNextConnect = 0;
  fStreamOnline = false;
  fActiveTimingId = 0;
  fSession.revoke();
  if (!fSession.generation()) return true;
  Request request{.action = sm8750dpd::Action::disconnect, .generation = fSession.generation()};
  if (scanout(request) != kIOReturnSuccess || request.result != Result::ok)
    return false;
  setProperty("sm8750-dp-stream-generation", 0ULL, 64);
  removeProperty("sm8750-dp-stream-frame");
  note("DP stream: generation %llu retired before link release", fSession.generation());
  fSession.drained();
  return true;
}

bool Sm8750Dp::serviceStream()
{
  using namespace sm8750dpd;
  if (fNextConnect && nowMs() >= fNextConnect) connectStream();
  if (fStreamOnline && fRequestedTimingId && fRequestedTimingId != fActiveTimingId) {
    note("DP stream: switching timing %u -> %u", fActiveTimingId, fRequestedTimingId);
    bool drained = false;
    for (unsigned attempt = 0; attempt < 15 && !drained; ++attempt) {
      drained = drainStream();
      if (!drained) IOSleep(25);
    }
    if (!drained) return false;
    fConnectRetries = 10;
    fConnectTries = 0;
    connectStream();
    return true;
  }
  if (!fSession.generation()) return true;
  IOReturn lastStatus = kIOReturnSuccess;
  uint64_t lastHeadGen = 0;
  uint32_t lastHeadFrame = 0;
  if (fStreamOnline) {
    Request request;
    const IOReturn status = scanout(request);
    lastStatus = status;
    lastHeadGen = request.head.generation;
    lastHeadFrame = request.head.frame;
    if (status == kIOReturnBusy) return true;
    if (status == kIOReturnSuccess && request.head.generation == fSession.generation()) {
      if (request.head.frame != fFrame) {
        fFrame = request.head.frame;
        fLastFrameMs = nowMs();
        if (fLastFrameMs >= fFrameReportDue) {
          setProperty("sm8750-dp-stream-frame", fFrame, 32);
          fFrameReportDue = fLastFrameMs + 1000;
        }
      }
      if (nowMs() - fLastFrameMs < 250) return true;
    }
  }
  note("DP stream: dropping gen %llu (online=%u status=%#x headGen=%llu frame=%u/%u staleMs=%llu)",
       (unsigned long long)fSession.generation(), fStreamOnline ? 1u : 0u, unsigned(lastStatus),
       (unsigned long long)lastHeadGen, lastHeadFrame, fFrame,
       (unsigned long long)(nowMs() >= fLastFrameMs ? nowMs() - fLastFrameMs : 0));
  IOSimpleLockLock(fLock);
  fConnector.invalidateIfCurrent(fTicket.generation);
  IOSimpleLockUnlock(fLock);
  return fAux->close();
}

bool Sm8750Dp::trainLink(const PortEvent &e, DpAuxEngine &aux, const DpTrainingTicket &ticket)
{
  const auto status = aux.trainingEvent(gArgs.train, e, ticket, fDiscovery);
  const auto &result = fDiscovery;
  char caps[48] = "", diag[240] = "";
  if (result.capsRetries)
    snprintf(caps, sizeof caps, "; caps after %u retr%s", unsigned(result.capsRetries), result.capsRetries == 1 ? "y" : "ies");
  if (status == DpDiscoveryStatus::Trained) {
    fModes = buildDpExternalModes(result.edid, result.training.link, DpPixelFormat::Rgb8);
    snprintf(diag, sizeof diag, "trained %ux%u kHz (%u tries) dpcd %#x branch=%u sinks=%u edid=%u modes=%u audio=%s%s",
             result.training.link.lanes, result.training.link.rateKhz, result.training.attempts, result.caps.revision,
             unsigned(result.caps.downstream), unsigned(result.sinkCount), 1u + result.edid.extensionCount,
             unsigned(fModes.count), result.edid.hasAudio() ? "yes" : "no", caps);
    setProperty("sm8750-dp-last", diag);
    note("D3: trained %u lanes at %u kHz (%u attempts); DPCD %#x (branch=%u sinks=%u), EDID %u blocks, %u RGB8 timings, audio %s%s",
         result.training.link.lanes, result.training.link.rateKhz, result.training.attempts, result.caps.revision,
         unsigned(result.caps.downstream), unsigned(result.sinkCount), 1u + result.edid.extensionCount,
         unsigned(fModes.count), result.edid.hasAudio() ? "yes" : "no", caps);
    if (fStream != sm8750dpd::Stream::off && fModes.count && fAppliedLevel >= 3) {
      fTicket = ticket;
      fLink = result.training.link;
      const auto newSink = displaySink(result.edid);
      if (!(fSink == newSink)) fRequestedTimingId = 0;
      fSink = newSink;
      fActiveTimingId = 0;
      fConnectRetries = 50;
      fConnectTries = 0;
      connectStream();
    }
  } else if (status == DpDiscoveryStatus::NoDownstreamSink) {
    snprintf(diag, sizeof diag, "no-downstream-sink dpcd %#x branch=%u sinks=0 restore=%u%s",
             result.caps.revision, unsigned(result.caps.downstream), result.restorePending ? 1u : 0u, caps);
    setProperty("sm8750-dp-last", diag);
    note("D3: branch device attached with no downstream HDMI/DP sink (SINK_COUNT=0); DP idle, awaiting IRQ_HPD%s%s",
         result.restorePending ? " (restore pending)" : "", caps);
  } else if (status == DpDiscoveryStatus::Probed) {
    snprintf(diag, sizeof diag, "probed dpcd %#x edid=%u%s", result.caps.revision, 1u + result.edid.extensionCount, caps);
    setProperty("sm8750-dp-last", diag);
    note("D3: probed at machdep.sm8750_usbc.dp=1: DPCD %#x, EDID %u blocks (no training)%s%s",
         result.caps.revision, 1u + result.edid.extensionCount, result.restorePending ? " restore pending" : "", caps);
  } else if (status == DpDiscoveryStatus::Disconnected) {
    setProperty("sm8750-dp-last", "disconnected");
    note("D3: mainlink and AUX stopped, shared route restored");
  } else if (status != DpDiscoveryStatus::Ignored) {
    snprintf(diag, sizeof diag, "err=%u edid=%u/%u train=%u aux=%u sinks=%u retries=%u combo=%s board=%s mmcx=%s restore=%u",
             unsigned(status), unsigned(result.edidRead), unsigned(result.edidParse), unsigned(result.training.status),
             unsigned(result.training.auxStatus), unsigned(result.sinkCount), unsigned(result.capsRetries),
             fCombo ? fCombo->lastFailure() : "none", dpBoard().lastFailure(), dpBoardMmcxDetail(), result.restorePending ? 1u : 0u);
    setProperty("sm8750-dp-last", diag);
    note("D3: discovery %u (EDID read %u, parse %u, training %u, AUX %u, sinks %u, caps retries %u; combo=%s board=%s mmcx=%s)%s",
         unsigned(status), unsigned(result.edidRead), unsigned(result.edidParse), unsigned(result.training.status),
         unsigned(result.training.auxStatus), unsigned(result.sinkCount), unsigned(result.capsRetries),
         fCombo ? fCombo->lastFailure() : "none", dpBoard().lastFailure(), dpBoardMmcxDetail(),
         result.restorePending ? ", shared route restore pending" : "");
  }
  return aux.restorePending();
}

void Sm8750Dp::handle(const Sm8750PortEvent &raw)
{
  fEvents++;
  if (fEvents <= gArgs.raw) logRaw(raw);
  const PortEvent e = decodePortEvent(raw.data, raw.length);
  if (!e.valid) {
    if (++fInvalid <= 16) note("event #%u: not decoded: %s", raw.sequence, e.why);
    return;
  }
  note("port %u: SVID %#06x %s, mux %u (%s), orientation %s, pin %c, HPD %s, IRQ_HPD %u",
       e.port, e.svid, svidName(e.svid), e.mux, muxName(e.mux), orientationName(e.orientation),
       e.dp ? pinInfo(e.pin).letter : '-', e.hpd ? "high" : "low", e.irq ? 1u : 0u);
  PortState &s = fPorts[e.port];
  const PortStep r = portStep(s, e);
  const uint32_t ch = r.changes;
  const PinInfo pin = pinInfo(s.pin);
  if (ch & kChDpEnter) note("port %u: DP alt mode entered: pin %c (%u lanes%s)", e.port, pin.letter, pin.lanes,
                            pin.usb3 ? " + USB" : ", USB 2 only");
  if (ch & kChHpdUp) {
    note("port %u: HPD high (plug %u)", e.port, s.plugs);
    if (!fResurveyed && gArgs.survey) {
      fResurveyed = true;
      runSurvey(false);
    }
  }
  if (ch & kChIrqHpd) note("port %u: IRQ_HPD", e.port);
  if (ch & kChHpdDown) note("port %u: HPD low (unplug %u)", e.port, s.unplugs);
  if (ch & kChDetach) note("port %u: detach", e.port);
  publishPort(e.port);
}

unsigned Sm8750Dp::liveLevel()
{
  fLevelWhy = "";
  if (!fTrainingAvailable) {
    fLevelWhy = "boot structure missing (sm8750-dp=2 sm8750-dp-train=1 sm8750-dp-live=1)";
    return 0;
  }
  if (fSleep.blockLive()) {
    fLevelWhy = "asleep (system suspend)";
    return 0;
  }
  Sm8750UsbcPolicy policy{};
  sm8750_usbc_policy(&policy);
  const int32_t boot = fStream != sm8750dpd::Stream::off ? 3 : 2;
  int32_t level = sm8750usbc::policyGet(policy, SM8750_USBC_SW_DP, boot);
  if (level >= 3 && fStream == sm8750dpd::Stream::off) level = 2;
  fKeepUsb2 = sm8750usbc::policyGet(policy, SM8750_USBC_SW_SBU_USB, 1) != 0;
  fLanes = sm8750usbc::policyGet(policy, SM8750_USBC_SW_LANES, 0);
  if (level <= 0) {
    fLevelWhy = policy.expired ? "dead-man timer" : "machdep.sm8750_usbc.dp=0";
    return 0;
  }
  if (dpSleepBlocked(fPowerJoined)) {
    fLevelWhy = "system sleep enabled without suspend cancel";
    return 0;
  }
  return unsigned(level);
}

void Sm8750Dp::reportPlan(const DpAuxEngine &aux, unsigned level)
{
  Sm8750UsbcPlan plan{};
  sm8750_usbc_plan(&plan);
  const uint32_t state = !fTrainingAvailable ? SM8750_USBC_HOLDER_STRUCTURAL : aux.restorePending() ? SM8750_USBC_HOLDER_HELD :
                         aux.active() ? SM8750_USBC_HOLDER_RUNNING : !level ? (fHaveLast ? SM8750_USBC_HOLDER_REFUSED : SM8750_USBC_HOLDER_OFF) :
                         fRefused ? SM8750_USBC_HOLDER_REFUSED : SM8750_USBC_HOLDER_WAITING;
  const uint32_t word = state << 8 | level;
  if (word == fReported && plan.epoch == fReportedEpoch) return;
  fReported = word;
  fReportedEpoch = plan.epoch;
  sm8750_usbc_plan_report(SM8750_USBC_FN_DP, plan.epoch, state, level);
  setProperty("sm8750-usbc-dp-state", uint64_t(word), 32);
}

void Sm8750Dp::run()
{
  if (gArgs.delay) IOSleep(gArgs.delay * 1000);
  if (gArgs.survey) {
    stage(1, "D1 survey (read-only behind clock gates)");
    runSurvey(true);
  } else {
    stage(1, "no survey");
  }
  DpComboPhy *combo = nullptr;
  if (dpTrainingEnabled(gArgs.level, gArgs.train)) {
    if (dpLiveProfile(gArgs.level, gArgs.train, bootArg("sm8750-dp-live", 1), false))
      combo = &dpBoardCombo();
    fTrainingAvailable = combo != nullptr;
    fCombo = combo;
    note("D3: SM8750 combo-PHY provider %s (stream=%u)", combo ? "armed" : "disarmed", unsigned(fStream));
    if (fTrainingAvailable)
      fPowerJoined = sm8750power::join(this) == kIOReturnSuccess;
  }
  DpAuxEngine aux(gArgs.level, combo);
  if (fStreamLock) {
    fAux = &aux;
    aux.beforeClose([](void *p) { return static_cast<Sm8750Dp *>(p)->drainStream(); }, this);
  }
  static const Sm8750PortClient client = {&Sm8750Dp::portEvent};
  const int slot = sm8750_port_events(&client, this);
  if (slot < 0) {
    stage(-2, "port events registration failed");
    return;
  }
  note("port events: registered with ErhaiPower (slot %d, %u seen so far)", slot, sm8750_port_seen());
  stage(2, "D2 port events: waiting for DSP notifications");
  constexpr unsigned kRestoreRetries = 20, kRestoreRetryMs = 100;
  unsigned restoreRetries = 0;
  uint64_t restoreDue = 0;
  for (;;) {
    bool needSample = false;
    for (unsigned drained = 0; drained < kRing; ++drained) {
      Sm8750PortEvent e;
      PortEvent training;
      bool have = false, haveTraining;
      uint32_t dropped = 0;
      DpTrainingTicket ticket;
      int gpio = -1;
      if (fTrainingAvailable && (!aux.restorePending() || restoreDue)) {
        IOSimpleLockLock(fLock);
        needSample = fConnector.needsSample();
        IOSimpleLockUnlock(fLock);
        if (needSample) gpio = dpBoardOrientation();
      }
      IOSimpleLockLock(fLock);
      if (fCount) {
        e = fRing[fHead];
        fHead = (fHead + 1) % kRing;
        fCount--;
        have = true;
      }
      if (needSample) {
        Sm8750UsbcDpObservation sample{};
        sm8750_usbc_dp_observation(&sample);
        fConnector.poll(sample, nowMs(), gpio);
      }
      needSample = (!aux.restorePending() || restoreDue) && fConnector.needsSample();
      haveTraining = !aux.restorePending() && fConnector.take(training, ticket, liveWitness);
      dropped = fDropped;
      IOSimpleLockUnlock(fLock);
      if (dropped != fDroppedLogged) {
        note("%u diagnostic port notifications dropped", dropped - fDroppedLogged);
        fDroppedLogged = dropped;
      }
      if (!have && !haveTraining) break;
      if (haveTraining) {
        const bool route = activeDpRoute(training) != 0;
        fHaveLast = route;
        if (route) {
          fLastRoute = training;
          fLastTicket = ticket;
        }
        const unsigned level = liveLevel();
        fAppliedLevel = level;
        fAppliedKey = level | uint32_t(fLanes) << 4 | uint32_t(fKeepUsb2) << 8;
        const bool refuse = route && (!level || !sm8750usbc::lanesAllowed(fLanes, training.pin));
        if (fCombo) fCombo->keepUsb2(fKeepUsb2);
        aux.setStage(level);
        if (fStreamLock) IOLockLock(fStreamLock);
        if (refuse) {
          if (!fRefused) note("D3: pin %c refused by live policy: %s", pinInfo(training.pin).letter,
                              level ? "machdep.sm8750_usbc.lanes excludes it" : fLevelWhy);
          fRefused = true;
          restoreRetries = !aux.active() || aux.close() ? 0 : kRestoreRetries;
          aux.forget();
        } else {
          fRefused = false;
          restoreRetries = trainLink(training, aux, ticket) ? kRestoreRetries : 0;
        }
        if (fStreamLock) IOLockUnlock(fStreamLock);
        restoreDue = restoreRetries ? nowMs() + kRestoreRetryMs : 0;
      }
      if (have) handle(e);
    }
    if (fTrainingAvailable && !aux.restorePending()) {
      const unsigned level = liveLevel();
      const uint32_t key = level | uint32_t(fLanes) << 4 | uint32_t(fKeepUsb2) << 8;
      if (key != fAppliedKey) {
        const unsigned before = fAppliedLevel;
        const bool routeChange = (key ^ fAppliedKey) & ~0xfu;
        fAppliedLevel = level;
        fAppliedKey = key;
        note("D3: live dp level %u -> %u, lanes %d, USB2 keep %s%s%s", before, level, int(fLanes),
             fKeepUsb2 ? "on" : "off", level ? "" : ": ", level ? "" : fLevelWhy);
        if (fCombo) fCombo->keepUsb2(fKeepUsb2);
        aux.setStage(level);
        if (fStreamLock) IOLockLock(fStreamLock);
        if (aux.active() && (level < before || routeChange)) {
          restoreRetries = aux.close() ? 0 : kRestoreRetries;
          restoreDue = restoreRetries ? nowMs() + kRestoreRetryMs : 0;
        }
        aux.forget();
        if (level && !aux.active() && !aux.restorePending() && fHaveLast &&
            sm8750usbc::lanesAllowed(fLanes, fLastRoute.pin) && fLastTicket.current()) {
          fRefused = false;
          restoreRetries = trainLink(fLastRoute, aux, fLastTicket) ? kRestoreRetries : 0;
          restoreDue = restoreRetries ? nowMs() + kRestoreRetryMs : 0;
        }
        if (fStreamLock) IOLockUnlock(fStreamLock);
      }
    }
    reportPlan(aux, fAppliedLevel);
    if (fStreamLock) IOLockLock(fStreamLock);
    uint32_t lostGeneration;
    if (aux.routeLost(lostGeneration)) {
      IOSimpleLockLock(fLock);
      fConnector.invalidateIfCurrent(lostGeneration);
      IOSimpleLockUnlock(fLock);
      restoreRetries = aux.close() ? 0 : kRestoreRetries;
      restoreDue = restoreRetries ? nowMs() + kRestoreRetryMs : 0;
    }
    if (fStreamLock && !aux.restorePending() && !serviceStream()) {
      restoreRetries = kRestoreRetries;
      restoreDue = nowMs() + kRestoreRetryMs;
    }
    if (restoreDue && nowMs() >= restoreDue) {
      const bool restored = aux.close();
      --restoreRetries;
      if (restored) note("D3: shared route restored on retry");
      else if (!restoreRetries) note("D3: shared route restore retry limit reached");
      restoreDue = !restored && restoreRetries ? nowMs() + kRestoreRetryMs : 0;
    }
    if (fSleep.blockLive()) fSleep.confirm(aux.active() || fStreamOnline || fNextConnect, aux.restorePending());
    const bool streamPolling = fStreamOnline || fNextConnect;
    if (fStreamLock) IOLockUnlock(fStreamLock);

    uint64_t wakeDue = restoreDue;
    if (needSample || streamPolling) {
      const uint64_t sampleDue = nowMs() + 50;
      if (!wakeDue || sampleDue < wakeDue) wakeDue = sampleDue;
    }
    if (fTrainingAvailable) {
      const uint64_t policyDue = nowMs() + 1000;
      if (!wakeDue || policyDue < wakeDue) wakeDue = policyDue;
    }
    if (wakeDue) {
      const uint64_t now = nowMs();
      assert_wait_timeout((event_t)this, THREAD_UNINT, uint32_t(wakeDue > now ? wakeDue - now : 1), kMillisecondScale);
    } else {
      assert_wait((event_t)this, THREAD_UNINT);
    }
    IOSimpleLockLock(fLock);
    const bool pending = fCount != 0 || (!aux.restorePending() && fConnector.pending());
    IOSimpleLockUnlock(fLock);
    if (pending) clear_wait(current_thread(), THREAD_AWAKENED);
    else thread_block(THREAD_CONTINUE_NULL);
  }
}
