// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "DpComboPhy.h"
#include "DpHotplug.h"

namespace sm8750dp {

enum class DpEdidRead : uint8_t { Ok, InvalidBuffer, AuxError, InvalidEdid };

constexpr bool dpTrainingEnabled(unsigned level, unsigned flag) { return level > 1 && flag == 1; }

// The receiver-caps retry window after an alt-mode entry: a dock or DP-to-HDMI
// bridge may initialize its upstream AUX responder over a few hundred ms while
// HPD stays high. Retried while the route's witness holds.
constexpr uint8_t kSinkCapsRetries = 15;
constexpr unsigned kSinkCapsRetryUs = 150000;

enum class DpDiscoveryStatus : uint8_t {
  Ignored, Trained, HpdLost, RouteError, CapsError, EdidError, TrainError, Disconnected, TopologyError,
  Probed,           // machdep.sm8750_usbc.dp=1: DPCD + EDID read, no link training; the route is closed again
  NoDownstreamSink, // branch device (DP-to-HDMI dock/dongle) attached with SINK_COUNT==0; awaiting IRQ_HPD
};

struct DpDiscovery {
  DpReceiverCaps caps{};
  EdidInfo edid{};
  DpEdidRead edidRead = DpEdidRead::AuxError;
  EdidStatus edidParse = EdidStatus::Ok;
  DpTrainResult training{.status = DpTrainStatus::InvalidCaps, .link = {}};
  uint8_t capsRetries = 0;    // receiver-caps retries spent in the post-entry window (0..15)
  uint8_t sinkCount = 0;      // last SINK_COUNT observed on a branch device (DFP_PRESENT=1)
  bool restorePending = false;
};

// Call from one serialized port worker. There is one lease on the shared
// combo arbiter, covering the complete interval from acquisition to restoration.
// The provider reserves the DP interrupt status for polling during that lease.
class DpAuxEngine {
 public:
  DpAuxEngine(unsigned level, DpComboPhy &combo) : DpAuxEngine(level, &combo) {}
  DpAuxEngine(unsigned level, DpComboPhy *combo) : level_(level), combo_(combo) {}
  DpAuxEngine(const DpAuxEngine &) = delete;
  DpAuxEngine &operator=(const DpAuxEngine &) = delete;

  // Handle port 0 PAN, including HPD low, exit and route changes.
  bool hpd(const PortEvent &event);
  // Keep the engine alive and retry close if a shared restore fails.
  bool close();
  void beforeClose(bool (*drain)(void *), void *context)
  {
    drain_ = drain;
    drainContext_ = context;
  }
  bool restorePending() const { return closing_; }
  // The live dp level (machdep.sm8750_usbc.dp): 1 stops discovery after DPCD + EDID, 2 or more trains. Set between events.
  void setStage(unsigned stage) { stage_ = stage; }
  // The engine holds the shared route (from a route's acquisition to its verified restoration).
  bool active() const { return owns_; }
  // After a policy close: the next event of the same generation is discovered afresh, not taken as a repeat.
  void forget()
  {
    if (!owns_) attempted_ = trained_ = false;
  }
  bool routeLost(uint32_t &generation) const
  {
    generation = activeTicket_.generation;
    return auxOn_ && !closing_ && !connected();
  }
  DpAuxStatus auxRead(uint32_t address, uint8_t *bytes, size_t length);
  DpAuxStatus auxWrite(uint32_t address, const uint8_t *bytes, size_t length);
  DpEdidRead readEdid(uint8_t *bytes, size_t capacity, size_t &length);
  DpTrainResult train();
  // Service entry point. The gate precedes route acquisition and teardown.
  DpDiscoveryStatus trainingEvent(unsigned flag, const PortEvent &event, const DpTrainingTicket &ticket,
                                   DpDiscovery &result);
  bool sendVideo(); // The caller has already configured stream timing and pixel clocks.
  bool pushIdle();

  uint32_t lastAuxStatus() const { return lastAuxStatus_; }

 private:
  struct TrainingIo;
  const unsigned level_;
  DpComboPhy *const combo_;
  unsigned stage_ = 2;
  bool owns_ = false, auxOn_ = false, mainlinkOn_ = false, trained_ = false, videoOn_ = false;
  bool (*drain_)(void *) = nullptr;
  void *drainContext_ = nullptr;
  bool attempted_ = false, closing_ = false;
  uint32_t generation_ = 0;
  const DpTrainingTicket *ticket_ = nullptr;
  DpTrainingTicket activeTicket_{};
  uint8_t pin_ = 0, orientation_ = 0;
  uint32_t savedAuxCtrl_ = 0, savedTimeout_ = 0, savedLimits_ = 0, savedAuxMasks_ = 0, lastAuxStatus_ = 0;
  DpLink link_{};
  DpReceiverCaps caps_{};

  const DpMmioOps &io() const { return combo_->ops_.mmio; }
  bool connected() const { return ticket_ ? ticket_->current() : activeTicket_.current(); }
  bool readIrqStatus(DpHpdIrq &irq);
  DpDiscoveryStatus discover(const PortEvent &event, DpDiscovery &result);
  DpTrainResult train(const DpReceiverCaps &caps);
  void ackAux(uint32_t status);
  void clearPhyIrq();
  void resetAux();
  DpAuxStatus native(uint32_t address, const uint8_t *tx, uint8_t *rx, size_t length);
  DpAuxStatus i2cTransfer(uint32_t address, const uint8_t *tx, uint8_t *rx, size_t length, uint32_t flags);
  DpAuxStatus transfer(uint32_t address, const uint8_t *tx, uint8_t *rx, size_t length, uint32_t flags);
  DpAuxStatus readEdidBlock(unsigned block, uint8_t *bytes);
  bool configureLink(DpLink link, DpDrive drive, const DpReceiverCaps &caps);
  bool setPattern(DpTrainingPattern pattern);
  bool stopMainlink();
};

} // namespace sm8750dp
