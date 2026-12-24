// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "DpSm8750Kernel.h"
#include "DpSm8750.h"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <Sm8750MmVotes.h>
#include <Sm8750SpmiObserver.h>
#include "ErhaiUsbss.h"
#include "UsbHostHw.h"
#include "../gpu/Sm8750Gpu/adreno830/platform/sm8750/Sm8750Rpmh.h"

extern "C" {
extern volatile uint32_t sm8750_mm_votes_owner;
extern volatile uint32_t sm8750_mm_votes[SM8750_MM_WORDS];
}

namespace sm8750dp {
namespace {

constexpr uint32_t kTag = 0x44503041; // DP0A
constexpr uint32_t kMmcxHbr2 = 0xc0;  // DT dp_opp_table: SVS_L1
constexpr uint32_t kMmcxPanelFloor = 0x140; // firmware panel floor (NOM_L1, covers RBR..HBR3)

struct Page {
  uint64_t base;
  IOMemoryMap *map;
};
Page gPages[64];
unsigned gPageCount;
IOMemoryMap *gSpmiMaps[3];
IOMemoryMap *gRpmhMap;
Sm8750RpmhArc gMmcx;
bool gMmcxRequested, gMmcxUncertain;
char gMmcxDetail[96] = "none";
IOMemoryMap *mapRange(uint64_t pa, uint64_t size)
{
  IODeviceMemory *memory = IODeviceMemory::withRange(pa, size);
  IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  if (memory) memory->release();
  return map;
}

uintptr_t address(uint64_t reg)
{
  const uint64_t base = reg & ~0xfffull;
  for (unsigned i = 0; i < gPageCount; ++i)
    if (gPages[i].base == base) return gPages[i].map->getVirtualAddress() + (reg - base);
  if (gPageCount == sizeof gPages / sizeof gPages[0]) return 0;
  auto *map = mapRange(base, 0x1000);
  if (!map) return 0;
  gPages[gPageCount++] = {base, map};
  return map->getVirtualAddress() + (reg - base);
}

uint32_t load(uintptr_t va)
{
  uint32_t word;
  __asm__ volatile("ldr %w0, [%1]" : "=r"(word) : "r"(va) : "memory");
  return word;
}

void store(uintptr_t va, uint32_t word)
{
  __asm__ volatile("str %w0, [%1]; dsb osh" :: "r"(word), "r"(va) : "memory");
}

uint32_t read(void *, uint64_t reg)
{
  const uintptr_t va = address(reg);
  return va ? load(va) : UINT32_MAX;
}

void write(void *, uint64_t reg, uint32_t word)
{
  if (const uintptr_t va = address(reg)) store(va, word);
}

void delay(void *, unsigned us)
{
  if (us >= 1000) IOSleep(us / 1000);
  if (us % 1000) IODelay(us % 1000);
}

void spmiDelay(void *, unsigned us)
{
  // SPMI transactions run with interrupts masked (sm8750spmi::Hold): busy-wait only, never sleep.
  if (us) IODelay(us);
}

bool mapSpmiWindows()
{
  using namespace sm8750spmi;
  constexpr uint64_t bases[3] = {kSpmiCore, kSpmiCnfg, kSpmiObsv};
  constexpr uint32_t sizes[3] = {kSpmiCoreBytes, kSpmiCnfgBytes, kSpmiObsvBytes};
  for (unsigned i = 0; i < 3; ++i) {
    if (!gSpmiMaps[i]) gSpmiMaps[i] = mapRange(bases[i], sizes[i]);
    if (!gSpmiMaps[i]) return false;
  }
  return true;
}

bool railsReady(void *)
{
  using namespace sm8750spmi;
  // Pre-map all three SPMI windows with interrupts enabled: spmiRead() masks interrupts inside
  // sm8750spmi::Hold, so lazy IODeviceMemory/zalloc inside the observer callback would panic XNU.
  if (!mapSpmiWindows()) return false;
  constexpr uint32_t sizes[3] = {kSpmiCoreBytes, kSpmiCnfgBytes, kSpmiObsvBytes};
  static const Io io{
    nullptr,
    [](void *, Window w, uint32_t off) -> uint32_t {
      const unsigned i = unsigned(w);
      if (i >= 3 || !gSpmiMaps[i] || (off & 3u) || off + 4 > sizes[i]) return UINT32_MAX;
      return load(gSpmiMaps[i]->getVirtualAddress() + off);
    },
    [](void *, Window w, uint32_t off, uint32_t val) {
      const unsigned i = unsigned(w);
      if (i < 3 && gSpmiMaps[i] && !(off & 3u) && off + 4 <= sizes[i])
        store(gSpmiMaps[i]->getVirtualAddress() + off, val);
    },
    spmiDelay,
  };
  // Shared LDOs (ldod2 0.88-0.912V, ldog3 1.2-1.256V) verified read-only via SPMI observer.
  const auto arb = spmiArbiter(io);
  if (!arb.v7) return false;

  const auto ldoReady = [&](uint16_t ppid, unsigned low, unsigned high) {
    const auto apid = spmiFindApid(io, arb, ppid).apid;
    if (apid < 0) return false;
    uint8_t type = 0, status = 0, setpoint[7]{};
    if (spmiRead(io, apid, 4, &type, 1) != ReadResult::ok || type != 4 ||
        spmiRead(io, apid, 8, &status, 1) != ReadResult::ok ||
        spmiRead(io, apid, 0x40, setpoint, sizeof setpoint) != ReadResult::ok) return false;
    const unsigned mv = setpoint[0] | unsigned(setpoint[1]) << 8;
    return (status & setpoint[6] & 0x80) && mv >= low && mv <= high;
  };
  return (ldoReady(0x3c2, 880, 912) || ldoReady(0x341, 880, 912)) &&
         (ldoReady(0x6c3, 1200, 1256) || ldoReady(0x642, 1200, 1256));
}

uint32_t rpmhLoad(void *base, uint32_t off) { return load(uintptr_t(base) + off); }
void rpmhStore(void *base, uint32_t off, uint32_t word) { store(uintptr_t(base) + off, word); }

bool loadMmcx()
{
  if (gRpmhMap) return true;
  auto *db = static_cast<Sm8750CmdDb *>(IOMallocData(sizeof(Sm8750CmdDb)));
  if (!db) {
    snprintf(gMmcxDetail, sizeof gMmcxDetail, "alloc-db");
    return false;
  }
  auto *map = mapRange(sm8750hw::kCmdDb, Sm8750CmdDbBytes);
  bool ok = false;
  int copyRc = -1, arcRc = -1;
  unsigned count = 0;
  if (map) {
    const Sm8750RpmhIo io{reinterpret_cast<void *>(map->getVirtualAddress()), rpmhLoad, nullptr, nullptr};
    copyRc = Sm8750CmdDbCopy(&io, db);
    if (!copyRc) arcRc = Sm8750CmdDbArc(db, "mmcx.lvl", &gMmcx.addr, gMmcx.vlvl, &count);
    ok = !copyRc && !arcRc;
    if (ok) gMmcx.count = uint8_t(count);
    map->release();
  }
  IOFreeData(db, sizeof(Sm8750CmdDb));
  gMmcx.present = ok;
  if (ok) gRpmhMap = mapRange(sm8750hw::kRscDrv2, sm8750hw::kRscDrv2Bytes);
  if (!gRpmhMap)
    snprintf(gMmcxDetail, sizeof gMmcxDetail, "load(map=%d copy=%d arc=%d cnt=%u)", map ? 1 : 0, copyRc, arcRc, count);
  return gRpmhMap != nullptr;
}

Sm8750RpmhIo rpmhIo()
{
  return {reinterpret_cast<void *>(gRpmhMap->getVirtualAddress()), rpmhLoad, rpmhStore, delay};
}

bool voteMmcx(void *, bool on)
{
  if (gMmcxUncertain) {
    snprintf(gMmcxDetail, sizeof gMmcxDetail, "uncertain");
    return false;
  }
  if (!on && !gMmcxRequested) return true;
  if (!loadMmcx()) return false;
  static const Sm8750MmVotesOps ops{
    nullptr,
    [](void *, unsigned resource) { return resource == SM8750_MM_MMCX ? gMmcx.addr : 0u; },
    [](void *, unsigned resource, uint32_t value, uint32_t *level) {
      return resource == SM8750_MM_MMCX ? Sm8750RpmhArcLevel(&gMmcx, value, level) : int(Sm8750RpmhArgument);
    },
    [](void *, const Sm8750MmCmd *commands, unsigned count) {
      if (count != 1) return int(Sm8750RpmhArgument);
      const Sm8750RpmhCmd cmd{commands[0].addr, commands[0].data};
      const auto io = rpmhIo();
      Sm8750RpmhResult result{};
      const int rc = Sm8750RpmhWriteActive(&io, &cmd, 1, 1, &result);
      gMmcxUncertain = rc == Sm8750RpmhTimeout || rc == Sm8750RpmhIoError;
      if (rc)
        snprintf(gMmcxDetail, sizeof gMmcxDetail, "wr(rc=%d step=%u tcs=%u busy=%#x reg=%#x)",
                 rc, result.step, result.tcs, result.busy, result.reg);
      return rc;
    },
    [](void *, uint32_t ms) { IOSleep(ms); },
    nullptr,
  };
  Sm8750MmVotes vote{};
  vote.words = sm8750_mm_votes;
  vote.lock = &sm8750_mm_votes_owner;
  vote.tag = kTag;
  // Keep DP's MMCX need separate from Sm8750Dpu's internal panel slot (SM8750_MM_DISPLAY = 2).
  vote.client = SM8750_MM_GPU;
  vote.bound_ms = 100;
  vote.floor[SM8750_MM_MMCX] = kMmcxPanelFloor;
  vote.ops = &ops;
  const uint32_t needs[SM8750_MM_RESOURCES] = {0, on ? kMmcxHbr2 : 0u, 0};
  const int vrc = sm8750_mm_votes_update(&vote, 1u << SM8750_MM_MMCX, needs);
  if (vrc != Sm8750MmOk) {
    if (vrc != Sm8750MmSend)
      snprintf(gMmcxDetail, sizeof gMmcxDetail, "mm(rc=%d on=%d)", vrc, on ? 1 : 0);
    return false;
  }
  gMmcxRequested = gMmcxRequested || on;
  const auto io = rpmhIo();
  Sm8750RpmhResult result{};
  uint32_t actual = UINT32_MAX;
  const int rc = Sm8750RpmhReadActive(&io, gMmcx.addr, &actual, &result);
  const bool ok = !rc && actual < gMmcx.count && gMmcx.vlvl[actual] >= kMmcxPanelFloor;
  if (!ok) {
    snprintf(gMmcxDetail, sizeof gMmcxDetail, "rd(on=%d rc=%d step=%u tcs=%u busy=%#x act=%#x cnt=%u vl=%#x)",
             on ? 1 : 0, rc, result.step, result.tcs, result.busy, actual, unsigned(gMmcx.count),
             actual < gMmcx.count ? unsigned(gMmcx.vlvl[actual]) : 0u);
  } else {
    snprintf(gMmcxDetail, sizeof gMmcxDetail, "ok(on=%d act=%u vl=%#x)",
             on ? 1 : 0, actual, unsigned(gMmcx.vlvl[actual]));
    if (!on) gMmcxRequested = false;
  }
  return ok;
}

bool setUsbss(void *, bool dp, bool usb, uint8_t orientation)
{
  const int rc = erhai_usbss_set_dp_mode(dp, usb, orientation);
  if (rc != 0) IOLog("Sm8750Dp: erhai_usbss_set_dp_mode(dp=%d, usb=%d, ori=%u) failed (%d)\n", dp ? 1 : 0, usb ? 1 : 0, orientation, rc);
  return rc == 0;
}

DpSm8750 gBoard({{nullptr, read, write, delay}, railsReady, voteMmcx, setUsbss}, sm8750_usbc_combo_lease);
DpComboPhy gCombo(gBoard.ops());

} // namespace

DpSm8750 &dpBoard() { return gBoard; }

DpComboPhy &dpBoardCombo() { return gCombo; }

int dpBoardOrientation()
{
  // OnePlus 13 muxes gpio61 to usb_phy (no standalone orientation GPIO input);
  // returning -1 lets DpConnector::dpWitness() rely on live UCSI orientation.
  return -1;
}

const char *dpBoardMmcxDetail() { return gMmcxDetail; }

} // namespace sm8750dp
