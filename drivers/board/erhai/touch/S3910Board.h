// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus 13 (PJZ110/dodge) S3910 touch board wiring, from the live Android DTB and stock HBP driver.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace s3910board {
constexpr uint64_t gcc = 0x100000;
constexpr uint64_t se = 0xa90000;
constexpr uint64_t wrapper = 0xac0000;
constexpr uint64_t smmu = 0x15000000;
constexpr unsigned smmuSize = 0x100000;
constexpr unsigned smmuSid = 0xa3;
constexpr uint64_t tlmm = 0xf100000;

constexpr unsigned resetGpio = 161;
constexpr unsigned attentionGpio = 162;
constexpr unsigned pins[] = {48, 49, 50, 51, resetGpio, attentionGpio};
constexpr unsigned drives[] = {2, 1, 2, 1, 3, 3};
constexpr unsigned resetMs = 10;
constexpr unsigned startupMs = 80;
constexpr unsigned spiHz = 19000000;
constexpr unsigned csDelay = 50;
constexpr unsigned wordDelay = 0;

// Android live DT and cmd-db: PM Humu L4 1.8 V (cmd-db "ldob4", VRM 0x40800);
// AVDD is PM8550VS SID 9 GPIO 3 (SPPI PPID 0x98a), active high.
constexpr uint64_t rsc = 0x16520000;
constexpr unsigned rscSize = 0x10000;
constexpr uint64_t cmdDb = 0x81c60000;
constexpr unsigned cmdDbSize = 0x20000;
constexpr const char *vddName = "ldob4";
constexpr uint32_t vddVrm = 0x40800;
constexpr unsigned vddMillivolts = 1800;
constexpr unsigned powerDelayMs = 200;

constexpr uint64_t spmiCore = 0xc400000;
constexpr unsigned spmiCoreSize = 0x3000;
constexpr uint64_t spmiCnfg = 0xc42d000;
constexpr unsigned spmiCnfgSize = 0x4000;
constexpr uint64_t spmiObs = 0xc440000;
constexpr unsigned spmiObsSize = 0x80000;
constexpr uint64_t spmiChannels = 0xc500000;
constexpr unsigned spmiChannelBytes = 0x400000;
constexpr unsigned spmiEe = 0;
constexpr unsigned avddPpid = 0x98a;
constexpr unsigned avddOn = 1;

constexpr uint32_t dmaPageBytes = 4096;
constexpr size_t maxTransfer = 519;
}  // namespace s3910board
