// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// Internal hooks between ErhaiPower's worker and the USB-C connector arbiter / combo lease.
#pragma once
#include <stdint.h>
#include "Sm8750UsbcContract.h"

#ifdef __cplusplus
extern "C" {
#endif

void erhai_usbc_arbiter_start(void);
void erhai_usbc_arbiter_observe(const Sm8750UsbcObservation *snapshot, uint64_t request, uint64_t committed);
int erhai_usbc_arbiter_pan(const uint8_t *data, uint32_t length);
void erhai_usbc_arbiter_revoke(void);

#ifdef __cplusplus
}
#endif
