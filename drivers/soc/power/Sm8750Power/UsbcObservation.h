/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026 Leo Zhang. */
#pragma once
#include "ChargeContract.h"
#include "Sm8750UsbcContract.h"

#define SM8750_USBC_NOTIFY_GRACE_MS 1000u

static inline uint64_t sm8750_usbc_observation_deadline(uint64_t start_ms, uint64_t duration_ms)
{
    return duration_ms > UINT64_MAX - start_ms ? UINT64_MAX : start_ms + duration_ms;
}

/* Called only by the command owner's worker. An ACK's
 * MessageIn is never exposed as connector status. No commands are generated. */
static inline Sm8750UsbcObservation sm8750_usbc_observe(const Sm8750ChargeContract *c,
                                                     int owned, int ready, uint64_t now_ms)
{
    Sm8750UsbcObservation s = {};
    s.version = SM8750_USBC_OBSERVATION_VERSION;
    s.owned = owned != 0;
    s.ready = owned && ready && c->linked && c->initialized && !c->quarantined;
    s.generation = c->generation; s.seq = c->seq;
    s.updated_ms = c->updated_ms;
    s.expires_ms = sm8750_usbc_observation_deadline(c->updated_ms, SM8750_CONTRACT_FRESH_MS);
    s.valid = s.ready && c->status_valid && !c->connector_event &&
              now_ms >= c->updated_ms && now_ms - c->updated_ms <= SM8750_CONTRACT_FRESH_MS;
    if (c->notify_pending) {
        // Keep the last committed status briefly while CCI distinguishes a routine
        // command completion or status notify from an actual connector change.
        const uint64_t notify_deadline = sm8750_usbc_observation_deadline(c->notify_ms, SM8750_USBC_NOTIFY_GRACE_MS);
        if (notify_deadline < s.expires_ms) s.expires_ms = notify_deadline;
        s.valid = s.valid && now_ms >= c->notify_ms && now_ms - c->notify_ms <= SM8750_USBC_NOTIFY_GRACE_MS;
    }
    s.ucsi_version = c->version; s.connector = c->connector;
    if (s.valid) {
        s.status_bytes = c->status_bytes;
        for (unsigned i = 0; i != 16; ++i) s.status[i] = c->status_raw[i];
    }
    return s;
}

#ifdef __cplusplus
// Serialized by the arbiter lock. Keeps connector identity through temporary invalid
// samples so a committed detach or partner change can never resurrect a stale PAN.
class UsbcDpObservation {
 public:
    const Sm8750UsbcDpObservation &get() const { return sample_; }

    void revoke()
    {
        ++sample_.epoch;
        ++sample_.pending_epoch;
        sample_.ucsi.ready = sample_.ucsi.valid = 0;
        identity_ = 0;
    }

    void publish(Sm8750UsbcObservation s, uint64_t request, uint64_t committed)
    {
        const uint32_t identity = s.valid && s.status_bytes >= 9
            ? ((uint32_t(s.status[3]) << 8 | s.status[2]) & 0xe018u) : 0;
        const bool changed = identity_ && s.valid && identity != identity_;
        if (changed) ++sample_.pending_epoch;
        if (s.generation != sample_.ucsi.generation || (sample_.ucsi.ready && !s.ready) || changed)
            ++sample_.epoch;
        if (s.valid) identity_ = (identity & 8u) ? identity : 0;
        sample_.ucsi = s;
        sample_.status_request = request;
        sample_.committed_status_request = committed;
    }

 private:
    Sm8750UsbcDpObservation sample_{};
    uint32_t identity_ = 0;
};

// Route edge detector for PMIC GLINK USBC_PAN notifications (owner 0x800c, op 0x16).
// Accepts both PMIC GLINK msg_type 1 and 2 (OPLUS/OnePlus notification framing).
class UsbcDpPanGate {
 public:
    uint64_t receive(const uint8_t *data, uint32_t size, bool &changed)
    {
        changed = false;
        if (!data || size < 13 || sm8750_contract_u32(data) != 0x800cu || data[8] != 0x16u || data[12] != 0)
            return 0;
        uint32_t route = 0;
        const uint32_t msgType = sm8750_contract_u32(data + 4);
        if (size == 32 && (msgType == 1u || msgType == 2u) &&
            sm8750_contract_u32(data + 8) == 0xff010016u && (data[20] & 0x40u))
            route = uint32_t(data[13]) << 16 | uint32_t(data[14]) << 8 | (data[20] & 0x7fu);
        if (route != route_) {
            route_ = route;
            ++sequence_;
            changed = pending_ = true;
        }
        return sequence_;
    }

    void delivered(uint64_t sequence) { if (sequence && sequence == sequence_) pending_ = false; }
    bool pending() const { return pending_; }

    void reset()
    {
        ++sequence_;
        route_ = 0;
        pending_ = false;
    }

 private:
    uint64_t sequence_ = 0;
    uint32_t route_ = 0;
    bool pending_ = false;
};
#endif
