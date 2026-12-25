// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "BatteryWire.h"
#include "ChargeContract.h"
#include "ErhaiPowerBoard.h"
#include "PowerValues.h"
namespace erhaipower {
inline int64_t divRoundSigned(int64_t num, int64_t den) {
    return num >= 0 ? (num + den / 2) / den : (num - den / 2) / den;
}

inline AdapterKind classifyAdapter(const PbmState &b, const Sm8750ChargeContract &c,
                                   const ChargeView &view, uint64_t now, bool contractKnown) {
    if (view.wireless || view.path == PathWireless)
        return view.wirelessEpp ? AdapterKind::WirelessEpp : AdapterKind::Wireless;
    if (view.path == PathPump) return AdapterKind::Supervooc;
    if (view.path == PathPps) return AdapterKind::UsbPdPps;
    if (view.path == PathFixed9) return AdapterKind::UsbPd;
    if (view.path == PathQc9) return AdapterKind::QuickCharge;
    if (view.svooc) return AdapterKind::Supervooc;
    if (contractKnown) return c.protocol == SM8750_CONTRACT_PPS ? AdapterKind::UsbPdPps : AdapterKind::UsbPd;
    if (sm8750_contract_status_fresh(&c, now) && c.connected && c.sink && c.pd) return AdapterKind::UsbPd;
    // USB property 7 (USB_ADAP_TYPE) is authoritative on this firmware (ChargeFacts.h);
    // USB property 11 (USB_REAL_TYPE) also reports HVDCP 0x80..0x82; property 6 is fallback.
    const uint32_t adap = pagani_bm_has(&b, PbmUsbAdapter) ? uint32_t(b.value[PbmUsbAdapter]) : 0;
    const uint32_t real = pagani_bm_has(&b, PbmUsbRealType) ? uint32_t(b.value[PbmUsbRealType]) : 0;
    const uint32_t type = adap ? adap : (pagani_bm_has(&b, PbmUsbType) ? uint32_t(b.value[PbmUsbType]) : 0);
    if ((adap >= 0x80u && adap <= 0x82u) || (real >= 0x80u && real <= 0x82u)) return AdapterKind::QuickCharge;
    switch (type) {
        case 8: return AdapterKind::UsbPdPps;
        case 6: case 7: case 17: return AdapterKind::UsbPd;
        case 2: case 9: return AdapterKind::Dedicated;
        case 3: return AdapterKind::UsbCdp;
        case 5: return AdapterKind::TypeC;
        case 1:
        default: return AdapterKind::UsbHost;
    }
}

inline const char *adapterDescription(AdapterKind k) {
    switch (k) {
        case AdapterKind::WirelessEpp: return "Wireless Qi EPP";
        case AdapterKind::Wireless: return "Wireless Qi";
        case AdapterKind::Supervooc: return "SUPERVOOC";
        case AdapterKind::UsbPdPps: return "PD PPS";
        case AdapterKind::UsbPd: return "PD";
        case AdapterKind::QuickCharge: return "QC";
        case AdapterKind::Dedicated: return "USB DCP";
        case AdapterKind::UsbCdp: return "USB CDP";
        case AdapterKind::TypeC: return "USB-C";
        case AdapterKind::UsbHost: return "USB";
        case AdapterKind::None: default: return nullptr;
    }
}

inline PowerValues mapPower(const PbmState &b, const Sm8750ChargeContract &c, const ChargeView &view, uint64_t now) {
    const int32_t *v = b.value;
    PowerValues p = {};
    p.percent = (int64_t(v[PbmCapacity]) + 50) / 100;
    p.fullMah = v[PbmFull] / 1000; p.designMah = v[PbmDesign] / 1000;
    p.rawMah = v[PbmChargeCounter] / 1000; p.voltageMv = v[PbmVoltage] / 1000;
    // Accept 2S dual-cell phone packs (e.g. OnePlus 13 2x3000 mAh reporting 2500..3000 mAh full /
    // 4000 mAh design from ADSP battmgr) as well as single-cell phone and tablet packs up to 20000 mAh.
    p.valid = p.percent >= 0 && p.percent <= 100 && p.fullMah >= 1500 && p.fullMah <= 20000 &&
        p.designMah >= 1500 && p.designMah <= 20000 && p.rawMah >= 0 &&
        p.rawMah <= p.fullMah + p.fullMah / 20 && p.voltageMv >= 2500 && p.voltageMv <= 5000;
    const bool wlsFallback = !v[PbmUsbOnline] && pagani_bm_has(&b, PbmWlsOnline) && v[PbmWlsOnline] != 0;
    p.online = view.modelKnown ? view.online : (v[PbmUsbOnline] != 0 || wlsFallback);
    p.wireless = p.online && (view.modelKnown ? view.wireless : wlsFallback);
    // The gauge's voltage is one cell's and its capacity that of all cells, but the current passes through the cells in series.
    p.amperageMa = int(-int64_t(v[PbmCurrent]) * kCell.series / 1000);
    p.full = p.online && (view.supervised ? view.full : v[PbmStatus] == 4 || p.percent >= 100);
    p.charging = p.online && !p.full && view.enabled && !view.limitHeld && (view.holding ||
        (-int64_t(v[PbmCurrent]) > 0 && (view.supervised || view.pump || v[PbmStatus] == 1)));
    p.toEmpty = p.amperageMa < 0 ? firmwareMinutes(pagani_bm_has(&b, PbmTimeToEmpty), v[PbmTimeToEmpty]) : 65535;
    p.toFull = p.charging ? firmwareMinutes(pagani_bm_has(&b, PbmTimeToFull), v[PbmTimeToFull]) : 65535;
    p.hasCycleCount = pagani_bm_has(&b, PbmCycles) && v[PbmCycles] >= 0;
    p.cycleCount = p.hasCycleCount ? uint32_t(v[PbmCycles]) : 0;
    p.contractKnown = p.online && !p.wireless && sm8750_contract_fresh(&c, now);
    if (p.online) {
        p.adapterKind = p.wireless
            ? (view.wirelessEpp ? AdapterKind::WirelessEpp : AdapterKind::Wireless)
            : classifyAdapter(b, c, view, now, p.contractKnown);
        p.description = adapterDescription(p.adapterKind);
    }
    if (p.contractKnown && c.pdos)
        p.hvcCount = decodeUsbHvcMenu(c.source_pdo, c.pdos, p.hvcMenu, c.object, &p.hvcIndex);
    if (p.online && p.wireless) {
        const uint32_t wlsV = pagani_bm_has(&b, PbmWlsVoltage) && v[PbmWlsVoltage] > 0
            ? uint32_t(v[PbmWlsVoltage] / 1000) : view.wlsMv;
        const uint32_t wlsI = pagani_bm_has(&b, PbmWlsCurrent) && v[PbmWlsCurrent] > 0
            ? uint32_t(v[PbmWlsCurrent] / 1000) : view.wlsMa;
        const uint32_t wlsMaxI = pagani_bm_has(&b, PbmWlsCurrentMax) && v[PbmWlsCurrentMax] > 0
            ? uint32_t(v[PbmWlsCurrentMax] / 1000)
            : (pagani_bm_has(&b, PbmWlsInputLimit) && v[PbmWlsInputLimit] > 0
                ? uint32_t(v[PbmWlsInputLimit] / 1000) : (view.wirelessEpp ? 1500u : 750u));
        p.mv = wlsV >= 3500 ? wlsV : (view.wirelessEpp ? 6000u : 5500u);
        p.ma = wlsMaxI > 0 ? wlsMaxI : (wlsI > 0 ? wlsI : 750u);
        p.watts = view.wlsMaxW ? view.wlsMaxW : (uint64_t(p.mv) * p.ma + 500000ULL) / 1000000ULL;
        p.systemVoltageInMv = wlsV;
        p.systemCurrentInMa = wlsI;
        p.systemPowerInMw = (uint64_t(p.systemVoltageInMv) * p.systemCurrentInMa + 500ULL) / 1000ULL;
    } else if (p.online && view.pump && view.pumpMv && view.pumpMa) {
        p.mv = view.pumpMv; p.ma = view.pumpMa;
        p.watts = view.pumpW ? view.pumpW : (uint64_t(p.mv) * p.ma + 500000ULL) / 1000000ULL;
        p.systemVoltageInMv = view.pumpMv;
        p.systemCurrentInMa = view.pumpMa;
        p.systemPowerInMw = (uint64_t(p.systemVoltageInMv) * p.systemCurrentInMa + 500ULL) / 1000ULL;
    } else if (p.online && view.raised) {
        p.mv = view.mv; p.ma = view.ma;
        p.watts = (uint64_t(p.mv) * p.ma + 500000ULL) / 1000000ULL;
    } else if (p.online) {
        p.mv = p.contractKnown && c.mv > 0 ? c.mv : v[PbmUsbVoltage] >= 3500000 ? v[PbmUsbVoltage] / 1000 : 5000;
        p.ma = p.contractKnown && c.ma > 0 ? c.ma : v[PbmUsbCurrentMax] > 0 ? v[PbmUsbCurrentMax] / 1000 :
            v[PbmUsbInputLimit] > 0 ? v[PbmUsbInputLimit] / 1000 : 500;
        p.watts = (uint64_t(p.mv) * p.ma + 500000ULL) / 1000000ULL;
    }
    if (p.online && !p.wireless && !(view.pump && view.pumpMv && view.pumpMa)) {
        p.systemVoltageInMv = (pagani_bm_has(&b, PbmUsbVoltage) && v[PbmUsbVoltage] > 0)
            ? uint32_t(v[PbmUsbVoltage] / 1000) : 0;
        p.systemCurrentInMa = (pagani_bm_has(&b, PbmUsbCurrent) && v[PbmUsbCurrent] > 0)
            ? uint32_t(v[PbmUsbCurrent] / 1000) : 0;
        p.systemPowerInMw = (uint64_t(p.systemVoltageInMv) * p.systemCurrentInMa + 500ULL) / 1000ULL;
    }
    p.batteryPowerMw = divRoundSigned(int64_t(p.voltageMv) * int64_t(p.amperageMa), 1000);
    const int64_t loadMw = int64_t(p.systemPowerInMw) - p.batteryPowerMw;
    p.systemLoadMw = loadMw > 0 ? uint64_t(loadMw) : 0;
    return p;
}
}
