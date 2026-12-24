// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "DpSm8750.h"
#include "DpuSurvey.h"
#include "UsbHostSurvey.h"

namespace sm8750dp {
namespace {

using namespace sm8750hw;
using namespace sm8750usbhost;

constexpr uint64_t kPhyGdsc = kGcc + kGccUsb3PhyGdsc;
constexpr uint64_t kPhyAux = kGcc + kGccUsb3PhyAux, kPhyComAux = kGcc + kGccUsb3PhyComAux;
constexpr uint64_t kPhyPipe = kGcc + kGccUsb3PhyPipe;
constexpr uint64_t kUsbPhyBcr = kGcc + 0x50000, kComboBcr = kGcc + 0x50008;
constexpr uint32_t kQmpWaits = 2u << 20 | 2u << 16 | 2u << 12;
constexpr uint32_t kQmpDownComplete = 1u << 15;
constexpr uint64_t kDisp = sm8750dpu::kDispCc;
constexpr uint32_t kRcgMask = 0x371f; // dual-edge mode, source and HID divider
constexpr uint32_t kRcgXo = 1, kRcgDpLink = 0x101; // TCXO and DP0 PHY link clock, both /1

constexpr uint32_t bit(DpResource r) { return 1u << unsigned(r); }
bool matches(uint32_t word, uint32_t mask, uint32_t value) { return word != UINT32_MAX && (word & mask) == value; }
bool clockOn(uint32_t word) { return matches(word, kCbcrClkOff | kCbcrClkEnable, kCbcrClkEnable); }
bool clockOff(uint32_t word) { return matches(word, kCbcrClkOff | kCbcrClkEnable, kCbcrClkOff); }
bool dpBranch(uint64_t reg)
{
  return reg == kDisp + kCcDpAux || reg == kDisp + kCcDpLink || reg == kDisp + kCcDpLinkIntf || reg == kDisp + kCcDpPixel0;
}

} // namespace

DpComboOps DpSm8750::ops()
{
  return {
    {this, [](void *p, uint64_t reg) {
       auto &s = *static_cast<DpSm8750 *>(p);
       return s.accessible(reg) ? s.read(reg) : UINT32_MAX;
     }, [](void *p, uint64_t reg, uint32_t val) {
       auto &s = *static_cast<DpSm8750 *>(p);
       if (s.accessible(reg)) s.write(reg, val);
     }, [](void *p, unsigned us) { static_cast<DpSm8750 *>(p)->delay(us); }},
    [](void *p, DpComboMode m, bool flip) { return static_cast<DpSm8750 *>(p)->claim(m, flip); },
    [](void *p) { static_cast<DpSm8750 *>(p)->unclaim(); },
    [](void *p, DpResource r, uint32_t hz) { return static_cast<DpSm8750 *>(p)->acquire(r, hz); },
    [](void *p, DpResource r) { return static_cast<DpSm8750 *>(p)->ready(r); },
    [](void *p, DpResource r) { return static_cast<DpSm8750 *>(p)->release(r); },
    [](void *p, bool dp, bool usb, uint8_t orientation) {
      return static_cast<DpSm8750 *>(p)->setUsbss(dp, usb, orientation);
    },
    [](void *p) { return static_cast<DpSm8750 *>(p)->pipePresent_; },
    [](void *p) { return static_cast<DpSm8750 *>(p)->sharedUsb3_; },
  };
}

bool DpSm8750::wait(uint64_t reg, uint32_t mask, uint32_t value, unsigned attempts) const
{
  for (unsigned i = 0; i != attempts; ++i) {
    if (matches(read(reg), mask, value)) return true;
    delay(10);
  }
  return false;
}

bool DpSm8750::updateRcg(uint64_t cmd) const
{
  const uint32_t word = read(cmd);
  if (word == UINT32_MAX) return false;
  write(cmd, word | 1);
  return wait(cmd, 1, 0);
}

bool DpSm8750::set(Journal &journal, uint64_t reg, uint32_t mask, uint32_t value, uint64_t rcg)
{
  if (journal.count == sizeof journal.changes / sizeof journal.changes[0]) return false;
  const uint32_t current = read(reg);
  const bool changed = current != UINT32_MAX && (current & mask) != value;
  if (changed) {
    journal.changes[journal.count++] = {reg, mask, current & mask, rcg};
    write(reg, (current & ~mask) | value);
  }
  return current != UINT32_MAX && (!rcg || !changed || updateRcg(rcg)) && matches(read(reg), mask, value);
}

bool DpSm8750::restore(Journal &journal)
{
  while (journal.count) {
    const Change &c = journal.changes[journal.count - 1];
    if (c.reg >= kDpAhb && c.reg < kDpAhb + kDpAhbBytes && !auxClocked()) return false;
    const uint32_t current = read(c.reg);
    if (current != UINT32_MAX && (current & c.mask) != c.saved) write(c.reg, (current & ~c.mask) | c.saved);
    const bool ok = matches(read(c.reg), c.mask, c.saved) && (!c.rcg || updateRcg(c.rcg));
    if (!ok) return false;
    // The branch must actually halt before restoring its RCG or removing PHY power.
    if (dpBranch(c.reg) && !wait(c.reg, kCbcrClkOff, kCbcrClkOff)) return false;
    --journal.count;
  }
  return true;
}

bool DpSm8750::usbParked()
{
  const auto clocks = surveyClocks([this](uint64_t reg) { return read(reg); });
  pipePresent_ = clocks.coreOn && clocks.usb30Gdsc != UINT32_MAX;
  if (!pipePresent_) return matches(clocks.usb30Gdsc, kGdscPwrOn | kGdscSwCollapse, kGdscSwCollapse);
  const uint32_t ip = read(kDwc3 + kGsnpsid) >> 16;
  if (ip != kIpDwc3 && ip != kIpDwc31 && ip != kIpDwc32) return false;
  const uint32_t gctl = read(kDwc3 + kGctl);
  switch ((gctl & kGctlPrtcapMask) >> kGctlPrtcapShift) {
    case kPrtcapDevice:
      return matches(read(kDwc3 + kDctl), kDctlRunStop | kDctlCsftrst, 0) &&
             matches(read(kDwc3 + kDsts), kDstsDevCtrlHlt, kDstsDevCtrlHlt);
    case kPrtcapHost: {
      const uint32_t cap = read(kXhci + kCapLength) & 0xff;
      return cap >= 0x20 && cap < 0x100 && matches(read(kXhci + cap + kOpUsbCmd), kUsbCmdRun | kUsbCmdHcrst, 0) &&
             matches(read(kXhci + cap + kOpUsbSts), kUsbStsHalted | kUsbStsCnr, kUsbStsHalted);
    }
    default: return false;
  }
}

// QSCRATCH GENERAL_CFG already selects UTMI as PIPE (UTMI_CLK_SEL + PIPE3_PHYSTATUS_SW, the clock not disabled):
// what Sm8750Dwc3 and Sm8750UsbHost set in both roles. DP then writes no USB register at all, keeping USB2
// hubs and wired Ethernet on USB-C docks completely uninterrupted.
bool DpSm8750::pipeOnUtmi()
{
  if (!pipePresent_ || !surveyClocks([this](uint64_t reg) { return read(reg); }).coreOn ||
      !clockOn(read(kGcc + kGccUsb30MockUtmi))) return false;
  const uint32_t cfg = read(kQscratch + kQsGeneralCfg);
  constexpr uint32_t select = kQsPipeUtmiClkSel | kQsPipe3PhystatusSw;
  return cfg != UINT32_MAX && (cfg & (select | kQsPipeUtmiClkDis)) == select;
}

bool DpSm8750::claim(DpComboMode mode, bool flipped)
{
  lastFail_ = "none";
  if (mode_ != DpComboMode::UsbOnly) return fail("claim:busy");
  if (mode != DpComboMode::Dp4LaneOnly && mode != DpComboMode::Usb3PlusDp2Lane) return fail("claim:mode");
  const bool parked = usbParked();
  const bool utmi = pipeOnUtmi();
  if (lease_.usb2HostHeld() && !utmi) return fail("claim:usb2-not-utmi");

  // Check whether QMP USB3 PCS is currently live. On OnePlus 13 docks running
  // USB2 UTMI host (Sm8750UsbHost), QMP USB3 is collapsed: Pin D (2-lane DP + USB)
  // brings QMP up cold for 2 DP lanes without touching DWC3/QSCRATCH so USB2 hubs
  // and Ethernet keep running. If QMP USB3 is live, share it cleanly.
  flipped_ = flipped;
  const bool liveUsb3 = mode == DpComboMode::Usb3PlusDp2Lane && qmpOn() && usb3Ready();
  sharedUsb3_ = liveUsb3;

  if (!parked && !utmi && !liveUsb3) return fail("claim:usb-active");
  if (utmi) pipePresent_ = false; // UTMI is already selected; never write QSCRATCH.

  if (!sharedUsb3_) {
    if (!lease_.claimDp(false, flipped)) return fail("claim:lease");
    ownsDp_ = true;
  }
  mode_ = mode;
  return true;
}

void DpSm8750::unclaim()
{
  if (ownsDp_) lease_.releaseDp(inheritedUsb3_);
  mode_ = DpComboMode::UsbOnly;
  sharedUsb3_ = inheritedUsb3_ = ownsDp_ = pipePresent_ = false;
}

bool DpSm8750::qmpDomain(Journal &j)
{
  if (!io_.railsReady || !io_.railsReady(io_.mmio.context)) return fail("qmpDomain:rails");
  if (sharedUsb3_)
    return matches(read(kPhyGdsc), kGdscPwrOn | kGdscSwCollapse, kGdscPwrOn) ? true : fail("qmpDomain:shared-gdsc");

  const uint32_t state = read(kPhyGdsc);
  if (state == UINT32_MAX) return fail("qmpDomain:gdsc-read");
  if (state & kGdscPwrOn) {
    if (state & kGdscSwCollapse) return fail("qmpDomain:gdsc-collapsing");
  } else {
    if (!(state & kGdscSwCollapse)) return fail("qmpDomain:gdsc-state");
    domainRaised_ = true;
    if (!set(j, kPhyGdsc, kGdscSwCollapse | kGdscWaitMask | kGdscRetainFf, kQmpWaits | kGdscRetainFf) ||
        !wait(kPhyGdsc + kGdscCfgOff, kGdscPowerUpComplete, kGdscPowerUpComplete)) return fail("qmpDomain:gdsc-up");
  }
  // Cold exclusive QMP bring-up: pulse & deassert GCC_USB3_PHY_PRIM_BCR (0x50000) and
  // GCC_USB3_DP_PHY_PRIM_BCR (0x50008). OnePlus 13 boots with QMP GDSC on and USB3_PHY_PRIM_BCR
  // asserted (1), so journal any inherited 1->0 deassertion for symmetric restore on unplug.
  const uint32_t usbBcr = read(kUsbPhyBcr), comboBcr = read(kComboBcr);
  if (usbBcr == UINT32_MAX || comboBcr == UINT32_MAX) return fail("qmpDomain:bcr-read");
  if (domainRaised_ || ((usbBcr | comboBcr) & 1u)) {
    const unsigned beforePulse = j.count;
    if (!set(j, kUsbPhyBcr, 1, 1) || !set(j, kComboBcr, 1, 1)) return fail("qmpDomain:bcr-assert");
    delay(10);
    if (!(comboBcr & 1u)) {
      write(kComboBcr, read(kComboBcr) & ~1u);
      if (!matches(read(kComboBcr), 1, 0)) return fail("qmpDomain:combo-deassert");
    }
    if (!(usbBcr & 1u)) {
      write(kUsbPhyBcr, read(kUsbPhyBcr) & ~1u);
      if (!matches(read(kUsbPhyBcr), 1, 0)) return fail("qmpDomain:usb-deassert");
    }
    j.count = beforePulse;
    if ((comboBcr & 1u) && !set(j, kComboBcr, 1, 0)) return fail("qmpDomain:combo-journal");
    if ((usbBcr & 1u) && !set(j, kUsbPhyBcr, 1, 0)) return fail("qmpDomain:usb-journal");
  }
  return true;
}

bool DpSm8750::qmpOn() const
{
  return matches(read(kPhyGdsc), kGdscPwrOn | kGdscSwCollapse, kGdscPwrOn) &&
         clockOn(read(kPhyAux)) && clockOn(read(kPhyComAux)) &&
         matches(read(kTcsrUsb3ClkRef), 1, 1) &&
         matches(read(kUsbPhyBcr), 1, 0) && matches(read(kComboBcr), 1, 0);
}

bool DpSm8750::usb3Ready() const
{
  return qmpOn() && clockOn(read(kPhyPipe)) &&
         matches(read(kQmp + kPcs + kPcsStatus1), kPcsPhyStatus, 0) &&
         matches(read(kQmp + kPcs + kPcsSwReset), 1, 0) &&
         matches(read(kQmp + kPcs + kPcsPowerDown), 1, 1) &&
         matches(read(kQmp + kPcs + kPcsStart), 3, 3) &&
         matches(read(kQmp + kDpComPowerDown), 1, 1) &&
         matches(read(kQmp + kDpComSwReset), 1, 0) &&
         matches(read(kQmp + kDpComResetOvrd), kOvrdUsbReset | kOvrdUsbResetMux, 0) &&
         matches(read(kQmp + kDpComTypec), 3, kTypecPortSelectMux | unsigned(flipped_));
}

bool DpSm8750::qmpClocks(Journal &j)
{
  if (!sharedUsb3_ && (!set(j, kTcsrUsb3ClkRef, 1, 1) ||
                       !set(j, kPhyAux, 1, 1) || !set(j, kPhyComAux, 1, 1) ||
                       !wait(kPhyAux, kCbcrClkOff, 0) || !wait(kPhyComAux, kCbcrClkOff, 0))) return fail("qmpClocks:enable");
  // Shared GCC resets are deasserted here. DP_COM owns subsequent DP resets.
  if (!qmpOn()) return fail("qmpClocks:qmpOn");

  const uint32_t mode = read(kQmp + kDpComPhyMode);
  const uint32_t pcs = read(kQmp + kPcs + kPcsStart);
  if (mode == UINT32_MAX || pcs == UINT32_MAX || (mode & 7) > kPhyModeUsb3) return fail("qmpClocks:dpcom-mode");
  const bool usb3 = (mode & kPhyModeUsb3) && (pcs & 3);
  if (!sharedUsb3_) return !usb3 ? true : fail("qmpClocks:usb3-active");
  if (!usb3 || !usb3Ready()) return fail("qmpClocks:usb3-not-ready");

  ownsDp_ = lease_.claimDp(true, flipped_);
  if (!ownsDp_) ownsDp_ = inheritedUsb3_ = lease_.borrowUsb3ForDp(flipped_);
  return ownsDp_ ? true : fail("qmpClocks:lease");
}

bool DpSm8750::setUsbss(bool dp, bool usb, uint8_t orientation)
{
  return io_.setUsbss && io_.setUsbss(io_.mmio.context, dp, usb, orientation);
}

bool DpSm8750::dispOn() const
{
  const uint32_t ahb = read(kGcc + sm8750dpu::kGccDispAhb);
  return (clockOn(ahb) || sm8750dpu::branchHwGated(ahb)) &&
         matches(read(kDisp + sm8750dpu::kCcMdssGdsc), kGdscPwrOn | kGdscSwCollapse, kGdscPwrOn) &&
         clockOn(read(kDisp + sm8750dpu::kCcAhb));
}

bool DpSm8750::auxClocked() const
{
  return dispOn() && clockOn(read(kDisp + kCcDpAux));
}

bool DpSm8750::pulseDpReset(Journal &j, uint64_t reg, uint32_t mask)
{
  const unsigned count = j.count;
  if (!auxClocked() || !matches(read(reg), mask, 0) ||
      !set(j, reg, mask, mask) || j.count == count) return false;
  delay(1000);
  if (!auxClocked()) return false;
  const uint32_t asserted = read(reg);
  if (asserted == UINT32_MAX) return false;
  write(reg, asserted & ~mask);
  if (!matches(read(reg), mask, 0)) return false;
  --j.count;
  return true;
}

bool DpSm8750::auxClocks(Journal &j)
{
  if (!dispOn()) return fail("auxClocks:dispOff");
  constexpr uint32_t exclusive[] = {kCcDpAux, kCcDpLink, kCcDpLinkIntf, kCcDpRouterLinkIntf, kCcDpCrypto, kCcDpPixel0, kCcDpPixel1};
  for (uint32_t offset : exclusive)
    if (!clockOff(read(kDisp + offset))) return fail("auxClocks:busy-branch");

  mmcxAttempted_ = true;
  if (!io_.voteMmcx || !io_.voteMmcx(io_.mmio.context, true)) return fail("auxClocks:mmcx");
  if (!dispOn()) return fail("auxClocks:dispOff2");
  if (!set(j, kDisp + kCcDpAuxRcg + 4, kRcgMask, kRcgXo, kDisp + kCcDpAuxRcg) ||
      !set(j, kDisp + kCcDpAux, 1, 1) || !wait(kDisp + kCcDpAux, kCbcrClkOff, 0)) return fail("auxClocks:aux-cbcr");

  if (!pulseDpReset(j, kDpAhb + kAhbSwReset, 1)) return fail("auxClocks:sw-reset");
  const uint32_t version = read(kDpAhb + kAhbHwVersion);
  if (version == UINT32_MAX || !version) return fail("auxClocks:hw-version");
  return pulseDpReset(j, kDpAhb + kAhbPhyCtrl, 5) ? true : fail("auxClocks:phy-reset");
}

bool DpSm8750::linkClocks(Journal &j, uint32_t hz)
{
  if (!ready(DpResource::AuxClocks) ||
      (hz != 162000000 && hz != 270000000 && hz != 540000000 && hz != 810000000)) return false;
  return set(j, kDisp + kCcDpLinkRcg + 4, kRcgMask, kRcgDpLink, kDisp + kCcDpLinkRcg) &&
         set(j, kDisp + kCcDpLink, 1, 1) && set(j, kDisp + kCcDpLinkIntf, 1, 1);
}

bool DpSm8750::startStream(DpLink link, uint32_t pixelHz, const DpMsaTu &msa)
{
  const auto clock = pixelClock(link, pixelHz);
  const auto tu = tuWords(msa, link, pixelHz);
  const uint64_t rcg = kDisp + kCcDpPixel0Rcg, branch = kDisp + kCcDpPixel0;
  if (!clock.cfg || !tu.size) return fail("startStream:clock-tu");
  if (pixelUpdate_ || !ready(DpResource::LinkClocks) || !clockOff(read(branch)) || !wait(rcg, 1, 0))
    return fail("startStream:pixel-gate");
  pixelUpdate_ = true;
  if (!set(pixel_, rcg + kRcgM, 0xffff, clock.m) || !set(pixel_, rcg + kRcgN, 0xffff, clock.n) ||
      !set(pixel_, rcg + kRcgD, 0xffff, clock.d) || !set(pixel_, rcg + kRcgCfg, kRcgMask, clock.cfg) ||
      !updateRcg(rcg) || !set(pixel_, branch, 1, 1) || !wait(branch, kCbcrClkOff, 0))
    return fail("startStream:pixel-rcg");

  // INTF_0 supplies 1 px/clk non-widebus timing (matching PR #533 on SM8750).
  // Keep P0 TPG/BIST/timing engine off and clear DATABUS_WIDEN (bit 4).
  if (!matches(read(kDpP0 + kP0BistEnable), 1, 0) ||
      !matches(read(kDpP0 + kP0TimingEngineEn), 1, 0) ||
      !set(stream_, kDpP0 + 0x7cu, UINT32_MAX, 0u) ||   // MMSS_DP_DSC_DTO
      !set(stream_, kDpP0 + 0x88u, UINT32_MAX, 0u) ||   // MMSS_DP_ASYNC_FIFO_CONFIG
      !set(stream_, kDpP0 + kP0IntfConfig, 1u << 4, 0u))
    return fail("startStream:p0");
  const uint32_t version = read(kDpAhb + kAhbHwVersion);
  if (!version || version == UINT32_MAX) return fail("startStream:ver");
  const auto pair = [](uint32_t h, uint32_t v) { return v << 16 | h; };
  const uint32_t sync = pair(msa.hSyncWidth | (uint32_t(!msa.hSyncPositive) << 15),
                             msa.vSyncWidth | (uint32_t(!msa.vSyncPositive) << 15));
  // Linux dp_ctrl.c / PR #533 / ShengDp: safe_to_exit_level (bits 4:0) in DP_MAINLINK_LEVELS
  // and synchronous pixel clock (PIXEL0 derives from QMP VCO_DIV, same PLL as link clock).
  const uint32_t safeLevel = link.lanes >= 4 ? 5u : (link.lanes == 2 ? 8u : 14u);
  const bool ok =
         set(stream_, kDpLink + kLinkMainlinkCtrl, 3u << 23, (version >= 0x10020000 ? 3u : 1u) << 23) &&
         set(stream_, kDpLink + kLinkLevels, 0x1fu, safeLevel) &&
         set(stream_, kDpLink + kLinkConfigCtrl, 1, 1) && // synchronous clock (VCO_DIV) + static MVID
         set(stream_, kDpLink + 0x10, UINT32_MAX, msa.mvid) &&
         set(stream_, kDpLink + 0x18, UINT32_MAX, msa.nvid) &&
         set(stream_, kDpLink + kLinkTotalHorVer, UINT32_MAX, pair(msa.hTotal, msa.vTotal)) &&
         set(stream_, kDpLink + 0x20, UINT32_MAX, pair(msa.hStart, msa.vStart)) &&
         set(stream_, kDpLink + 0x24, UINT32_MAX, sync) &&
         set(stream_, kDpLink + kLinkActiveHorVer, UINT32_MAX, pair(msa.hActive, msa.vActive)) &&
         set(stream_, kDpLink + kLinkMisc, UINT32_MAX, pair((msa.misc0 | 1u) | uint32_t(msa.misc1) << 8, 0)) &&
         set(stream_, kDpLink + 0x30, UINT32_MAX, tu.boundary) &&
         set(stream_, kDpLink + 0x34, UINT32_MAX, tu.moderation) &&
         set(stream_, kDpLink + kLinkTu, UINT32_MAX, tu.size);
  return ok ? true : fail("startStream:msa");
}

bool DpSm8750::stopStream()
{
  if (!pixelUpdate_) return true;
  const uint64_t rcg = kDisp + kCcDpPixel0Rcg;
  if (!ready(DpResource::LinkClocks) || !wait(rcg, 1, 0) || !restore(stream_) ||
      !restore(pixel_) || !updateRcg(rcg))
    return false;
  pixelUpdate_ = false;
  return true;
}

bool DpSm8750::acquire(DpResource r, uint32_t hz)
{
  auto &j = journals_[unsigned(r)];
  bool ok = false;
  switch (r) {
    case DpResource::UsbGlue: {
      const uint32_t cfg = read(kGcc + kGccUsb30MockUtmiRcg + 4);
      ok = !pipePresent_ || (clockOn(read(kGcc + kGccUsb30MockUtmi)) &&
                             (matches(cfg, kRcgMask, 0) || matches(cfg, kRcgMask, kRcgXo)));
      break;
    }
    case DpResource::QmpDomain: ok = qmpDomain(j); break;
    case DpResource::QmpClocks: ok = qmpClocks(j); break;
    case DpResource::AuxClocks: ok = auxClocks(j); break;
    case DpResource::LinkClocks: ok = linkClocks(j, hz); break;
    case DpResource::Count: return false;
  }
  if (ok) enabled_ |= bit(r);
  return ok;
}

bool DpSm8750::ready(DpResource r) const
{
  if (!(enabled_ & bit(r))) return false;
  switch (r) {
    case DpResource::UsbGlue:
      if (!pipePresent_) return true;
      return surveyClocks([this](uint64_t reg) { return read(reg); }).coreOn &&
             clockOn(read(kGcc + kGccUsb30MockUtmi));
    case DpResource::QmpDomain: return matches(read(kPhyGdsc), kGdscPwrOn, kGdscPwrOn);
    case DpResource::QmpClocks: return qmpOn();
    case DpResource::AuxClocks: return auxClocked();
    case DpResource::LinkClocks:
      return ready(DpResource::AuxClocks) && clockOn(read(kDisp + kCcDpLink)) && clockOn(read(kDisp + kCcDpLinkIntf));
    case DpResource::Count: return false;
  }
  return false;
}

bool DpSm8750::release(DpResource r)
{
  auto &j = journals_[unsigned(r)];
  if (r == DpResource::LinkClocks && pixelUpdate_) return false;
  if (j.count && ((r == DpResource::AuxClocks || r == DpResource::LinkClocks) && !dispOn())) return false;
  if (!restore(j)) return false;
  if (r == DpResource::QmpClocks && sharedUsb3_ && (enabled_ & bit(r)) && !usb3Ready()) return false;
  if (r == DpResource::QmpDomain && domainRaised_) {
    if (!wait(kPhyGdsc + kGdscCfgOff, kQmpDownComplete, kQmpDownComplete) ||
        !matches(read(kPhyGdsc), kGdscPwrOn, 0)) return false;
    domainRaised_ = false;
  }
  if (r == DpResource::AuxClocks && mmcxAttempted_) {
    if (!io_.voteMmcx || !io_.voteMmcx(io_.mmio.context, false)) return false;
    mmcxAttempted_ = false;
  }
  enabled_ &= ~bit(r);
  return true;
}

bool DpSm8750::accessible(uint64_t address) const
{
  if (address == kQscratch + kQsGeneralCfg) return pipePresent_ && ready(DpResource::UsbGlue);
  if (address >= kQmp && address < kQmp + kQmpBytes) return ready(DpResource::QmpClocks);
  if ((address >= kDpAhb && address < kDpAhb + kDpAhbBytes) ||
      (address >= kDpAux && address < kDpAux + kDpAuxBytes)) return ready(DpResource::AuxClocks);
  if (address >= kDpLink && address < kDpLink + kDpLinkBytes) return ready(DpResource::LinkClocks);
  return false;
}

} // namespace sm8750dp
