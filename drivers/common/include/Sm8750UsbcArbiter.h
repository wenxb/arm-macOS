/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026 Leo Zhang. */
/* The USB-C connector arbiter: ErhaiPower, the sole UCSI owner and the receiver of every port
 * notification (PAN, owner 0x800c), publishes ONE connector plan per connector epoch, and the run-time switches
 * of the port (machdep.sm8750_usbc.*). The two functions that can share the port at once take their part of
 * the board's one lease word (Sm8750UsbComboLease.h) from it at run time:
 *   USB2HOST  Sm8750UsbHost's host loan on the DWC3 with UTMI as PIPE. It locks QSCRATCH PIPE selection at UTMI
 *             and never touches QMP or the SBU switch (WCD9395 USBSS), so it coexists with 4-lane DP (pin C/E)
 *             and with a 2-lane DP route. It excludes a USB3 route (a SuperSpeed PIPE from QMP).
 *   DP        Sm8750Dp's DP4 (C/E, DP only on QMP) or DP2 (D/F) lease. It writes DP_COM and calls
 *             erhai_usbss_set_dp_mode() on ErhaiPump and only READS QSCRATCH.
 *
 * Portable: no I/O, no locks (the kernel glue in ErhaiPower's ErhaiUsbcArbiter.cpp serializes it under its lock). */
#ifndef SM8750_USBC_ARBITER_H
#define SM8750_USBC_ARBITER_H
#include <stdint.h>
#include "Sm8750UsbcContract.h"
#ifdef __cplusplus
extern "C" {
#endif

#define SM8750_USBC_PLAN_VERSION 4u
#define SM8750_USBC_POLICY_VERSION 1u

/* functions (plan.admitted / plan.held bits) */
#define SM8750_USBC_FN_USB2HOST 1u
#define SM8750_USBC_FN_DP 2u

/* the live switches (machdep.sm8750_usbc.<name>) */
enum {
    SM8750_USBC_SW_HOST = 0,        /* 0 off, 1 bounded loan (host_deadline_s), 2 attach-scoped */
    SM8750_USBC_SW_HOST_DEADLINE_S, /* 1..3600: bounded loan budget */
    SM8750_USBC_SW_STRICT,          /* 0/1: strict USB2 host gate */
    SM8750_USBC_SW_SINKHOST,        /* 0/1: host also while partner powers the bus */
    SM8750_USBC_SW_REPEATER,        /* 0/1: eUSB2 repeater host clock force at loan entry */
    SM8750_USBC_SW_SOURCE,          /* 0/1: reverse VBUS permit requests */
    SM8750_USBC_SW_DRSWAP,          /* 0/1: ask PPM for DFP data role */
    SM8750_USBC_SW_DP,              /* 0 off, 1 AUX+DPCD+EDID, 2 + link training, 3 + stream/scan-out */
    SM8750_USBC_SW_LANES,           /* 0 any pin, 4 C/E only, 2 D/F only */
    SM8750_USBC_SW_SBU_USB,         /* 0/1: keep USB D+/D- connected on WCD9395 USBSS in DP mode (default 1) */
    SM8750_USBC_SW_LEASE_S,         /* 0 no dead-man timer, 1..3600 s */
    SM8750_USBC_SW_NOPAN,           /* 0/1: strict USB2 host gate admits a no-PAN OTG UFP on plan's epoch */
    SM8750_USBC_SW_COUNT
};

typedef struct {
    uint32_t version;              /* SM8750_USBC_POLICY_VERSION */
    uint32_t serial;               /* bumps on every accepted write, renew or reset */
    uint32_t set;                  /* bit per switch: explicitly set */
    uint32_t expired;              /* the dead-man timer ran out */
    int32_t value[SM8750_USBC_SW_COUNT];
    uint64_t renewed_ms;           /* the last write or renew */
} Sm8750UsbcPolicy;

/* holder states reported into the plan (host_state / dp_state) */
enum {
    SM8750_USBC_HOLDER_OFF = 0,     /* switched off (live or structural) */
    SM8750_USBC_HOLDER_WAITING,     /* enabled, nothing to do on this connector */
    SM8750_USBC_HOLDER_REFUSED,     /* enabled, the plan or a witness refuses this connector */
    SM8750_USBC_HOLDER_RUNNING,     /* holds its lease */
    SM8750_USBC_HOLDER_HELD,        /* failed in this epoch and holds its claim */
    SM8750_USBC_HOLDER_STRUCTURAL   /* boot structure lacks this function */
};

typedef struct {
    uint32_t version;              /* SM8750_USBC_PLAN_VERSION */
    uint32_t seq;                  /* bumps on every plan change */
    uint32_t generation;           /* owner generation of UCSI sample */
    uint64_t epoch;
    uint64_t updated_ms;           /* committed UCSI sample */
    uint64_t pan_ms;               /* PAN receipt (worker time) */
    uint8_t valid;                 /* fresh, committed UCSI sample in this epoch */
    uint8_t connected;
    uint8_t partner;               /* UCSI partner type: 0 none, 1 DFP, 2 UFP, 3 cable, 4 cable+UFP, 5 debug, 6 audio */
    uint8_t power;                 /* 0 unknown, 1 we source VBUS, 2 we sink */
    uint8_t data;                  /* 0 unknown/none, 1 we are host (partner UFP), 2 we are device (partner DFP) */
    uint8_t usb_partner;           /* UCSI partner flag USB */
    uint8_t pan;                   /* a PAN of this epoch is known */
    uint8_t mux;                   /* PAN mux: 0 none, 1 USB3, 2 DP4, 3 USB3+DP2, 4 tunnel */
    uint8_t pin;                   /* DP pin assignment 1..6 = A..F, 0 none */
    uint8_t orientation;           /* PAN: 0 normal, 1 reverse, 2 none */
    uint8_t hpd, irq_hpd, dp_svid;
    uint8_t admitted;              /* functions the connector plan admits */
    uint8_t held;                  /* functions held in this epoch */
    uint8_t host_state, host_level, dp_state, dp_level;
    uint8_t reserved[3];
    uint32_t lease;                /* combo-lease word at publication */
    uint32_t policy_serial;
    uint32_t epochs, pans;         /* counters since boot */
} Sm8750UsbcPlan;

/* Implemented by ErhaiPower (ErhaiUsbcArbiter.cpp). Thread context, never blocks. */
void sm8750_usbc_plan(Sm8750UsbcPlan *out);
void sm8750_usbc_policy(Sm8750UsbcPolicy *out);
void sm8750_usbc_plan_report(uint32_t function, uint64_t epoch, uint32_t state, uint32_t level);

#ifdef __cplusplus
}

namespace sm8750usbc {

constexpr unsigned kFunctionSwitches = (1u << SM8750_USBC_SW_HOST) | (1u << SM8750_USBC_SW_SINKHOST) |
                                       (1u << SM8750_USBC_SW_SOURCE) | (1u << SM8750_USBC_SW_DRSWAP) |
                                       (1u << SM8750_USBC_SW_DP);

inline const char *switchName(unsigned sw)
{
    static const char *const names[SM8750_USBC_SW_COUNT] = {
        "host", "host_deadline_s", "strict", "sinkhost", "repeater", "source",
        "drswap", "dp", "lanes", "sbu_usb", "lease_s", "nopan"
    };
    return sw < SM8750_USBC_SW_COUNT ? names[sw] : "?";
}

inline bool switchValid(unsigned sw, int32_t v)
{
    switch (sw) {
        case SM8750_USBC_SW_HOST: return v >= 0 && v <= 2;
        case SM8750_USBC_SW_HOST_DEADLINE_S: return v >= 1 && v <= 3600;
        case SM8750_USBC_SW_DP: return v >= 0 && v <= 3;
        case SM8750_USBC_SW_LANES: return v == 0 || v == 2 || v == 4;
        case SM8750_USBC_SW_LEASE_S: return v >= 0 && v <= 3600;
        case SM8750_USBC_SW_STRICT: case SM8750_USBC_SW_SINKHOST: case SM8750_USBC_SW_REPEATER:
        case SM8750_USBC_SW_SOURCE: case SM8750_USBC_SW_DRSWAP: case SM8750_USBC_SW_SBU_USB:
        case SM8750_USBC_SW_NOPAN: return v == 0 || v == 1;
        default: return false;
    }
}

inline int32_t policyGet(const Sm8750UsbcPolicy &p, unsigned sw, int32_t bootDefault)
{
    if (p.version != SM8750_USBC_POLICY_VERSION || sw >= SM8750_USBC_SW_COUNT) return bootDefault;
    if (p.expired) return ((kFunctionSwitches >> sw) & 1u) ? 0 : bootDefault;
    return ((p.set >> sw) & 1u) ? p.value[sw] : bootDefault;
}

class PolicyStore {
 public:
    PolicyStore() { p_.version = SM8750_USBC_POLICY_VERSION; }

    int write(unsigned sw, int32_t v, uint64_t now)
    {
        if (sw >= SM8750_USBC_SW_COUNT) return -1;
        if (v == -1) p_.set &= ~(1u << sw);
        else if (!switchValid(sw, v)) return -1;
        else {
            p_.set |= 1u << sw;
            p_.value[sw] = v;
        }
        renew(now);
        return 0;
    }
    void renew(uint64_t now)
    {
        p_.renewed_ms = now;
        p_.expired = 0;
        ++p_.serial;
    }
    void reset(uint64_t now)
    {
        p_.set = 0;
        for (auto &v : p_.value) v = 0;
        renew(now);
    }
    Sm8750UsbcPolicy snapshot(uint64_t now)
    {
        const bool timer = ((p_.set >> SM8750_USBC_SW_LEASE_S) & 1u) && p_.value[SM8750_USBC_SW_LEASE_S] > 0;
        if (timer && !p_.expired && now >= p_.renewed_ms &&
            now - p_.renewed_ms > uint64_t(p_.value[SM8750_USBC_SW_LEASE_S]) * 1000u) {
            p_.expired = 1;
            ++p_.serial;
        }
        return p_;
    }
    uint64_t remaining(uint64_t now) const
    {
        if (!((p_.set >> SM8750_USBC_SW_LEASE_S) & 1u) || p_.value[SM8750_USBC_SW_LEASE_S] <= 0 || p_.expired) return 0;
        const uint64_t end = p_.renewed_ms + uint64_t(p_.value[SM8750_USBC_SW_LEASE_S]) * 1000u;
        return end > now ? end - now : 0;
    }

 private:
    Sm8750UsbcPolicy p_{};
};

// The lease word's bits (Sm8750UsbComboLease.h): USB3 normal 1, reverse 2, DP 4, USB2HOST 8.
constexpr uint32_t kLeaseUsb3 = 3, kLeaseDp = 4, kLeaseUsb2Host = 8;

inline bool pinSupported(uint8_t pin) { return pin >= 3 && pin <= 6; }        // C, D, E, F
inline unsigned pinLanes(uint8_t pin) { return pin == 3 || pin == 5 ? 4 : pin == 4 || pin == 6 ? 2 : 0; }
inline bool lanesAllowed(int32_t lanes, uint8_t pin) { return !lanes || unsigned(lanes) == pinLanes(pin); }

inline uint8_t admit(const Sm8750UsbcPlan &p, int32_t lanes)
{
    uint8_t a = 0;
    if (!p.valid || !p.connected) return 0;
    const bool ufp = p.partner == 2 || p.partner == 4;
    if (ufp && p.power && (!p.pan || (p.mux >= 1 && p.mux <= 3)) && !(p.lease & kLeaseUsb3)) a |= SM8750_USBC_FN_USB2HOST;
    const bool four = pinLanes(p.pin) == 4;
    if (p.pan && p.dp_svid && p.hpd && p.orientation <= 1 && pinSupported(p.pin) && p.mux == (four ? 2 : 3) &&
        lanesAllowed(lanes, p.pin) && !(four && (p.lease & kLeaseUsb3)))
        a |= SM8750_USBC_FN_DP;
    return uint8_t(a & ~p.held);
}

class Arbiter {
 public:
    Arbiter() { plan_.version = SM8750_USBC_PLAN_VERSION; }

    const Sm8750UsbcPlan &plan() const { return plan_; }
    uint64_t epoch() const { return plan_.epoch; }

    void ucsi(const Sm8750UsbcObservation &s, uint64_t now)
    {
        const bool fresh = sm8750_usbc_observation_fresh(&s, now);
        // Exclude bit 4 (UCSI power direction / provider): a USB-C PR_SWAP when plugging or
        // unplugging a PD charger into a dock changes power direction without detaching the
        // partner or dropping DisplayPort Alt Mode.
        const uint32_t identity = fresh ? ((uint32_t(s.status[3]) << 8 | s.status[2]) & 0xe008u) : 0;
        bool bump = s.generation != plan_.generation || (ready_ && !s.ready);
        if (identity_ && fresh && identity != identity_) bump = true;
        if (bump) newEpoch();
        ready_ = s.ready != 0;
        if (fresh) identity_ = (identity & 8u) ? identity : 0;
        Sm8750UsbcPlan n = plan_;
        n.generation = s.generation;
        n.valid = fresh;
        if (fresh) {
            const auto st = decodeStatus(s);
            n.updated_ms = s.updated_ms;
            n.connected = st.connected;
            n.partner = st.connected ? st.partner : 0;
            n.usb_partner = st.connected && st.usb;
            n.power = st.connected ? (st.provider ? 1 : 2) : 0;
            n.data = !st.connected ? 0 : (st.partner == 2 || st.partner == 4) ? 1 : st.partner == 1 ? 2 : 0;
        } else {
            n.connected = n.partner = n.usb_partner = n.power = n.data = 0;
        }
        commit(n);
    }

    // A port notification (owner 0x800c, opcode 0x16, 32 bytes).
    // Accept both PMIC GLINK msg_type 1 (request/notification) and 2 (OPLUS/OnePlus notification).
    bool pan(const uint8_t *d, uint32_t length, uint64_t now)
    {
        if (!d || length != 32 || le32(d) != 0x800cu) return false;
        const uint32_t msgType = le32(d + 4);
        if ((msgType != 1u && msgType != 2u) || (le32(d + 8) & 0xffu) != 0x16u || d[12] != 0) return false;
        Sm8750UsbcPlan n = plan_;
        n.pan = 1;
        n.pan_ms = now;
        n.orientation = d[13] <= 1 ? d[13] : 2;
        n.mux = d[14];
        const uint16_t svid = uint16_t(le32(d + 8) >> 16);
        n.dp_svid = svid == 0xff01u;
        n.pin = n.dp_svid ? uint8_t(d[20] & 0x3fu) : 0;
        n.hpd = n.dp_svid && ((d[20] & 0x40u) != 0);
        n.irq_hpd = n.dp_svid && ((d[20] & 0x80u) != 0);
        ++n.pans;
        commit(n);
        return true;
    }

    void revoke()
    {
        newEpoch();
        ready_ = false;
        identity_ = 0;
        Sm8750UsbcPlan n = plan_;
        n.valid = n.connected = n.partner = n.usb_partner = n.power = n.data = 0;
        commit(n);
    }

    void report(uint32_t function, uint64_t epoch, uint32_t state, uint32_t level)
    {
        if (epoch != plan_.epoch && state != SM8750_USBC_HOLDER_OFF && state != SM8750_USBC_HOLDER_STRUCTURAL) return;
        Sm8750UsbcPlan n = plan_;
        const uint8_t s = uint8_t(state), l = uint8_t(level);
        if (function == SM8750_USBC_FN_USB2HOST) { n.host_state = s; n.host_level = l; }
        else if (function == SM8750_USBC_FN_DP) { n.dp_state = s; n.dp_level = l; }
        else return;
        if (epoch == plan_.epoch) {
            if (state == SM8750_USBC_HOLDER_HELD) n.held = uint8_t(n.held | function);
            else if (state == SM8750_USBC_HOLDER_RUNNING || state == SM8750_USBC_HOLDER_OFF) n.held = uint8_t(n.held & ~function);
        }
        commit(n);
    }

    void refresh(uint32_t lease, const Sm8750UsbcPolicy &policy)
    {
        Sm8750UsbcPlan n = plan_;
        n.lease = lease;
        n.policy_serial = policy.serial;
        lanes_ = policyGet(policy, SM8750_USBC_SW_LANES, 0);
        commit(n);
    }

 private:
    struct Status {
        bool connected = false, provider = false, usb = false;
        uint8_t partner = 0;
    };
    static Status decodeStatus(const Sm8750UsbcObservation &s)
    {
        Status st;
        if (s.status_bytes < 9) return st;
        const uint32_t w = uint32_t(s.status[0]) | uint32_t(s.status[1]) << 8 |
                           uint32_t(s.status[2]) << 16 | uint32_t(s.status[3]) << 24;
        st.connected = ((w >> 19) & 1u) != 0;
        st.provider = ((w >> 20) & 1u) != 0;
        st.usb = ((w >> 21) & 1u) != 0;
        st.partner = uint8_t((w >> 29) & 7u);
        return st;
    }
    static uint32_t le32(const uint8_t *p)
    {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    void newEpoch()
    {
        ++plan_.epoch;
        ++plan_.epochs;
        ++plan_.seq;
        plan_.pan = plan_.mux = plan_.pin = plan_.hpd = plan_.irq_hpd = plan_.dp_svid = 0;
        plan_.orientation = 2;
        plan_.held = 0;
    }

    void commit(Sm8750UsbcPlan n)
    {
        n.admitted = admit(n, lanes_);
        if (differs(n, plan_)) {
            n.seq = plan_.seq + 1;
            plan_ = n;
        }
    }
    static bool differs(const Sm8750UsbcPlan &a, const Sm8750UsbcPlan &b)
    {
        const uint8_t *x = reinterpret_cast<const uint8_t *>(&a), *y = reinterpret_cast<const uint8_t *>(&b);
        for (unsigned i = 0; i != sizeof a; ++i)
            if (x[i] != y[i]) return true;
        return false;
    }

    Sm8750UsbcPlan plan_{};
    uint32_t identity_ = 0;
    bool ready_ = false;
    int32_t lanes_ = 0;
};

template <class Print>
inline void stateLine(const Sm8750UsbcPlan &p, const Sm8750UsbcPolicy &pol, uint64_t now, uint64_t remainingMs, Print print)
{
    static const char *const holder[] = {"off", "waiting", "refused", "running", "held", "structural-off"};
    static const char *const mux[] = {"none", "usb3", "dp4", "usb3+dp2", "tunnel"};
    auto hs = [&](uint8_t s) { return s < 6 ? holder[s] : "?"; };
    print("plan v%u seq %u gen %u epoch %llu valid %u age-ms %llu | connected %u partner %u (%s) power %s data %s usb %u | "
          "pan %u mux %u (%s) pin %c orientation %s hpd %u irq %u | admitted%s%s held%s%s | lease %#x%s%s%s | "
          "host %s/%u dp %s/%u | epochs %u pans %u",
          p.version, p.seq, p.generation, (unsigned long long)p.epoch, p.valid,
          (unsigned long long)(p.valid && now >= p.updated_ms ? now - p.updated_ms : 0),
          p.connected, p.partner,
          p.partner == 1 ? "DFP" : p.partner == 2 ? "UFP" : p.partner == 4 ? "cable+UFP" : p.partner == 3 ? "cable" : p.partner ? "other" : "none",
          p.power == 1 ? "source" : p.power == 2 ? "sink" : "-", p.data == 1 ? "host" : p.data == 2 ? "device" : "-", p.usb_partner,
          p.pan, p.mux, p.mux < 5 ? mux[p.mux] : "?", p.pin ? char('A' + p.pin - 1) : '-',
          p.orientation == 0 ? "normal" : p.orientation == 1 ? "reverse" : "none", p.hpd, p.irq_hpd,
          (p.admitted & SM8750_USBC_FN_USB2HOST) ? " usb2host" : "", (p.admitted & SM8750_USBC_FN_DP) ? " dp" : "",
          (p.held & SM8750_USBC_FN_USB2HOST) ? " usb2host" : "", (p.held & SM8750_USBC_FN_DP) ? " dp" : "",
          p.lease, (p.lease & kLeaseUsb2Host) ? " usb2host" : "",
          (p.lease & kLeaseDp) ? ((p.lease & kLeaseUsb3) ? " dp2" : " dp4") : "",
          (p.lease & kLeaseUsb3) ? " usb3" : "",
          hs(p.host_state), p.host_level, hs(p.dp_state), p.dp_level, p.epochs, p.pans);
    print(" | policy serial %u%s dead-man %llu ms |", pol.serial, pol.expired ? " EXPIRED" : "", (unsigned long long)remainingMs);
    for (unsigned sw = 0; sw != SM8750_USBC_SW_COUNT; ++sw) {
        if ((pol.set >> sw) & 1u) print(" %s=%d", switchName(sw), int(pol.value[sw]));
        else print(" %s=boot", switchName(sw));
    }
}

}  // namespace sm8750usbc
#endif
#endif
