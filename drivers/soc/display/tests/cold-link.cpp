// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for DpuColdLink.h: the link image computed from the panel's 120 Hz mode. On the OnePlus 13 board this is the
// single-link AA569 mode (1440x3168, DSC 1.2 10bpc 8bpp, 720x22 slices); the formulas are checked structurally against the
// live DTB timing until a DPU register capture exists, and the PLL words give back the bit clock that refreshes the panel at
// its mode's rate.
#include "DpuColdLink.h"

#include <cstdio>

using namespace sm8750dpu;
using namespace sm8750dpu::cold;

static unsigned gChecks, gFailures;
#define CHECK(cond)                                                                                              \
  do {                                                                                                           \
    ++gChecks;                                                                                                   \
    if (!(cond)) {                                                                                               \
      ++gFailures;                                                                                               \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
    }                                                                                                            \
  } while (0)

static const Mode *modeAt(unsigned hz)
{
  for (const Mode &m : kModes)
    if (m.hz == hz) return &m;
  return nullptr;
}

static void boot120()
{
  const Mode *m = modeAt(120);
  CHECK(m != nullptr);
  if (!m) return;
  Image im{};
  CHECK(image(*m, &im));
  // OnePlus 13 AA569 120 Hz single-link image: active 384 compressed pclk, htotal 506, vtotal 3200, data path width 240.
  const DsiWords dsi{0x01ba003a, 0x0c700010, 0x0c7f01f9, 0x00080000, 0x00040000, im.dsi.compression};
  const IntfWords intf{0x01fa0008, 0x0018b500, 0x000007e8, 0x00001fa0, 0x0018955f, 0x01b9003a, 0x0129003a};
  const DscWords dsc{0x201202da, 3168u << 16 | 1440u, 22u << 16 | 720u};
  CHECK(differences(im, dsi, intf, dsc) == 0);
  CHECK(im.timing.htotal == 506 && im.timing.active == 384 && im.timing.vtotal == 3200 && im.timing.dataWidth == 240);
  // Every word is compared: a changed reading names its bit.
  IntfWords off = intf;
  off.dataHctl ^= 1;
  CHECK(differences(im, dsi, off, dsc) == 1u << 12);
  // VIDEO_COMPRESSION_MODE_CTRL: 1440 bytes in one packet, compressed pixel stream, one byte at the line's end, enabled.
  CHECK(im.dsi.compression == (1440u << 16 | 0x0bu << 8 | 1u));
}

static void rates120()
{
  const Mode *m = modeAt(120);
  if (!m) return;
  const Rates r = rates(*m);
  CHECK(r.modeKhz == 599808);   // 1562 x 3200 x 120 / 1000
  // One single link: 506 compressed pclk by 3200 vtotal at 120 Hz.
  const uint64_t ideal = uint64_t(506) * 3200 * 120;
  CHECK(r.pclkHz <= ideal && ideal - r.pclkHz < 1000);
  CHECK(r.byteHz * 4 == r.pclkHz * 3 && r.bitHz == r.byteHz * 8);
  Pll p{};
  CHECK(pll(r.bitHz, r.pclkHz, &p));
  CHECK(p.vcoHz == r.bitHz && p.decimal == 30);
  const uint64_t back = pllRate(p.decimal, p.fraction);
  CHECK(back <= r.bitHz && r.bitHz - back < kPllRefHz * 2 >> kPllFracBits);
  // DSI_PHY_7NM_QUIRK_V7_2 at 1.17 GHz: inverters 0xa0 (< 1.3 GHz), VCO_CONFIG_1 0x08 (< 1.557 GHz), the PHY's <= 1.5 GHz set.
  CHECK(p.clockInverters == 0xa0 && p.vcoConfig1 == 0x08 && p.analogFive1 == 0x01 && p.below1500);
  CHECK(p.outdivReg == 0 && p.bitDiv == 1 && p.pixDivBit == 6 && p.pixDivByTwo == 3);
}

static void allModes()
{
  // The driver scans out and publishes kModes[0] (Linux's preferred mode): it is the panel's highest rate.
  for (const Mode &m : kModes) CHECK(m.hz <= kModes[0].hz);
  for (const Mode &m : kModes) {
    Image im{};
    const bool built = image(m, &im);
    CHECK(built);
    if (!built) continue;
    // The INTF frame of the computed words refreshes at the mode's rate from the computed pixel clock (0.1 %).
    const uint64_t frame = uint64_t(im.intf.vsyncPeriod);
    const uint64_t milliHz = im.rate.pclkHz * 1000 / frame;
    CHECK(milliHz <= uint64_t(m.hz) * 1000 && uint64_t(m.hz) * 1000 - milliHz < uint64_t(m.hz));
    CHECK(im.intf.vsyncPeriod == im.timing.htotal * im.timing.vtotal);
    CHECK(im.dsi.total == ((im.timing.vtotal - 1) << 16 | (im.timing.htotal - 1)));
  }
}

static void pllLimits()
{
  Pll p{};
  CHECK(!pll(kPllMinHz - 1, 1, &p));
  CHECK(!pll(kPllMaxHz + 1, 1, &p));
  CHECK(!pll(1000000000, 0, &p));
  CHECK(!pll(1000000000, 1000000000 / 20, &p));   // a pixel divider past CLK_CFG0's four bits
  CHECK(v72ClockInverters(162999999) == 0xa0 && v72ClockInverters(4000000000) == 0x40 && v72ClockInverters(3999999999) == 0x00);
}

int main()
{
  boot120();
  rates120();
  allModes();
  pllLimits();
  std::printf("cold-link: %u checks, %u failures\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
