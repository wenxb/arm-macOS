// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Dp D1: read-only survey of the DisplayPort path behind each clock gate.
#pragma once
#include <stdint.h>
#include "DpHw.h"
#include "DpuSurvey.h"
#include "UsbHostSurvey.h"

namespace sm8750dp {

struct DpClocks {
  bool read = false;
  uint32_t link = 0, routerLinkIntf = 0, linkIntf = 0, crypto = 0, pixel0 = 0, pixel1 = 0, aux = 0;
  uint32_t auxRcg[2] = {}, linkRcg[2] = {}, pixel0Rcg[5] = {}, pixel1Rcg[2] = {}, linkDiv = 0;
};
struct DpCtrl {
  bool core = false, link = false, stream = false;
  const char *why = "";
  uint32_t hwVersion = 0, swReset = 0, phyCtrl = 0, clkCtrl = 0, clkActive = 0, intr[4] = {}, intrMask4 = 0;
  uint32_t hpdCtrl = 0, hpdIntStatus = 0, hpdIntMask = 0, hpdRefTimer = 0, hpdEventTime[2] = {}, auxCtrl = 0, auxTransCtrl = 0,
           auxTimeoutCount = 0, auxLimits = 0, auxStatus = 0;
  uint32_t mainlinkCtrl = 0, stateCtrl = 0, configCtrl = 0, totalHorVer = 0, activeHorVer = 0, misc = 0, laneMap = 0,
           mainlinkReady = 0, levels = 0, tu = 0;
  uint32_t p0Bist = 0, p0TimingEn = 0, p0IntfConfig = 0, p0HsyncCtl = 0, p0VsyncPeriod = 0, p0DisplayHctl = 0, p0Tpg = 0;
};
struct DpPhy {
  bool read = false;
  sm8750usbhost::Qmp com;
  uint32_t revision[4] = {}, cfg = 0, cfg1 = 0, pdCtl = 0, mode = 0, auxCfg[kDpPhyAuxCfgCount] = {}, vcoDiv = 0, auxIntStatus = 0,
           status = 0, cmnStatus = 0, cReadyStatus = 0;
};
struct SecondPath {
  bool read = false;
  uint32_t intfSel = 0, intrEn = 0, intrStatus = 0, dpPhyIntfSel = 0;
  sm8750dpu::CtlRegs ctls[sm8750dpu::kCtlCount]{};
  sm8750dpu::LmRegs lms[sm8750dpu::kLmCount]{};
  uint32_t merge3d[4][2]{};
  sm8750dpu::IntfRegs intf[2]{};
};
struct Survey {
  sm8750dpu::ClockGate mdss;
  DpClocks clocks;
  DpCtrl ctrl;
  sm8750usbhost::Clocks usb;
  DpPhy phy;
  SecondPath path;
  unsigned loads = 0;
};

inline bool coreClocksOn(const Survey &s) { return s.mdss.readable && s.clocks.read && sm8750dpu::branchOn(s.clocks.aux); }
inline bool linkClocksOn(const Survey &s)
{
  return coreClocksOn(s) && sm8750dpu::branchOn(s.clocks.link) && sm8750dpu::branchOn(s.clocks.linkIntf);
}
inline bool streamClockOn(const Survey &s) { return linkClocksOn(s) && sm8750dpu::branchOn(s.clocks.pixel0); }

template <class Load> void surveyDpClocks(Survey &s, Load &&load, bool hwGatedAhb = false)
{
  using namespace sm8750dpu;
  if (!branchOn(s.mdss.gccDispAhb) && !(hwGatedAhb && branchHwGated(s.mdss.gccDispAhb))) return;
  DpClocks &c = s.clocks;
  c.read = true;
  const uint32_t at[] = {kCcDpLink, kCcDpRouterLinkIntf, kCcDpLinkIntf, kCcDpCrypto, kCcDpPixel0, kCcDpPixel1, kCcDpAux,
                         kCcDpAuxRcg + kRcgCmd, kCcDpAuxRcg + kRcgCfg, kCcDpLinkRcg + kRcgCmd, kCcDpLinkRcg + kRcgCfg,
                         kCcDpPixel0Rcg + kRcgCmd, kCcDpPixel0Rcg + kRcgCfg, kCcDpPixel0Rcg + kRcgM, kCcDpPixel0Rcg + kRcgN,
                         kCcDpPixel0Rcg + kRcgD, kCcDpPixel1Rcg + kRcgCmd, kCcDpPixel1Rcg + kRcgCfg, kCcDpLinkDiv};
  uint32_t *to[] = {&c.link, &c.routerLinkIntf, &c.linkIntf, &c.crypto, &c.pixel0, &c.pixel1, &c.aux, &c.auxRcg[0], &c.auxRcg[1],
                    &c.linkRcg[0], &c.linkRcg[1], &c.pixel0Rcg[0], &c.pixel0Rcg[1], &c.pixel0Rcg[2], &c.pixel0Rcg[3],
                    &c.pixel0Rcg[4], &c.pixel1Rcg[0], &c.pixel1Rcg[1], &c.linkDiv};
  static_assert(sizeof at / sizeof at[0] == sizeof to / sizeof to[0], "DISPCC DP table");
  for (unsigned i = 0; i < sizeof at / sizeof at[0]; ++i) *to[i] = load(kDispCc + at[i]);
}

template <class Load> void surveyDpCtrl(Survey &s, Load &&load)
{
  DpCtrl &d = s.ctrl;
  if (!s.mdss.readable) {
    d.why = "MDSS not powered or its AHB/MDP clocks off: DP controller not read";
    return;
  }
  if (!coreClocksOn(s)) {
    d.why = "DPTX0 AUX clock off: not read";
    return;
  }
  d.core = true;
  const auto ahb = [&](uint32_t off) { return load(kDpAhb + off); };
  const auto aux = [&](uint32_t off) { return load(kDpAux + off); };
  d.hwVersion = ahb(kAhbHwVersion);
  d.swReset = ahb(kAhbSwReset);
  d.phyCtrl = ahb(kAhbPhyCtrl);
  d.clkCtrl = ahb(kAhbClkCtrl);
  d.clkActive = ahb(kAhbClkActive);
  d.intr[0] = ahb(kAhbIntrStatus);
  d.intr[1] = ahb(kAhbIntrStatus2);
  d.intr[2] = ahb(kAhbIntrStatus3);
  d.intr[3] = ahb(kAhbIntrStatus4);
  d.intrMask4 = ahb(kAhbIntrMask4);
  d.hpdCtrl = aux(kAuxHpdCtrl);
  d.hpdIntStatus = aux(kAuxHpdIntStatus);
  d.hpdIntMask = aux(kAuxHpdIntMask);
  d.hpdRefTimer = aux(kAuxHpdRefTimer);
  d.hpdEventTime[0] = aux(kAuxHpdEventTime0);
  d.hpdEventTime[1] = aux(kAuxHpdEventTime1);
  d.auxCtrl = aux(kAuxCtrl);
  d.auxTransCtrl = aux(kAuxTransCtrl);
  d.auxTimeoutCount = aux(kAuxTimeoutCount);
  d.auxLimits = aux(kAuxLimits);
  d.auxStatus = aux(kAuxStatus);
  if (!linkClocksOn(s)) {
    d.why = "core clocks on; LINK or LINK_INTF clock off";
    return;
  }
  d.link = true;
  const auto link = [&](uint32_t off) { return load(kDpLink + off); };
  d.mainlinkCtrl = link(kLinkMainlinkCtrl);
  d.stateCtrl = link(kLinkStateCtrl);
  d.configCtrl = link(kLinkConfigCtrl);
  d.totalHorVer = link(kLinkTotalHorVer);
  d.activeHorVer = link(kLinkActiveHorVer);
  d.misc = link(kLinkMisc);
  d.laneMap = link(kLinkLaneMap);
  d.mainlinkReady = link(kLinkMainlinkReady);
  d.levels = link(kLinkLevels);
  d.tu = link(kLinkTu);
  if (!streamClockOn(s)) {
    d.why = "core and link clocks on; PIXEL0 off";
    return;
  }
  d.stream = true;
  const auto p0 = [&](uint32_t off) { return load(kDpP0 + off); };
  d.p0Bist = p0(kP0BistEnable);
  d.p0TimingEn = p0(kP0TimingEngineEn);
  d.p0IntfConfig = p0(kP0IntfConfig);
  d.p0HsyncCtl = p0(kP0HsyncCtl);
  d.p0VsyncPeriod = p0(kP0VsyncPeriodF0);
  d.p0DisplayHctl = p0(kP0DisplayHctl);
  d.p0Tpg = p0(kP0TpgMain);
  d.why = "every block clocked: all read";
}

template <class Load> void surveyDpPhy(Survey &s, Load &&load)
{
  using sm8750usbhost::kQmp;
  s.usb = sm8750usbhost::surveyClocks(load);
  if (!s.usb.phyOn) return;
  DpPhy &p = s.phy;
  p.read = true;
  p.com = sm8750usbhost::surveyQmp(s.usb, true, load);
  const auto phy = [&](uint32_t off) { return load(kQmp + kQmpDpPhy + off); };
  for (unsigned i = 0; i < 4; ++i) p.revision[i] = phy(kDpPhyRevision0 + 4 * i);
  p.cfg = phy(kDpPhyCfg);
  p.cfg1 = phy(kDpPhyCfg1);
  p.pdCtl = phy(kDpPhyPdCtl);
  p.mode = phy(kDpPhyMode);
  for (unsigned i = 0; i < kDpPhyAuxCfgCount; ++i) p.auxCfg[i] = phy(kDpPhyAuxCfg0 + 4 * i);
  p.vcoDiv = phy(kDpPhyVcoDiv);
  p.auxIntStatus = phy(kDpPhyAuxIntStatus);
  p.status = phy(kDpPhyStatus);
  p.cmnStatus = load(kQmp + kQmpDpSerdes + kSerdesCmnStatus);
  p.cReadyStatus = load(kQmp + kQmpDpSerdes + kSerdesCReadyStatus);
}

template <class Load> void surveySecondPath(Survey &s, Load &&load)
{
  using namespace sm8750dpu;
  if (!s.mdss.readable) return;
  SecondPath &p = s.path;
  p.read = true;
  p.intfSel = load(kMdp + kTopIntfSel);
  p.intrEn = load(kMdp + kTopIntrEn);
  p.intrStatus = load(kMdp + kTopIntrStatus);
  p.dpPhyIntfSel = load(kMdp + kTopDpPhyIntfSel);
  for (unsigned i = 0; i < kCtlCount; ++i) {
    const uint64_t b = kMdp + kCtlBase + kCtlStride * i;
    CtlRegs &c = p.ctls[i];
    const uint32_t at[] = {kCtlTop, kCtlFlush, kCtlStart, kCtlPrepare, kCtlMerge3dActive, kCtlDscActive, kCtlWbActive, kCtlCwbActive,
                           kCtlIntfActive, kCtlCdmActive, kCtlFetchActive, kCtlMerge3dFlush, kCtlDscFlush, kCtlIntfFlush,
                           kCtlPeriphFlush, kCtlPipeActive, kCtlLayerActive, kCtlIntfMaster};
    uint32_t *to[] = {&c.top, &c.flush, &c.start, &c.prepare, &c.merge3dActive, &c.dscActive, &c.wbActive, &c.cwbActive,
                      &c.intfActive, &c.cdmActive, &c.fetchActive, &c.merge3dFlush, &c.dscFlush, &c.intfFlush, &c.periphFlush,
                      &c.pipeActive, &c.layerActive, &c.intfMaster};
    static_assert(sizeof at / sizeof at[0] == sizeof to / sizeof to[0], "CTL table");
    for (unsigned k = 0; k < sizeof at / sizeof at[0]; ++k) *to[k] = load(b + at[k]);
  }
  for (unsigned i = 0; i < kLmCount; ++i) {
    const uint64_t b = kMdp + kLmBase + kLmStride * i;
    LmRegs &l = p.lms[i];
    l.opMode = load(b + kLmOpMode);
    l.outSize = load(b + kLmOutSize);
    l.bgSrcSel = load(b + kLmBgSrcSel);
    for (unsigned st = 0; st < kLmStages; ++st) {
      l.op[st] = load(b + lmStage(st) + kLmBlendOp);
      l.src[st] = load(b + lmStage(st) + kLmFgSrcSel);
    }
  }
  for (unsigned i = 0; i < 4; ++i) {
    p.merge3d[i][0] = load(kMdp + kMerge3dBase[i]);
    p.merge3d[i][1] = load(kMdp + kMerge3dBase[i] + 4);
  }
  const unsigned intfs[2] = {kIntfDp, kIntfDpMst};
  for (unsigned i = 0; i < 2; ++i) {
    const uint64_t b = kMdp + kIntfBase + kIntfStride * intfs[i];
    IntfRegs &f = p.intf[i];
    const uint32_t at[] = {kIntfEn, kIntfConfig, kIntfHsyncCtl, kIntfVsyncPeriod, kIntfVsyncWidth, kIntfDispVStart, kIntfDispVEnd,
                           kIntfDispHctl, kIntfActHctl, kIntfHsyncSkew, kIntfPolarity, kIntfConfig2, kIntfDataHctl, kIntfPanelFormat,
                           kIntfCountEn, kIntfFrameCount, kIntfMux, kIntfStatus, kIntfIntrEn, kIntfIntrStatus};
    uint32_t *to[] = {&f.en, &f.config, &f.hsyncCtl, &f.vsyncPeriod, &f.vsyncWidth, &f.dispVStart, &f.dispVEnd, &f.dispHctl,
                      &f.actHctl, &f.skew, &f.polarity, &f.config2, &f.dataHctl, &f.panelFormat, &f.countEn, &f.frameCount, &f.mux,
                      &f.status, &f.intrEn, &f.intrStatus};
    static_assert(sizeof at / sizeof at[0] == sizeof to / sizeof to[0], "INTF table");
    for (unsigned k = 0; k < sizeof at / sizeof at[0]; ++k) *to[k] = load(b + at[k]);
  }
}

template <class Load> void survey(Survey &s, Load &&rawLoad, bool hwGatedAhb = false)
{
  unsigned n = 0;
  auto load = [&](uint64_t pa) {
    ++n;
    return rawLoad(pa);
  };
  unsigned gateLoads = 0;
  s.mdss = sm8750dpu::surveyClocks(load, &gateLoads, hwGatedAhb);
  surveyDpClocks(s, load, hwGatedAhb);
  surveyDpCtrl(s, load);
  surveyDpPhy(s, load);
  surveySecondPath(s, load);
  s.loads = n;
}

struct Version {
  unsigned major, minor, step;
};
inline Version hwVersion(uint32_t v) { return {v >> 28, (v >> 16) & 0xfffu, v & 0xffffu}; }
inline unsigned hpdState(uint32_t hpdIntStatus) { return (hpdIntStatus >> 29) & 7u; }
inline const char *hpdStateName(unsigned s) { return s == 0 ? "disconnected" : s == 1 ? "pending" : s == 2 ? "connected" : "?"; }
struct Rcg {
  bool on;
  unsigned source, halfDivider, mode;
};
inline Rcg rcg(uint32_t cmd, uint32_t cfg) { return {!(cmd & kRcgRootOff), (cfg >> 8) & 7u, cfg & 0x1fu, (cfg >> 12) & 3u}; }
inline unsigned configuredLanes(uint32_t configCtrl) { return ((configCtrl >> 4) & 3u) + 1; }
inline void pdCtlText(uint32_t v, char *out, unsigned size)
{
  static const char *const names[7] = {"pwrdn", "psr", "aux", "lanes01", "lanes23", "pll", "clamp"};
  unsigned at = 0;
  out[0] = 0;
  for (unsigned b = 0; b < 7 && at + 10 < size; ++b) {
    if (!((v >> b) & 1u)) continue;
    const char *n = names[b];
    if (at) out[at++] = '|';
    while (*n && at + 1 < size) out[at++] = *n++;
    out[at] = 0;
  }
  if (!at && size > 4) {
    out[0] = 'n'; out[1] = 'o'; out[2] = 'n'; out[3] = 'e'; out[4] = 0;
  }
}
inline const char *pdCtlVerdict(uint32_t v)
{
  if (v == 0) return "all off (reset value or never initialised)";
  if (v == kPdPoweredOff) return "powered-off value (PSR only)";
  if ((v & (kPdPwrdn | kPdAux | kPdPll)) == (kPdPwrdn | kPdAux | kPdPll))
    return (v & (kPdLane01 | kPdLane23)) ? "powered with lanes" : "powered, AUX on, no lanes";
  return "partly powered";
}

struct PathView {
  int panelCtl = -1;
  unsigned panelLms = 0, panelMerge3d = 0, panelIntfs = 0;
  unsigned busyCtls = 0, busyLms = 0, busyMerge3d = 0, busyIntfs = 0;
  int dpCtl = -1;
  int dpLmPair = -1;
  bool merge3d1Free = false, intf0Free = false, intf0Running = false, readable = false;
  bool fourK = false;
};
inline PathView viewPath(const SecondPath &p)
{
  using namespace sm8750dpu;
  PathView v;
  if (!p.read || p.intf[0].en == UINT32_MAX || p.merge3d[1][1] == UINT32_MAX) return v;
  for (unsigned i = 0; i < kCtlCount; ++i) {
    const CtlRegs &r = p.ctls[i];
    const uint32_t active[] = {r.intfActive, r.layerActive, r.pipeActive, r.fetchActive,
                               r.merge3dActive, r.dscActive, r.wbActive, r.cwbActive, r.cdmActive};
    for (uint32_t word : active) {
      if (word == UINT32_MAX) return {};
      if (word) v.busyCtls |= 1u << i;
    }
    const CtlView c = viewCtl(r);
    v.busyLms |= c.lms;
    v.busyMerge3d |= c.merge3d;
    v.busyIntfs |= c.intfs;
    if (v.panelCtl < 0 && (c.intfs & 0x6u)) {
      v.panelCtl = int(i);
      v.panelLms = c.lms;
      v.panelMerge3d = c.merge3d;
      v.panelIntfs = c.intfs;
    }
  }
  for (unsigned i = 1; i < kCtlCount && v.dpCtl < 0; ++i)
    if (!((v.busyCtls >> i) & 1u)) v.dpCtl = int(i);
  for (unsigned pair = 1; pair < kLmCount / 2 && v.dpLmPair < 0; ++pair)
    if (!((v.busyLms >> (2 * pair)) & 3u)) v.dpLmPair = int(pair);
  v.merge3d1Free = !((v.busyMerge3d >> 1) & 1u) && !p.merge3d[1][1];
  const IntfTiming t = viewIntf(p.intf[0]);
  v.intf0Running = t.enabled;
  v.intf0Free = !(v.busyIntfs & 1u) && !t.enabled;
  v.fourK = v.dpCtl >= 0 && v.dpLmPair == 1 && v.merge3d1Free && v.intf0Free;
  v.readable = true;
  return v;
}

} // namespace sm8750dp
