// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure protocol and state logic for the NuVolta NU1669 Qi wireless receiver on OnePlus 13 (dodge).
// Hardware facts from live OnePlus 13 DTS (i2c@98c000 / oplus,nu1669@36) and OPLUS SM8750
// oplus_hal_nu1669.{h,c}:
//   - I2C address 0x36, 16-bit big-endian register addresses, 8-bit values
//   - Read-only chip_info SRAM window: 0x2100..0x2150 (81 bytes)
//   - Write mailbox: wait 0x212c == 0, write 1 to 0x212c, write len to 0x0000,
//     bulk write payload to 0x0001..0x000f, write chip_info offset to 0x0060
//   - PMIH0108 GPIO2 (PPID 0x789, rx_en): active-low enable (LOW = RX enabled, HIGH = sleep)
//   - PMIH0108 GPIO5 (PPID 0x78c, insert_dis): active-high force-pd (LOW = allowed, HIGH = disabled)
//   - TLMM GPIO172 (rx_con): input HIGH when coil powered by wireless TX pad
//   - TLMM GPIO108 (rx_event): input IRQ from NU1669
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace erhaipower {

constexpr uint8_t kNu1669DefaultAddr = 0x36u;
constexpr uint16_t kNu1669ChipId = 0x1669u;
constexpr uint16_t kNu1669SramBase = 0x2100u;
constexpr uint16_t kNu1669BusyReg = 0x212cu;
constexpr uint16_t kNu1669GenRwLen = 0x0000u;
constexpr uint16_t kNu1669GenRwData = 0x0001u;
constexpr uint16_t kNu1669IntTrig = 0x0060u;

constexpr uint8_t kNu1669MaxWriteLen = 15u;
constexpr unsigned kNu1669BusyPolls = 30u;
constexpr unsigned kNu1669InfoBlockBytes = 0x51u; // 0x00..0x50 inclusive

// Offsets inside struct chip_info (mapped at SRAM 0x2100 + offset).
constexpr uint8_t kNu1669OffChipId = 0x00u;
constexpr uint8_t kNu1669OffHwVer = 0x02u;
constexpr uint8_t kNu1669OffCustId = 0x03u;
constexpr uint8_t kNu1669OffFwVer = 0x04u;
constexpr uint8_t kNu1669OffRppType = 0x11u;
constexpr uint8_t kNu1669OffTxPwrCap = 0x12u;
constexpr uint8_t kNu1669OffMaxPower = 0x13u;
constexpr uint8_t kNu1669OffTxManuId = 0x14u;
constexpr uint8_t kNu1669OffIntFlag = 0x20u;
constexpr uint8_t kNu1669OffIntClear = 0x28u;
constexpr uint8_t kNu1669OffVoutSet = 0x30u;
constexpr uint8_t kNu1669OffVout = 0x34u;
constexpr uint8_t kNu1669OffIout = 0x36u;
constexpr uint8_t kNu1669OffVrect = 0x38u;
constexpr uint8_t kNu1669OffTj = 0x3eu;
constexpr uint8_t kNu1669OffVacAcdrv = 0x4fu;
constexpr uint16_t kNu1669LdoOnMinMv = 4000u;
constexpr uint8_t kNu1669OffSysMode = 0x50u;

constexpr uint8_t kNu1669ModeBpp = 0x04u;
constexpr uint8_t kNu1669ModeEpp = 0x31u;
constexpr uint8_t kNu1669VacAcdrvOk = 0x5au;

constexpr uint32_t kNu1669IrqLdoOn = 1u << 7;
constexpr uint32_t kNu1669IrqLdoOff = 1u << 8;
constexpr uint32_t kNu1669IrqEppCap = 1u << 9;
constexpr uint32_t kNu1669IrqErrAll = 0xffffffffu;

struct Nu1669Snapshot {
    bool valid = false;
    uint16_t chipId = 0;
    uint8_t hwVersion = 0;
    uint8_t customerId = 0;
    uint8_t fwVersion = 0;
    uint8_t rppType = 0;
    uint8_t txPowerCap = 0; // units of 0.5 W (0x0a = 5 W, 0x14 = 10 W, 0x16 = 11 W, 0x1e = 15 W)
    uint8_t maxPower = 0;
    uint16_t txManuId = 0;
    uint32_t intFlag = 0;
    uint16_t voutMv = 0;
    uint16_t ioutMa = 0;
    bool ldoOnline() const { return valid && voutMv >= kNu1669LdoOnMinMv; }
    uint16_t vrectMv = 0;
    uint16_t tjRaw = 0;
    uint8_t vacAcdrvState = 0;
    uint8_t sysMode = 0;

    bool isEpp() const { return valid && rppType == kNu1669ModeEpp; }
    bool isBpp() const { return valid && rppType == kNu1669ModeBpp; }
    bool vacAcdrvOk() const { return valid && vacAcdrvState == kNu1669VacAcdrvOk; }
    uint16_t txPowerMw() const {
        if (!valid) return 0;
        if (txPowerCap > 0) return uint16_t(uint32_t(txPowerCap) * 500u);
        return isEpp() ? 10000u : 5000u;
    }
    const char *modeName() const {
        if (!valid) return "unknown";
        if (rppType == kNu1669ModeEpp) return "EPP";
        if (rppType == kNu1669ModeBpp) return "BPP";
        return "other";
    }
};

inline uint16_t nu1669Le16(const uint8_t *p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

inline uint32_t nu1669Le32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline bool decodeNu1669Block(const uint8_t block[kNu1669InfoBlockBytes], Nu1669Snapshot &out) {
    out = {};
    const uint16_t id = nu1669Le16(block + kNu1669OffChipId);
    if (id != kNu1669ChipId) return false;
    out.valid = true;
    out.chipId = id;
    out.hwVersion = block[kNu1669OffHwVer];
    out.customerId = block[kNu1669OffCustId];
    out.fwVersion = block[kNu1669OffFwVer];
    out.rppType = block[kNu1669OffRppType];
    out.txPowerCap = block[kNu1669OffTxPwrCap];
    out.maxPower = block[kNu1669OffMaxPower];
    out.txManuId = nu1669Le16(block + kNu1669OffTxManuId);
    out.intFlag = nu1669Le32(block + kNu1669OffIntFlag);
    out.voutMv = nu1669Le16(block + kNu1669OffVout);
    out.ioutMa = nu1669Le16(block + kNu1669OffIout);
    out.vrectMv = nu1669Le16(block + kNu1669OffVrect);
    out.tjRaw = nu1669Le16(block + kNu1669OffTj);
    out.vacAcdrvState = block[kNu1669OffVacAcdrv];
    out.sysMode = block[kNu1669OffSysMode];
    return true;
}

inline bool nu1669WirelessOnline(bool adspWlsOnline, bool rxConHigh, const Nu1669Snapshot &chip) {
    return adspWlsOnline || (rxConHigh && chip.ldoOnline());
}

// Coexistence policy (oplus_chg_wls.c usb_int_work): keep RX enabled (rx_en LOW) only when
// the driver is running and USB is neither powering nor connected to the port.
inline bool nu1669WantRxEnabled(bool usbOnline, bool usbConnected, bool stop) {
    return !stop && !usbOnline && !usbConnected;
}

struct Nu1669BusOps {
    void *ctx = nullptr;
    int (*read)(void *ctx, uint16_t reg, uint8_t *buf, uint8_t len) = nullptr;
    int (*write)(void *ctx, uint16_t reg, const uint8_t *buf, uint8_t len) = nullptr;
    void (*sleepUs)(void *ctx, unsigned us) = nullptr;
};

// Reads the 81-byte chip_info window in chunks of <= 32 bytes.
inline int readNu1669Snapshot(const Nu1669BusOps &io, Nu1669Snapshot &out) {
    if (!io.read) return -1;
    uint8_t buf[kNu1669InfoBlockBytes] = {};
    unsigned off = 0;
    while (off < kNu1669InfoBlockBytes) {
        const uint8_t chunk = (kNu1669InfoBlockBytes - off) > 32u ? 32u : uint8_t(kNu1669InfoBlockBytes - off);
        const int rc = io.read(io.ctx, uint16_t(kNu1669SramBase + off), buf + off, chunk);
        if (rc != 0) return rc;
        off += chunk;
    }
    return decodeNu1669Block(buf, out) ? 0 : -2;
}

// Writes up to 15 bytes to NU1669 chip_info via the MCU mailbox (oplus_hal_nu1669.c __nu1669_reg_write).
inline int writeNu1669Info(const Nu1669BusOps &io, uint8_t offset, const uint8_t *data, uint8_t len) {
    if (!io.read || !io.write || !data || len == 0 || len > kNu1669MaxWriteLen) return -1;
    uint8_t busy = 0;
    for (unsigned i = 0; i < kNu1669BusyPolls; ++i) {
        int rc = io.read(io.ctx, kNu1669BusyReg, &busy, 1);
        if (rc != 0) return rc;
        if (busy == 0) {
            const uint8_t one = 1;
            rc = io.write(io.ctx, kNu1669BusyReg, &one, 1);
            if (rc != 0) return rc;
            break;
        }
        if (io.sleepUs) io.sleepUs(io.ctx, 1000u);
    }
    int rc = io.write(io.ctx, kNu1669GenRwLen, &len, 1);
    if (rc != 0) return rc;
    rc = io.write(io.ctx, kNu1669GenRwData, data, len);
    if (rc != 0) return rc;
    return io.write(io.ctx, kNu1669IntTrig, &offset, 1);
}

inline int clearNu1669Irq(const Nu1669BusOps &io, uint32_t intFlag) {
    if (intFlag == 0 || intFlag == kNu1669IrqErrAll) return 0;
    const uint8_t le[4] = {
        uint8_t(intFlag), uint8_t(intFlag >> 8), uint8_t(intFlag >> 16), uint8_t(intFlag >> 24),
    };
    return writeNu1669Info(io, kNu1669OffIntClear, le, 4);
}

}  // namespace erhaipower
