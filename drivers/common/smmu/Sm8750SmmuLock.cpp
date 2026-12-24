// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLocks.h>
#include <stdint.h>

extern "C" {
volatile uint32_t sm8750_apps_smmu_owner = 0;
IOLock *volatile sm8750_surface_prepare_lock = nullptr;
}
