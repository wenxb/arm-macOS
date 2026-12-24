// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "DpComboPhy.h"
#include "UsbHostHw.h"

namespace sm8750dp {
namespace {

using sm8750usbhost::kQmp;
static_assert(sm8750_dp_qmp_dp_com == 0 && sm8750_dp_qmp_serdes == kQmpDpSerdes &&
              sm8750_dp_qmp_tx_a == kQmpDpTxA && sm8750_dp_qmp_tx_b == kQmpDpTxB &&
              sm8750_dp_qmp_dp_phy == kQmpDpPhy && sm8750_dp_qmp_vco_div == kDpPhyVcoDiv);
constexpr uint64_t kPhy = kQmp + kQmpDpPhy;
constexpr uint64_t kSerdes = kQmp + kQmpDpSerdes;
constexpr uint64_t kMode = kQmp + sm8750usbhost::kDpComPhyMode;
constexpr uint64_t kTypec = kQmp + sm8750usbhost::kDpComTypec;
constexpr uint64_t kReset = kQmp + sm8750usbhost::kDpComResetOvrd;
constexpr uint64_t kComPower = kQmp + sm8750usbhost::kDpComPowerDown;
constexpr uint64_t kComReset = kQmp + sm8750usbhost::kDpComSwReset;
constexpr uint64_t kSwi = kQmp + sm8750usbhost::kDpComSwi;
constexpr uint32_t kModeMask = 7; // USB3, DP and USB4 mode bits.
constexpr uint32_t kTypecMask = sm8750usbhost::kTypecPortSelectMux | sm8750usbhost::kTypecPortSelectVal;
constexpr uint32_t kResetMask = kOvrdDpReset | kOvrdDpResetMux;
constexpr uint32_t kUsbResetMask = kOvrdUsbReset | kOvrdUsbResetMux;
constexpr uint64_t kPipeCfg = sm8750hw::kQscratch + sm8750hw::kQsGeneralCfg;
constexpr uint32_t kPipeSelect = sm8750hw::kQsPipeUtmiClkSel | sm8750hw::kQsPipe3PhystatusSw;
constexpr uint32_t kPipeDisable = sm8750hw::kQsPipeUtmiClkDis;
constexpr uint32_t kPipeMask = kPipeSelect | kPipeDisable;
constexpr uint32_t kPhyAuxPower = kPdPwrdn | kPdAux | kPdPll | kPdClamp;
// SM8750 uses the v8 serdes/TX layout with the v4 DP PHY programming model.
constexpr uint32_t kSerdesBias = 0x0dc, kSerdesResetSm = 0x118;
constexpr uint32_t kPhyIrqMask = 0x54, kPhyLaneCtl01 = 0x78, kPhyLaneCtl23 = 0x9c;
constexpr uint32_t kTxBias = 0x54, kTxHighZ = 0x58, kTxPolarity = 0x5c, kTxCursorMux = 0x20;
constexpr uint64_t kTxBanks[] = {kQmp + kQmpDpTxA, kQmp + kQmpDpTxB};

constexpr uint32_t resourceBit(DpResource resource) { return 1u << unsigned(resource); }

template <typename T>
void program(const DpMmioOps &io, uint64_t base, const T &words)
{
  for (const auto &word : words) io.write(base + word.offset, word.value);
}

// SM8750 QMP 8-bit registers return byte-replicated 32-bit words (e.g. 0x67676767, 0x01010101).
uint32_t qmpRead8(const DpMmioOps &io, uint64_t reg)
{
  const uint32_t word = io.read(reg);
  return word == UINT32_MAX ? UINT32_MAX : (word & 0xffu);
}

void qmpUpdate8(const DpMmioOps &io, uint64_t reg, uint32_t mask, uint32_t value)
{
  const uint32_t before = qmpRead8(io, reg);
  if (before != UINT32_MAX) {
    const uint32_t after = (before & ~mask) | (value & mask);
    if (after != before) io.write(reg, after);
  }
}

} // namespace

bool DpComboPhy::acquire(DpResource resource, const DpTrainingTicket *ticket, uint32_t hz)
{
  auto &io = ops_.mmio;
  if (ticket && !ticket->current()) return false;
  acquired_ |= resourceBit(resource);
  if (!ops_.acquire(io.context, resource, hz)) return false;
  for (unsigned i = 0; i <= 20; ++i) {
    if (ticket && !ticket->current()) return false;
    if (ops_.ready(io.context, resource)) return true;
    if (i != 20) io.delay(500);
  }
  return false;
}

bool DpComboPhy::release(DpResource resource)
{
  if (!(acquired_ & resourceBit(resource))) return true;
  if (!ops_.release(ops_.mmio.context, resource)) return false;
  acquired_ &= ~resourceBit(resource);
  return true;
}

bool DpComboPhy::selectPipe(uint32_t bits, const DpTrainingTicket *ticket)
{
  auto &io = ops_.mmio;
  const auto readCfg = [&] {
    return ops_.ready(io.context, DpResource::UsbGlue) ? io.read(kPipeCfg) : UINT32_MAX;
  };
  uint32_t cfg = readCfg();
  if (cfg == UINT32_MAX) return false;
  if ((cfg & kPipeMask) == bits) return true;

  pipeDirty_ = true;
  io.write(kPipeCfg, cfg | kPipeDisable);
  io.delay(100);
  if (ticket && !ticket->current()) return false;
  cfg = readCfg();
  if (cfg == UINT32_MAX) return false;
  io.write(kPipeCfg, (cfg & ~kPipeSelect) | (bits & kPipeSelect));
  io.delay(100);
  if (ticket && !ticket->current()) return false;
  cfg = readCfg();
  if (cfg == UINT32_MAX) return false;
  io.write(kPipeCfg, (cfg & ~kPipeDisable) | (bits & kPipeDisable));
  cfg = readCfg();
  return cfg != UINT32_MAX && (cfg & kPipeMask) == bits;
}

// A lease covers begin through end, including rollback after a failed checkpoint.
bool DpComboPhy::begin(unsigned level, const PinInfo &pin, bool reversed, const DpTrainingTicket *ticket)
{
  lastFail_ = "none";
  auto &io = ops_.mmio;
  if (level <= 1 || !pin.supported || (ticket && !ticket->current()) || !io.valid() || !ops_.claim || !ops_.unclaim ||
      !ops_.acquire || !ops_.ready || !ops_.release || !ops_.setUsbss) return fail("begin:args");

  const auto mode = DpComboMode(pin.qmpMode);
  if (!ops_.claim(io.context, mode, reversed)) return fail("begin:claim");
  claimed_ = true;
  requestedMode_ = mode;
  reversed_ = reversed;
  const bool shareUsb3 = mode == DpComboMode::Usb3PlusDp2Lane && ops_.sharedUsb3 && ops_.sharedUsb3(io.context);
  coldQmp_ = !shareUsb3;
  const bool needPipe = coldQmp_ && (!ops_.pipePresent || ops_.pipePresent(io.context));
  if (needPipe && !acquire(DpResource::UsbGlue, ticket)) return fail("begin:usbGlue");
  if (!acquire(DpResource::QmpDomain, ticket)) return fail("begin:qmpDomain");
  if (!acquire(DpResource::QmpClocks, ticket)) return fail("begin:qmpClocks");

  savedMode_ = qmpRead8(io, kMode);
  savedTypec_ = qmpRead8(io, kTypec);
  savedReset_ = qmpRead8(io, kReset);
  // The provider must hand over a USB-only or idle block. Refuse USB4 and an
  // existing DP route even if the provider granted the lease.
  if (savedMode_ == UINT32_MAX || savedTypec_ == UINT32_MAX || savedReset_ == UINT32_MAX ||
      (savedMode_ & kModeMask & ~sm8750usbhost::kPhyModeUsb3)) return fail("begin:saved-mode");
  if (coldQmp_) {
    savedComPower_ = qmpRead8(io, kComPower);
    savedComReset_ = qmpRead8(io, kComReset);
    savedSwi_ = qmpRead8(io, kSwi);
    if (savedComPower_ == UINT32_MAX || savedComReset_ == UINT32_MAX || savedSwi_ == UINT32_MAX) return fail("begin:saved-com");
  }
  if (!acquire(DpResource::AuxClocks, ticket) || (ticket && !ticket->current())) return fail("begin:auxClocks");
  if (needPipe) {
    if (!ops_.ready(io.context, DpResource::UsbGlue)) return fail("begin:pipe-ready");
    const uint32_t cfg = io.read(kPipeCfg);
    if (cfg == UINT32_MAX) return fail("begin:pipe-read");
    savedPipe_ = cfg & kPipeMask;
    if (!selectPipe(kPipeSelect, ticket)) return fail("begin:pipe-select");
  }

  if (ticket && !ticket->current()) return fail("begin:ticket1");
  comDirty_ = true;
  const uint32_t targetQmpMode = shareUsb3 ? uint32_t(sm8750usbhost::kPhyModeUsb3 | sm8750usbhost::kPhyModeDp)
                                           : uint32_t(sm8750usbhost::kPhyModeDp);
  const uint32_t resetMask = kResetMask | (coldQmp_ ? kUsbResetMask : 0);
  if (coldQmp_) qmpUpdate8(io, kComPower, 1, 1);
  qmpUpdate8(io, kReset, resetMask, resetMask);
  qmpUpdate8(io, kTypec, kTypecMask, sm8750usbhost::kTypecPortSelectMux |
                                     (reversed ? sm8750usbhost::kTypecPortSelectVal : 0));
  qmpUpdate8(io, kMode, kModeMask, targetQmpMode);
  qmpUpdate8(io, kReset, kResetMask, 0);
  if (coldQmp_) {
    qmpUpdate8(io, kSwi, 3, 0);
    qmpUpdate8(io, kComReset, 1, 0);
  }
  if ((qmpRead8(io, kMode) & kModeMask) != targetQmpMode ||
      (qmpRead8(io, kTypec) & kTypecMask) != (sm8750usbhost::kTypecPortSelectMux | unsigned(reversed)) ||
      (qmpRead8(io, kReset) & resetMask) != (coldQmp_ ? kUsbResetMask : 0)) return fail("begin:dpcom-verify");
  if (coldQmp_) {
    const uint32_t power = qmpRead8(io, kComPower);
    if (power == UINT32_MAX || !(power & 1) || (qmpRead8(io, kComReset) & 1) || (qmpRead8(io, kSwi) & 3)) return fail("begin:dpcom-cold-verify");
  }
  if (ticket && !ticket->current()) return fail("begin:ticket2");
  io.write(kPhy + kDpPhyPdCtl, kPhyAuxPower | kPdPsr);
  phyOn_ = true;
  io.write(kPhy + kDpPhyMode, reversed ? 0x4c : 0x5c);
  io.write(kSerdes + kSerdesBias, 0x17);
  program(io, kPhy, sm8750_dp_qmp_aux_dp_phy);
  io.write(kPhy + kPhyIrqMask, 0x1f);
  if (qmpRead8(io, kPhy + kDpPhyPdCtl) != (kPhyAuxPower | kPdPsr)) return fail("begin:phy-pdctl");
  const bool wantUsb2 = pin.usb3 || keepUsb2_;
  routeDirty_ = true;
  if (!ops_.setUsbss(io.context, true, wantUsb2, reversed ? 1u : 0u)) return fail("begin:usbss");

  __atomic_store_n(&mode_, uint8_t(mode), __ATOMIC_RELEASE);
  return true;
}

bool DpComboPhy::powerOff()
{
  auto &io = ops_.mmio;
  if (phyOn_ && !ops_.ready(io.context, DpResource::QmpClocks)) return false;
  if (link_.lanes) {
    for (uint64_t tx : kTxBanks) {
      io.write(tx + sm8750_dp_qmp_tx_swing, 0);
      io.write(tx + sm8750_dp_qmp_tx_pre_emphasis, 0);
    }
  }
  if (phyOn_) {
    io.write(kPhy + kDpPhyPdCtl, kPdPoweredOff);
    if (qmpRead8(io, kPhy + kDpPhyPdCtl) != kPdPoweredOff) return false;
  }
  phyOn_ = false;
  link_ = {};
  return true;
}

bool DpComboPhy::end()
{
  auto &io = ops_.mmio;
  if (!release(DpResource::LinkClocks) || !powerOff()) return false;

  if (comDirty_) {
    if (!ops_.ready(io.context, DpResource::QmpClocks)) return false;
    const uint32_t resetMask = kResetMask | (coldQmp_ ? kUsbResetMask : 0);
    qmpUpdate8(io, kReset, resetMask, resetMask);
    qmpUpdate8(io, kMode, kModeMask, savedMode_);
    qmpUpdate8(io, kTypec, kTypecMask, savedTypec_);
    if (coldQmp_) {
      qmpUpdate8(io, kSwi, 3, savedSwi_);
      qmpUpdate8(io, kComReset, 1, savedComReset_);
      qmpUpdate8(io, kComPower, 1, savedComPower_);
    }
    qmpUpdate8(io, kReset, resetMask, savedReset_);
    if (qmpRead8(io, kMode) != savedMode_ || qmpRead8(io, kTypec) != savedTypec_ || qmpRead8(io, kReset) != savedReset_ ||
        (coldQmp_ && (qmpRead8(io, kSwi) != savedSwi_ || qmpRead8(io, kComReset) != savedComReset_ ||
                      qmpRead8(io, kComPower) != savedComPower_))) return false;
    comDirty_ = false;
  }
  // Retain the claim and required clocks if a shared setting could not be restored.
  if (routeDirty_ && !ops_.setUsbss(io.context, false, true, 0)) return false;
  routeDirty_ = false;
  if (pipeDirty_ && !selectPipe(savedPipe_)) return false;
  pipeDirty_ = false;

  if (!release(DpResource::AuxClocks) || !release(DpResource::QmpClocks) ||
      !release(DpResource::QmpDomain) || !release(DpResource::UsbGlue)) return false;
  if (claimed_) ops_.unclaim(io.context);
  claimed_ = false;
  coldQmp_ = false;
  __atomic_store_n(&mode_, uint8_t(DpComboMode::UsbOnly), __ATOMIC_RELEASE);
  __atomic_clear(&leased_, __ATOMIC_RELEASE);
  return true;
}

bool DpComboPhy::setPhy(DpLink link, DpDrive drive, const DpTrainingTicket *ticket)
{
  DpQmpPhySettings settings;
  if ((ticket && !ticket->current()) || !validDpLaneCount(link.lanes) || !lookupDpQmpPhy(link.rateKhz, drive, settings) ||
      link.lanes > (requestedMode_ == DpComboMode::Usb3PlusDp2Lane ? 2u : 4u)) return false;

  auto &io = ops_.mmio;
  if (link.rateKhz != link_.rateKhz || link.lanes != link_.lanes) {
    if (link_.lanes) {
      if (!release(DpResource::LinkClocks) || !powerOff()) return false;
    }

    const uint32_t pair = reversed_ ? kPdLane01 : kPdLane23;
    io.write(kPhy + kDpPhyPdCtl, kPhyAuxPower | (link.lanes == 4 ? kPdLane01 | kPdLane23 : pair));
    phyOn_ = true;
    io.write(kPhy + kDpPhyCfg1, 0x0f);
    io.write(kPhy + kPhyLaneCtl01, 5);
    io.write(kPhy + kPhyLaneCtl23, 5);
    io.write(kPhy + kDpPhyVcoDiv, settings.rate->vco_div);

    program(io, kSerdes, sm8750_dp_qmp_serdes_common);
    for (unsigned i = 0; i < settings.rate->serdes_count; ++i) {
      const auto &word = settings.rate->serdes[i];
      io.write(kSerdes + word.offset, word.value);
    }
    for (uint64_t tx : kTxBanks) program(io, tx, sm8750_dp_qmp_tx_shared);

    // Start the PLL, synchronize the DP PHY, then enable its lane drivers.
    constexpr uint8_t cfgStart[] = {0x01, 0x05, 0x01, 0x09};
    for (uint8_t cfg : cfgStart) io.write(kPhy + kDpPhyCfg, cfg);
    io.write(kSerdes + kSerdesResetSm, 0x20);
    if (!io.waitSet(kSerdes + kSerdesCReadyStatus, kCReady, 500, 20, ticket)) return fail("setPhy:cready");
    if (!io.waitSet(kSerdes + kSerdesCmnStatus, kCmnFreqDone, 500, 20, ticket)) return fail("setPhy:freq");
    if (!io.waitSet(kSerdes + kSerdesCmnStatus, kCmnPllLocked, 500, 20, ticket)) return fail("setPhy:pll");

    io.write(kPhy + kDpPhyCfg, 0x19);
    if (!io.waitSet(kPhy + kDpPhyStatus, kPhyTsyncDone | kPhyReady, 500, 20, ticket)) return fail("setPhy:tsync");

    for (unsigned bank = 0; bank < 2; ++bank) {
      const bool active = link.lanes == 4 || bank == unsigned(!reversed_);
      const uint32_t bias = active ? (link.lanes == 1 ? 0x3e : 0x3f) : 0x15;
      const uint32_t highZ = active && link.lanes == 1 ? 0x13 : 0x10;
      io.write(kTxBanks[bank] + kTxHighZ, highZ);
      io.write(kTxBanks[bank] + kTxBias, bias);
    }
    io.write(kPhy + kDpPhyCfg, 0x18);
    io.delay(2000);
    if (ticket && !ticket->current()) return fail("setPhy:ticket");
    io.write(kPhy + kDpPhyCfg, 0x19);
    if (!io.waitSet(kPhy + kDpPhyStatus, kPhyReady, 500, 20, ticket)) return fail("setPhy:ready");

    for (uint64_t tx : kTxBanks) io.write(tx + kTxPolarity, 0x0a);
    if (!acquire(DpResource::LinkClocks, ticket, settings.rate->link_clk_hz)) return fail("setPhy:linkClocks");
    link_ = link;
  }

  if (ticket && !ticket->current()) return false;
  for (uint64_t tx : kTxBanks) {
    io.write(tx + sm8750_dp_qmp_tx_swing, settings.swing | kTxCursorMux);
    io.write(tx + sm8750_dp_qmp_tx_pre_emphasis, settings.preemphasis | kTxCursorMux);
  }
  return true;
}

} // namespace sm8750dp
