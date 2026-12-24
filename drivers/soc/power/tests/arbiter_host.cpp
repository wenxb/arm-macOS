// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Sm8750UsbComboLease, Sm8750UsbcArbiter, UsbcDpObservation, and UsbcDpPanGate.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Sm8750UsbComboLease.h"
#include "Sm8750UsbcArbiter.h"
#include "UsbcObservation.h"

namespace {
int failures = 0;
#define CHECK(cond)                                                                         \
  do {                                                                                      \
    if (!(cond)) {                                                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                  \
      ++failures;                                                                           \
    }                                                                                       \
  } while (0)

Sm8750UsbcObservation makeObs(uint32_t gen, bool ready, bool connected, bool provider, uint8_t partner, uint64_t now)
{
  Sm8750UsbcObservation o = {};
  o.version = SM8750_USBC_OBSERVATION_VERSION;
  o.owned = 1;
  o.ready = ready ? 1 : 0;
  o.valid = ready ? 1 : 0;
  o.generation = gen;
  o.updated_ms = now;
  o.expires_ms = now + 15000;
  o.connector = 1;
  o.status_bytes = 9;
  uint32_t w = (connected ? (1u << 19) : 0u) | (provider ? (1u << 20) : 0u) | (1u << 21) | (uint32_t(partner & 7u) << 29);
  o.status[0] = uint8_t(w);
  o.status[1] = uint8_t(w >> 8);
  o.status[2] = uint8_t(w >> 16);
  o.status[3] = uint8_t(w >> 24);
  return o;
}

void fillPan(uint8_t out[32], uint32_t msgType, uint8_t orient, uint8_t mux, uint16_t svid, uint8_t pin, bool hpd)
{
  std::memset(out, 0, 32);
  auto put32 = [&](unsigned off, uint32_t v) {
    out[off] = uint8_t(v);
    out[off + 1] = uint8_t(v >> 8);
    out[off + 2] = uint8_t(v >> 16);
    out[off + 3] = uint8_t(v >> 24);
  };
  put32(0, 0x800cu);
  put32(4, msgType);
  put32(8, (uint32_t(svid) << 16) | 0x16u);
  out[12] = 0;
  out[13] = orient;
  out[14] = mux;
  out[20] = uint8_t((pin & 0x3fu) | (hpd ? 0x40u : 0u));
}

void testComboLease()
{
  Sm8750UsbComboLease lease;
  // USB2HOST coexists with DP4
  CHECK(lease.claimUsb2Host());
  CHECK(lease.usb2HostHeld());
  CHECK(lease.claimDp(false, false));
  CHECK(!lease.claimUsb3(false));
  lease.releaseDp();
  lease.releaseUsb2Host();
  CHECK(lease.word() == 0);

  // USB3 excludes USB2HOST and DP4, but allows same-orientation DP2 sharing
  CHECK(lease.claimUsb3(true));
  CHECK(!lease.claimUsb2Host());
  CHECK(!lease.claimDp(false, true));
  CHECK(!lease.claimDp(true, false));
  CHECK(lease.claimDp(true, true));
  CHECK(!lease.releaseUsb3(true));
  lease.releaseDp();
  CHECK(lease.releaseUsb3(true));
  CHECK(lease.word() == 0);

  // Borrow USB3 for DP2 and release together
  CHECK(lease.borrowUsb3ForDp(false));
  CHECK(lease.word() == (Sm8750UsbComboLease::kDp | 1u));
  lease.releaseDp(true);
  CHECK(lease.word() == 0);
}

void testArbiterOnePlusPanAndCoexistence()
{
  sm8750usbc::Arbiter arb;
  sm8750usbc::PolicyStore pol;
  uint8_t pan[32];

  // Connected UFP dock sinking power (partner=2 UFP, provider=false -> sink, power=2)
  arb.ucsi(makeObs(1, true, true, false, 2, 1000), 1000);
  arb.refresh(0, pol.snapshot(1000));
  CHECK(arb.plan().connected == 1);
  CHECK(arb.plan().admitted == SM8750_USBC_FN_USB2HOST);

  // OnePlus 13 PAN with msg_type == 2, DP4 pin C (3), HPD high, reverse orientation (1)
  fillPan(pan, 2u, 1, 2, 0xff01u, 3, true);
  CHECK(arb.pan(pan, sizeof pan, 1050));
  CHECK(arb.plan().pan == 1);
  CHECK(arb.plan().orientation == 1);
  CHECK(arb.plan().pin == 3);
  CHECK(arb.plan().hpd == 1);
  // Both USB2HOST (UTMI) and DP4 are simultaneously admitted!
  CHECK(arb.plan().admitted == (SM8750_USBC_FN_USB2HOST | SM8750_USBC_FN_DP));

  // Xiaomi msg_type == 1 also accepted (DP2 pin D = 4, mux 3)
  fillPan(pan, 1u, 0, 3, 0xff01u, 4, true);
  CHECK(arb.pan(pan, sizeof pan, 1100));
  CHECK(arb.plan().pin == 4);
  CHECK(arb.plan().admitted == (SM8750_USBC_FN_USB2HOST | SM8750_USBC_FN_DP));

  // USB-C PR_SWAP (provider 0 <-> 1 while partner stays connected UFP): keeps epoch, PAN, and DP admission.
  const uint64_t preSwapEp = arb.epoch();
  arb.ucsi(makeObs(1, true, true, true, 2, 1120), 1120);
  arb.refresh(0, pol.snapshot(1120));
  CHECK(arb.epoch() == preSwapEp);
  CHECK(arb.plan().power == 1 && arb.plan().pan == 1 && arb.plan().hpd == 1);
  CHECK(arb.plan().admitted == (SM8750_USBC_FN_USB2HOST | SM8750_USBC_FN_DP));
  arb.ucsi(makeObs(1, true, true, false, 2, 1140), 1140);
  arb.refresh(0, pol.snapshot(1140));
  CHECK(arb.epoch() == preSwapEp);
  CHECK(arb.plan().power == 2 && arb.plan().pan == 1 && arb.plan().hpd == 1);
  CHECK(arb.plan().admitted == (SM8750_USBC_FN_USB2HOST | SM8750_USBC_FN_DP));

  // Holding DP failure isolates USB2HOST
  const uint64_t ep = arb.epoch();
  arb.report(SM8750_USBC_FN_DP, ep, SM8750_USBC_HOLDER_HELD, 3);
  CHECK(arb.plan().admitted == SM8750_USBC_FN_USB2HOST);

  // Detach bumps epoch and clears held + PAN
  arb.ucsi(makeObs(1, true, false, false, 0, 1200), 1200);
  CHECK(arb.epoch() == ep + 1);
  CHECK(arb.plan().pan == 0);
  CHECK(arb.plan().held == 0);
  CHECK(arb.plan().admitted == 0);

  // Policy dead-man expiry zeroes function switches while keeping safety switches
  CHECK(pol.write(SM8750_USBC_SW_DP, 3, 2000) == 0);
  CHECK(pol.write(SM8750_USBC_SW_LEASE_S, 10, 2000) == 0);
  CHECK(sm8750usbc::policyGet(pol.snapshot(11000), SM8750_USBC_SW_DP, 0) == 3);
  CHECK(sm8750usbc::policyGet(pol.snapshot(13000), SM8750_USBC_SW_DP, 2) == 0);
}

void testPanGateBothTypes()
{
  UsbcDpPanGate gate;
  uint8_t pan[32];
  bool changed = false;
  fillPan(pan, 2u, 1, 2, 0xff01u, 3, true);
  uint64_t s1 = gate.receive(pan, sizeof pan, changed);
  CHECK(s1 == 1 && changed && gate.pending());
  gate.delivered(s1);
  CHECK(!gate.pending());
  // Same route does not re-trigger
  gate.receive(pan, sizeof pan, changed);
  CHECK(!changed);
  // HPD drop triggers route edge
  fillPan(pan, 2u, 1, 2, 0xff01u, 3, false);
  uint64_t s2 = gate.receive(pan, sizeof pan, changed);
  CHECK(s2 == 2 && changed && gate.pending());
}
}  // namespace

int main()
{
  testComboLease();
  testArbiterOnePlusPanAndCoexistence();
  testPanGateBothTypes();
  if (failures) {
    std::fprintf(stderr, "arbiter_host: %d failure(s)\n", failures);
    return 1;
  }
  std::puts("arbiter_host: PASS");
  return 0;
}
