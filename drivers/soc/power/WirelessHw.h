// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board-level NU1669 Qi wireless receiver & PMIH0108 GPIO controller owned by ErhaiPower's worker thread.
#pragma once
#include <stdint.h>
#include "WirelessNu1669.h"

class IOService;

namespace erhaipower {

struct WirelessTelemetry {
    bool enabled = false;
    bool initialized = false;
    bool pmicGpioOk = false;
    bool rxEnabled = false;
    bool insertDisabled = false;
    bool rxConHigh = false;
    bool rxEventHigh = false;
    bool busActive = false;
    int32_t rxEnApid = -1;
    uint32_t rxEnOwner = 0xffu;
    int32_t insertDisApid = -1;
    uint32_t insertDisOwner = 0xffu;
    uint32_t i2cErrors = 0;
    int32_t i2cLast = 0;
    uint32_t irqsCleared = 0;
    uint32_t connects = 0;
    Nu1669Snapshot chip{};
};

void wirelessInit();
// Called on ErhaiPower's worker thread. Returns true if rx_con just rose or chip state changed
// in a way that warrants an immediate battmgr refresh.
bool wirelessPoll(bool wantRxEnabled, bool adspWlsOnline, uint64_t nowMs);
void wirelessWake();
void wirelessStop();
const WirelessTelemetry &wirelessStatus();
void wirelessPublish(IOService *service, uint64_t nowMs);

}  // namespace erhaipower
