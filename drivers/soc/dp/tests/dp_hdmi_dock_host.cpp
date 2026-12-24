// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for USB-C-to-HDMI dock/dongle compatibility on OnePlus 13 (SM8750):
//  1. Branch device (DFP_PRESENT=1 at DPCD 0x005) SINK_COUNT==0 toleration, IRQ_HPD 0->1 plug,
//     benign IRQ_HPD ignore, link-loss retrain, and IRQ_HPD 1->0 unplug with stream drain.
//  2. I2C-over-AUX EDID reads across heavy AUX_DEFER / I2C_DEFER retries (preserving MOT & offset)
//     and CTA-861 / base Standard Timing fallback selection on Pin D 2-lane bandwidth caps.
//  3. Pin D (2-lane DP + USB) coexistence with live Sm8750UsbHost UTMI USB2/Ethernet host
//     (zero QSCRATCH mutation, QMP cold 2-lane DP bring-up, WCD9395 USBSS keeps USB2 alive).
//  4. OnePlus 13 PMIC GLINK PAN msg_type==2 + gpio<0 UCSI witness + HBR3 1350 MHz pixel clock.
#include "DpAuxEngine.h"
#include "DpConnector.h"
#include "DpSm8750.h"
#include "DpStream.h"
#include "DpuSurvey.h"
#include "UsbHostHw.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

using namespace sm8750dp;
using namespace sm8750hw;
using namespace sm8750usbhost;

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %d: %s\n", __LINE__, #c); ++failures; } } while (0)

using Block = std::array<uint8_t, kEdidBlockBytes>;

static void seal(uint8_t *block)
{
  uint8_t sum = 0;
  for (size_t i = 0; i < kEdidBlockBytes - 1; ++i) sum = uint8_t(sum + block[i]);
  block[kEdidBlockBytes - 1] = uint8_t(0 - sum);
}

static void putDtd(Block &block, size_t offset, const DpTiming &t)
{
  const uint32_t clock = t.pixelKhz / 10;
  const uint8_t dtd[18] = {
    uint8_t(clock), uint8_t(clock >> 8), uint8_t(t.hActive), uint8_t(t.hBlank),
    uint8_t((t.hActive >> 8) << 4 | (t.hBlank >> 8)), uint8_t(t.vActive), uint8_t(t.vBlank),
    uint8_t((t.vActive >> 8) << 4 | (t.vBlank >> 8)), uint8_t(t.hSyncOffset), uint8_t(t.hSyncWidth),
    uint8_t((t.vSyncOffset & 15) << 4 | (t.vSyncWidth & 15)),
    uint8_t((t.hSyncOffset >> 8) << 6 | (t.hSyncWidth >> 8) << 4 |
            (t.vSyncOffset >> 4) << 2 | (t.vSyncWidth >> 4)),
    0, 0, 0, 0, 0,
    uint8_t((t.separateSync ? 0x18 : 0) | (t.hSyncPositive ? 2 : 0) |
            (t.vSyncPositive ? 4 : 0) | (t.interlaced ? 0x80 : 0)),
  };
  std::memcpy(block.data() + offset, dtd, sizeof dtd);
}

static Block makeBaseEdid(const DpTiming &preferred, uint8_t extensions, bool std1080 = false)
{
  Block b{};
  const uint8_t hdr[8] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
  std::memcpy(b.data(), hdr, 8);
  constexpr uint16_t pnp = (8 << 10) | (4 << 5) | (13); // HDM
  b[8] = uint8_t(pnp >> 8);
  b[9] = uint8_t(pnp);
  b[10] = 0x01;
  b[11] = 0x20;
  b[16] = 10;
  b[17] = 35;
  b[18] = 1;
  b[19] = 4;
  b[20] = 0x80; // digital input
  b[21] = 60;
  b[22] = 34;
  std::fill(b.begin() + 38, b.begin() + 54, 1);
  if (std1080) {
    // 1920x1080@60 (16:9 -> aspect 3, (1920/8)-31 = 209 = 0xd1, refresh 60 -> 0)
    b[38] = 0xd1;
    b[39] = 0xc0;
    // 1280x720@60 (16:9 -> (1280/8)-31 = 129 = 0x81)
    b[40] = 0x81;
    b[41] = 0xc0;
  }
  putDtd(b, 54, preferred);
  for (size_t off = 72; off <= 108; off += 18) b[off + 3] = 0x10;
  b[126] = extensions;
  seal(b.data());
  return b;
}

static std::vector<uint8_t> make4kHdmiEdid()
{
  constexpr DpTiming k4k60Rb{533250, 3840, 160, 48, 32, 2160, 62, 3, 5, true, false};
  constexpr DpTiming k1440p60{241500, 2560, 160, 48, 32, 1440, 41, 3, 5, true, false};
  Block base = makeBaseEdid(k4k60Rb, 1);
  putDtd(base, 72, k1440p60);
  seal(base.data());
  // CTA-861 rev 3: Audio Data Block (tag 1 len 3) + Video Data Block (tag 2 len 4: VIC 97, 95, 16, 4)
  Block cta{2, 3, 13, 0x40, 0x23, 0x09, 0x07, 0x07, 0x44, 97, 95, 0x90, 4};
  seal(cta.data());
  std::vector<uint8_t> out(base.begin(), base.end());
  out.insert(out.end(), cta.begin(), cta.end());
  return out;
}

// Simulated SM8750 DP controller + QMP PHY + WCD9395 USBSS + DP-to-HDMI branch converter.
struct FakeBranchHardware {
  std::unordered_map<uint64_t, uint32_t> regs;
  uint8_t dpcd[0x300]{};
  std::vector<uint8_t> edid;
  unsigned i2cDefersPerTx = 0;
  unsigned i2cDeferCounter = 0;
  unsigned totalI2cDefersSeen = 0;
  unsigned totalAuxTx = 0;
  uint8_t ddcSegment = 0;
  uint8_t ddcOffset = 0;
  bool ddcActive = false;

  // WCD9395 USBSS log
  struct UsbssCall { bool dp, usb; uint8_t ori; };
  std::vector<UsbssCall> usbssCalls;
  unsigned qscratchWrites = 0;
  unsigned drains = 0;

  // AUX FIFO state
  std::vector<uint8_t> txFifo;
  std::vector<uint8_t> rxFifo;
  size_t rxPos = 0;
  uint32_t auxIrqStatus = 0;

  FakeBranchHardware()
  {
    // DPCD: DP 1.2, HBR2 (0x14), 2 lanes (typical Pin D DP-to-HDMI dock), enhanced framing,
    // DFP_PRESENT=1 (0x005 bit 0) + TMDS/HDMI type (bits 2:1 = 2 -> value 0x05), 1 DFP (0x007 = 1).
    dpcd[0x000] = 0x12;
    dpcd[0x001] = 0x14; // HBR2
    dpcd[0x002] = 0x82; // enhanced framing + 2 lanes
    dpcd[0x003] = 0x00;
    dpcd[0x005] = 0x05; // DFP_PRESENT=1, HDMI/TMDS downstream port
    dpcd[0x007] = 0x01; // 1 downstream port
    dpcd[0x00e] = 0x00;
    setSinkCount(0);
    setLinkHealthy(false);

    // Hardware baseline: DWC3 running USB2 host on UTMI (NOT parked!), QMP USB3 collapsed.
    regs[kGcc + kGccUsb30Gdsc] = kGdscPwrOn;
    regs[kGcc + kGccUsb30Master] = kCbcrClkEnable;
    regs[kGcc + kGccCfgNocUsb3Axi] = kCbcrClkEnable;
    regs[kGcc + kGccAggreUsb3Axi] = kCbcrClkEnable;
    regs[kGcc + kGccUsb30MockUtmi] = kCbcrClkEnable;
    regs[kGcc + kGccUsb30MockUtmiRcg + 4] = 1;
    regs[kDwc3 + kGsnpsid] = (kIpDwc31 << 16) | 0x200a;
    regs[kDwc3 + kGctl] = kPrtcapHost << kGctlPrtcapShift;
    regs[kXhci + kCapLength] = 0x20;
    regs[kXhci + 0x20 + kOpUsbCmd] = kUsbCmdRun; // Actively running USB2 host!
    regs[kXhci + 0x20 + kOpUsbSts] = 0;
    regs[kQscratch + kQsGeneralCfg] = kQsPipeUtmiClkSel | kQsPipe3PhystatusSw;

    // QMP PHY collapsed (cold), DISPCC MDSS on, DP branches off.
    // Live OnePlus 13 boot state: QMP GDSC & aux/com_aux already ON, TCSR clkref OFF,
    // DP_COM mode=0x01 (byte-replicated 0x01010101), sw_reset=0x01, power_down=0x00, PCS_START=0x00.
    regs[kGcc + kGccUsb3PhyGdsc] = kGdscPwrOn;
    regs[kGcc + kGccUsb3PhyGdsc + kGdscCfgOff] = kGdscPowerUpComplete;
    regs[kGcc + kGccUsb3PhyAux] = kCbcrClkEnable;
    regs[kGcc + kGccUsb3PhyComAux] = kCbcrClkEnable;
    regs[kGcc + kGccUsb3PhyPipe] = kCbcrClkOff | kCbcrClkEnable;
    regs[kTcsrUsb3ClkRef] = 0;
    regs[kGcc + 0x50000] = 1; // Live OnePlus 13 boots with GCC_USB3_PHY_PRIM_BCR asserted (1)!
    regs[kGcc + 0x50008] = 0;
    regs[kQmp + kDpComPhyMode] = 0x01;
    regs[kQmp + kDpComSwReset] = 0x01;
    regs[kQmp + kDpComPowerDown] = 0x00;
    regs[kQmp + kPcs + kPcsSwReset] = 0x01;
    regs[kQmp + kPcs + kPcsStatus1] = 0x48;
    regs[kQmp + kPcs + kPcsStart] = 0x00;
    regs[kQmp + kQmpDpPhy + sm8750dp::kDpPhyPdCtl] = 0x78;

    regs[kGcc + sm8750dpu::kGccDispAhb] = kCbcrClkEnable;
    regs[sm8750dpu::kDispCc + sm8750dpu::kCcMdssGdsc] = kGdscPwrOn;
    regs[sm8750dpu::kDispCc + sm8750dpu::kCcAhb] = kCbcrClkEnable;
    for (uint32_t off : {kCcDpAux, kCcDpLink, kCcDpLinkIntf, kCcDpRouterLinkIntf, kCcDpCrypto, kCcDpPixel0, kCcDpPixel1})
      regs[sm8750dpu::kDispCc + off] = kCbcrClkOff;

    regs[kDpAhb + kAhbHwVersion] = 0x10020000;
    regs[kQmp + kQmpDpSerdes + kSerdesCReadyStatus] = kCReady;
    regs[kQmp + kQmpDpSerdes + kSerdesCmnStatus] = kCmnFreqDone | kCmnPllLocked;
    regs[kQmp + kQmpDpPhy + kDpPhyStatus] = kPhyTsyncDone | kPhyReady;
    regs[kDpLink + kLinkMainlinkReady] = (kMainlinkTps1 | kMainlinkTps2 | kMainlinkTps3 | kMainlinkTps4) << kMainlinkTrainingReadyShift | kMainlinkVideoReady;
  }

  void setSinkCount(uint8_t n) { dpcd[0x200] = n & 0x3f; }
  void setLinkHealthy(bool ok)
  {
    dpcd[0x202] = ok ? 0x77 : 0x00; // lanes 0,1 CR+EQ+SYM
    dpcd[0x203] = ok ? 0x77 : 0x00; // lanes 2,3
    dpcd[0x204] = ok ? 0x01 : 0x00; // interlane align
    dpcd[0x205] = 0x00;
  }

  void executeAux(uint32_t transCtrl)
  {
    ++totalAuxTx;
    rxFifo.clear();
    rxPos = 0;
    if (txFifo.size() < 4) {
      auxIrqStatus |= kAuxWrongCount;
      return;
    }
    const bool i2c = (transCtrl & kAuxI2c) != 0;
    const bool noStop = (transCtrl & kAuxNoSendStop) != 0;
    const bool isRead = (txFifo[0] & 0x10) != 0;
    const uint32_t addr = (uint32_t(txFifo[0] & 0x0f) << 16) | (uint32_t(txFifo[1]) << 8) | txFifo[2];
    const size_t len = size_t(txFifo[3]) + 1;

    if (!i2c) {
      if (isRead) {
        rxFifo.push_back(0x00); // ACK header byte consumed as `first`
        for (size_t i = 0; i < len; ++i)
          rxFifo.push_back((addr + i) < sizeof dpcd ? dpcd[addr + i] : 0);
      } else {
        for (size_t i = 0; i < len && (4 + i) < txFifo.size(); ++i) {
          if (addr + i < sizeof dpcd) dpcd[addr + i] = txFifo[4 + i];
          if (addr + i == 0x102 && (txFifo[4 + i] & 0x0f) == 1) {
            // TPS1: clock recovery done on lanes 0..1
            dpcd[0x202] = 0x11;
          } else if (addr + i == 0x102 && (txFifo[4 + i] & 0x0f) >= 2) {
            // TPS2/3/4: full EQ + interlane alignment done
            setLinkHealthy(true);
          }
        }
      }
      auxIrqStatus |= kAuxDone;
      return;
    }

    // I2C-over-AUX (DP-to-HDMI bridge translating to 100 kHz HDMI DDC)
    if (i2cDefersPerTx && i2cDeferCounter < i2cDefersPerTx) {
      ++i2cDeferCounter;
      ++totalI2cDefersSeen;
      // Alternate between hardware I2C_DEFER IRQ and wire AUX_DEFER / I2C_DEFER reply
      if (i2cDeferCounter & 1) {
        auxIrqStatus |= kAuxI2cDefer;
      } else {
        rxFifo.push_back(0x80); // kWireI2cDefer << 4
        auxIrqStatus |= kAuxNackDefer;
      }
      return;
    }
    i2cDeferCounter = 0;

    if (addr == 0x30 && !isRead && txFifo.size() >= 5) {
      ddcSegment = txFifo[4];
      ddcActive = noStop;
      auxIrqStatus |= kAuxDone;
      return;
    }
    if (addr == 0x50) {
      if (!isRead && txFifo.size() >= 5) {
        ddcOffset = txFifo[4];
        ddcActive = noStop;
        if (!noStop) ddcSegment = 0;
        auxIrqStatus |= kAuxDone;
        return;
      }
      if (isRead) {
        rxFifo.push_back(0x00); // ACK header
        const size_t base = size_t(ddcSegment) * 256u + size_t(ddcOffset);
        for (size_t i = 0; i < len; ++i)
          rxFifo.push_back(base + i < edid.size() ? edid[base + i] : 0xff);
        ddcOffset = uint8_t(ddcOffset + len);
        ddcActive = noStop;
        if (!noStop) ddcSegment = 0;
        auxIrqStatus |= kAuxDone;
        return;
      }
    }
    auxIrqStatus |= kAuxI2cNack;
  }

  uint32_t read32(uint64_t reg)
  {
    if (reg == kDpAhb + kAhbIntrStatus) return auxIrqStatus;
    if (reg == kDpAux + kAuxData) {
      if (rxPos >= rxFifo.size()) return 0;
      const uint8_t byte = rxFifo[rxPos];
      const uint32_t idx = rxPos ? uint32_t(rxPos - 1) : 0u;
      ++rxPos;
      return (idx << kAuxFifoIndexShift) | (uint32_t(byte) << kAuxFifoByteShift);
    }
    auto it = regs.find(reg);
    const uint32_t val = it == regs.end() ? 0 : it->second;
    // Real SM8750 QMP 8-bit registers return byte-replicated 32-bit words (e.g. 0x01010101, 0x67676767).
    if (reg >= kQmp && reg < kQmp + kQmpBytes) return (val & 0xffu) * 0x01010101u;
    return val;
  }

  void write32(uint64_t reg, uint32_t val)
  {
    if (reg == kQscratch + kQsGeneralCfg) ++qscratchWrites;
    if (reg == kDpAhb + kAhbIntrStatus) {
      // ACK bits are shifted by +1 from status bits
      const uint32_t ack = (val >> kDpIrqAckShift) & kAuxInterrupts;
      auxIrqStatus &= ~ack;
      auxIrqStatus = (auxIrqStatus & ~kDpIrqMaskBits) | (val & kDpIrqMaskBits);
      return;
    }
    if (reg == kDpAhb + kAhbIntrStatus2) {
      regs[reg] = val & kDpIrqMaskBits;
      return;
    }
    if (reg == kDpLink + kLinkStateCtrl && (val & kMainlinkPushIdle)) {
      regs[kDpAhb + kAhbIntrStatus2] |= kMainlinkIdleSent;
    }
    if (reg == kDpAux + kAuxData) {
      if (val & kAuxFifoIndexWrite) {
        if (val & kAuxFifoRead) rxPos = 0;
        else txFifo.clear();
      }
      if (!(val & kAuxFifoRead)) txFifo.push_back(uint8_t(val >> kAuxFifoByteShift));
      return;
    }
    if (reg == kDpAux + kAuxTransCtrl) {
      regs[reg] = val;
      if (val & kAuxGo) executeAux(val);
      return;
    }
    // Emulate GDSC & CBCR & RCG state transitions
    if (reg == kGcc + kGccUsb3PhyGdsc) {
      if (val & kGdscSwCollapse) {
        regs[reg] = (val & ~kGdscPwrOn);
        regs[reg + kGdscCfgOff] = (1u << 15); // down complete
      } else {
        regs[reg] = val | kGdscPwrOn;
        regs[reg + kGdscCfgOff] = kGdscPowerUpComplete;
      }
      return;
    }
    if (reg == kGcc + kGccUsb3PhyAux || reg == kGcc + kGccUsb3PhyComAux ||
        reg == sm8750dpu::kDispCc + kCcDpAux || reg == sm8750dpu::kDispCc + kCcDpLink ||
        reg == sm8750dpu::kDispCc + kCcDpLinkIntf || reg == sm8750dpu::kDispCc + kCcDpPixel0) {
      regs[reg] = (val & kCbcrClkEnable) ? (val & ~kCbcrClkOff) : (val | kCbcrClkOff);
      return;
    }
    if (reg == sm8750dpu::kDispCc + kCcDpAuxRcg || reg == sm8750dpu::kDispCc + kCcDpLinkRcg ||
        reg == sm8750dpu::kDispCc + kCcDpPixel0Rcg) {
      regs[reg] = val & ~1u; // UPDATE bit self-clears
      return;
    }
    regs[reg] = val;
  }
};

static PortEvent makePan(uint8_t pin, uint8_t mux, uint8_t ori, bool hpd, bool irq)
{
  PortEvent e{};
  e.valid = true;
  e.port = 0;
  e.orientation = ori;
  e.mux = mux;
  e.svid = kSvidDp;
  e.dp = true;
  e.pin = pin;
  e.hpd = hpd;
  e.irq = irq;
  return e;
}

static void testBranchDeviceIrqHpdAndPinDCoexistence()
{
  FakeBranchHardware hw;
  hw.edid = make4kHdmiEdid();
  // Simulate a real DP-to-HDMI bridge: 8 I2C/AUX DEFERs per 16-byte EDID chunk!
  hw.i2cDefersPerTx = 8;

  Sm8750UsbComboLease lease;
  // USB2/Ethernet host is actively running on the dock!
  CHECK(lease.claimUsb2Host());
  CHECK(lease.usb2HostHeld());

  DpBoardIo bio{
    {&hw,
     [](void *p, uint64_t r) { return static_cast<FakeBranchHardware *>(p)->read32(r); },
     [](void *p, uint64_t r, uint32_t v) { static_cast<FakeBranchHardware *>(p)->write32(r, v); },
     [](void *, unsigned) {}},
    [](void *) { return true; },
    [](void *, bool) { return true; },
    [](void *p, bool dp, bool usb, uint8_t ori) {
      static_cast<FakeBranchHardware *>(p)->usbssCalls.push_back({dp, usb, ori});
      return true;
    },
  };

  DpSm8750 board(bio, lease);
  DpComboPhy combo(board.ops());
  DpAuxEngine engine(2, combo);
  engine.beforeClose([](void *p) { ++static_cast<FakeBranchHardware *>(p)->drains; return true; }, &hw);

  // Step 1: Plug USB-C-to-HDMI Pin D dock WITHOUT an HDMI monitor connected (SINK_COUNT = 0).
  DpTrainingHpd hpdGen;
  const PortEvent plugNoHdmi = makePan(/*pin D*/ 4, kMuxUsb3Dp, /*normal*/ 0, /*hpd*/ true, /*irq*/ false);
  const uint32_t gen1 = hpdGen.observe(plugNoHdmi);
  const DpTrainingTicket ticket1(hpdGen, gen1);
  DpDiscovery disc{};
  const auto st1 = engine.trainingEvent(1, plugNoHdmi, ticket1, disc);
  CHECK(st1 == DpDiscoveryStatus::NoDownstreamSink);
  CHECK(disc.caps.hasSinkCount() && disc.caps.downstream == DpDownstreamPort::Tmds);
  CHECK(disc.sinkCount == 0);
  CHECK(!engine.active() && !engine.restorePending());
  // USB2 host MUST stay held, QSCRATCH MUST NOT be touched, WCD9395 restored to (dp=false, usb=true)!
  CHECK(lease.usb2HostHeld());
  CHECK(hw.qscratchWrites == 0);
  CHECK(hw.usbssCalls.size() == 2);
  CHECK(hw.usbssCalls[0].dp && hw.usbssCalls[0].usb && hw.usbssCalls[0].ori == 0);
  CHECK(!hw.usbssCalls[1].dp && hw.usbssCalls[1].usb);

  // Non-IRQ repeat PAN while SINK_COUNT == 0 stays quiet (no spurious AUX spam).
  const unsigned auxBeforeRepeat = hw.totalAuxTx;
  CHECK(engine.trainingEvent(1, plugNoHdmi, ticket1, disc) == DpDiscoveryStatus::Ignored);
  CHECK(hw.totalAuxTx == auxBeforeRepeat);

  // Step 2: Plug 4K60 HDMI monitor into dock -> branch device sends IRQ_HPD with SINK_COUNT 0 -> 1!
  hw.setSinkCount(1);
  const PortEvent irqPlug = makePan(4, kMuxUsb3Dp, 0, true, /*irq*/ true);
  CHECK(hpdGen.observe(irqPlug) == gen1); // Same USB-C route generation!
  const auto st2 = engine.trainingEvent(1, irqPlug, ticket1, disc);
  CHECK(st2 == DpDiscoveryStatus::Trained);
  CHECK(disc.sinkCount == 1);
  CHECK(disc.edidRead == DpEdidRead::Ok && disc.edidParse == EdidStatus::Ok);
  CHECK(disc.edid.hasAudio());
  CHECK(disc.training.link.lanes == 2 && disc.training.link.rateKhz == kDpHbr2Khz);
  // Verify heavy I2C/AUX DEFER retries were absorbed cleanly without failing EDID read!
  CHECK(hw.totalI2cDefersSeen >= 8 * 16);
  // Verify Pin D 2-lane HBR2 bandwidth fallback: 4K60 (533.25 MHz) rejected, falls back to 1440p60 / 4K30 / 1080p60 / 720p60!
  const auto modes = buildDpExternalModes(disc.edid, disc.training.link, DpPixelFormat::Rgb8);
  CHECK(modes.count == 4);
  CHECK(modes.modes[0].horizontal.active == 2560 && modes.modes[0].vertical.active == 1440);
  CHECK(modes.modes[1].horizontal.active == 3840 && modes.modes[1].vertical.active == 2160 &&
        ((modes.modes[1].refresh16_16 + 32768) >> 16) == 30);
  CHECK(modes.modes[2].horizontal.active == 1920 && modes.modes[2].vertical.active == 1080);
  CHECK(modes.modes[3].horizontal.active == 1280 && modes.modes[3].vertical.active == 720);
  // USB2/Ethernet host still untouched and WCD9395 keeps USB2 routed alongside DP!
  CHECK(lease.usb2HostHeld());
  CHECK(hw.qscratchWrites == 0);
  CHECK(hw.usbssCalls.back().dp && hw.usbssCalls.back().usb);

  // Step 3: Benign IRQ_HPD (link healthy, SINK_COUNT==1, no downstream change) -> Ignored, stream untouched!
  const unsigned drainsBeforeBenign = hw.drains;
  CHECK(engine.trainingEvent(1, irqPlug, ticket1, disc) == DpDiscoveryStatus::Ignored);
  CHECK(engine.active() && hw.drains == drainsBeforeBenign);

  // Step 4: Link status drop on IRQ_HPD -> drains stream, retrains, returns Trained!
  hw.setLinkHealthy(false);
  CHECK(engine.trainingEvent(1, irqPlug, ticket1, disc) == DpDiscoveryStatus::Trained);
  CHECK(hw.drains == drainsBeforeBenign + 1);
  CHECK(engine.active());

  // Step 5: HDMI cable unplugged from dock -> IRQ_HPD with SINK_COUNT 1 -> 0!
  hw.setSinkCount(0);
  const unsigned drainsBeforeUnplug = hw.drains;
  CHECK(engine.trainingEvent(1, irqPlug, ticket1, disc) == DpDiscoveryStatus::NoDownstreamSink);
  CHECK(hw.drains == drainsBeforeUnplug + 1);
  CHECK(!engine.active() && !engine.restorePending());
  CHECK(lease.usb2HostHeld()); // Dock Ethernet/USB2 STILL alive!
  CHECK(!hw.usbssCalls.back().dp && hw.usbssCalls.back().usb);

  // Step 6: HDMI cable plugged back into dock -> IRQ_HPD with SINK_COUNT 0 -> 1 brings stream right back!
  hw.setSinkCount(1);
  CHECK(engine.trainingEvent(1, irqPlug, ticket1, disc) == DpDiscoveryStatus::Trained);
  CHECK(engine.active() && lease.usb2HostHeld());

  // Clean final unplug of USB-C dock
  const PortEvent detach{};
  PortEvent detachValid = detach;
  detachValid.valid = true;
  const uint32_t gen2 = hpdGen.observe(detachValid);
  CHECK(engine.trainingEvent(1, detachValid, DpTrainingTicket(hpdGen, gen2), disc) == DpDiscoveryStatus::Disconnected);
  CHECK(!engine.active() && lease.usb2HostHeld() && hw.qscratchWrites == 0);
}

static void testPinDBandwidthFallbackMatrix()
{
  constexpr DpTiming k4k60Cta{594000, 3840, 560, 176, 88, 2160, 90, 8, 10, true, true};
  // Monitor with 4K60-only DTD + CTA-861 VIC 97 (4K60), VIC 95 (4K30), VIC 16 (1080p60), VIC 4 (720p60)
  Block base = makeBaseEdid(k4k60Cta, 1);
  Block cta{2, 3, 9, 0x40, 0x44, 97, 95, 16, 4};
  seal(cta.data());
  std::vector<uint8_t> bytes(base.begin(), base.end());
  bytes.insert(bytes.end(), cta.begin(), cta.end());

  EdidInfo edid{};
  CHECK(parseEdid(bytes.data(), bytes.size(), edid) == EdidStatus::Ok);

  // Pin D 2-lane HBR2 (8.64 Gbps): 4K60 (594 MHz) too wide -> picks 4K30 (297 MHz) first, then 1080p60, 720p60
  const auto hbr2 = buildDpExternalModes(edid, {kDpHbr2Khz, 2}, DpPixelFormat::Rgb8);
  CHECK(hbr2.count == 3);
  CHECK(hbr2.modes[0].horizontal.active == 3840 && ((hbr2.modes[0].refresh16_16 + 32768) >> 16) == 30);
  CHECK(hbr2.modes[1].horizontal.active == 1920 && ((hbr2.modes[1].refresh16_16 + 32768) >> 16) == 60);
  CHECK(hbr2.modes[2].horizontal.active == 1280 && ((hbr2.modes[2].refresh16_16 + 32768) >> 16) == 60);

  // Pin D 2-lane HBR (4.32 Gbps): 4K30 too wide -> picks 1080p60 (148.5 MHz), then 720p60
  const auto hbr = buildDpExternalModes(edid, {kDpHbrKhz, 2}, DpPixelFormat::Rgb8);
  CHECK(hbr.count == 2);
  CHECK(hbr.modes[0].horizontal.active == 1920 && hbr.modes[0].vertical.active == 1080);
  CHECK(hbr.modes[1].horizontal.active == 1280 && hbr.modes[1].vertical.active == 720);

  // Pin D 2-lane RBR (2.592 Gbps): 1080p60 too wide -> picks 720p60 (74.25 MHz)
  const auto rbr = buildDpExternalModes(edid, {kDpRbrKhz, 2}, DpPixelFormat::Rgb8);
  CHECK(rbr.count == 1 && rbr.modes[0].horizontal.active == 1280 && rbr.modes[0].vertical.active == 720);

  // Base-only 4K60 EDID with Standard Timings (1080p60 + 720p60) and NO CTA extension block:
  Block baseOnly = makeBaseEdid(k4k60Cta, 0, /*std1080*/ true);
  EdidInfo baseEdid{};
  CHECK(parseEdid(baseOnly.data(), baseOnly.size(), baseEdid) == EdidStatus::Ok);
  const auto fallback = buildDpExternalModes(baseEdid, {kDpHbr2Khz, 2}, DpPixelFormat::Rgb8);
  CHECK(fallback.count == 2);
  CHECK(fallback.modes[0].horizontal.active == 1920 && fallback.modes[0].vertical.active == 1080);
  CHECK(fallback.modes[1].horizontal.active == 1280 && fallback.modes[1].vertical.active == 720);
}

static void testOnePlus13ConnectorAndHbr3PixelClock()
{
  // OnePlus 13 PMIC GLINK USBC_PAN uses msg_type == 2 (and msg_type == 1 also accepted).
  uint8_t pan[kNotifyBytes]{};
  pan[0] = 0x0c; pan[1] = 0x80; // owner 0x800c
  pan[4] = 0x02;                // msg_type == 2
  pan[8] = kPanNotify;          // opcode 0x16
  pan[10] = 0x01; pan[11] = 0xff; // SVID 0xff01 (DP)
  pan[12] = 0;                  // port 0
  pan[13] = 1;                  // reversed orientation
  pan[14] = kMuxUsb3Dp;         // Pin D mux
  pan[20] = 0x40 | 4;           // HPD=1, Pin D
  const PortEvent e = decodeLivePortEvent(pan, sizeof pan);
  CHECK(e.valid && e.dp && e.hpd && e.pin == 4 && e.orientation == 1 && activeDpRoute(e) != 0);

  // OnePlus 13 has no standalone orientation GPIO (gpio == -1); UCSI witness verifies orientation.
  Sm8750UsbcDpObservation obs{};
  obs.ucsi.version = SM8750_USBC_OBSERVATION_VERSION;
  obs.ucsi.owned = 1;
  obs.ucsi.ready = 1;
  obs.ucsi.valid = 1;
  obs.ucsi.connector = 1;
  obs.ucsi.updated_ms = 1000;
  obs.ucsi.expires_ms = 5000;
  obs.ucsi.ucsi_version = 0x0210;
  obs.ucsi.status_bytes = 12;
  obs.ucsi.status[2] = 0x08;  // bit 19: connected
  obs.ucsi.status[10] = 0x40; // bit 86: orientation = 1 (reverse)
  CHECK(dpWitness(obs, 1200, -1, 1));
  CHECK(!dpWitness(obs, 1200, -1, 0)); // Mismatched UCSI orientation rejected!
  CHECK(!dpWitness(obs, 1200, 0, 1));  // Explicit mismatched GPIO still rejected!
  // HBR3 pixel clock parent MUST be 1350 MHz (qmp-sm8750-dp.tbl: 8.1 GHz / 6), NOT 4050 MHz!
  const PixelClock pHbr3 = pixelClock({kDpHbr3Khz, 4}, 533250000);
  const PixelClock pHbr2 = pixelClock({kDpHbr2Khz, 4}, 533250000);
  CHECK(pHbr3.cfg == 0x2201 && pHbr3.m == pHbr2.m && pHbr3.n == pHbr2.n && pHbr3.d == pHbr2.d);
  const PixelClock pRbr = pixelClock({kDpRbrKhz, 2}, 74250000);
  CHECK(pRbr.cfg == 0x2201 && pRbr.m == 11 && pRbr.n == (~(120u - 11u) & 0xffff));
}

int main()
{
  testBranchDeviceIrqHpdAndPinDCoexistence();
  testPinDBandwidthFallbackMatrix();
  testOnePlus13ConnectorAndHbr3PixelClock();
  if (failures) {
    std::printf("dp_hdmi_dock_host: %d FAILURES\n", failures);
    return 1;
  }
  std::printf("dp_hdmi_dock_host: PASS\n");
  return 0;
}
