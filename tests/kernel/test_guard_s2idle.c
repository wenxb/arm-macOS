// SPDX-License-Identifier: APSL-2.0
// Host test for boot-guard CPU-quiet reset across s2idle suspend/wake cycles (sm8750_guard_policy.h).

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "sm8750_guard_policy.h"

static void
test_active_sleep_always_resets(void)
{
	uint32_t seen = 0;
	assert(sm8750_guard_cpu_s2idle_reset(true, 1, &seen));
	assert(seen == 1);
	/* Still sleeping at the same epoch: must keep resetting rather than checking parked CPUs. */
	assert(sm8750_guard_cpu_s2idle_reset(true, 1, &seen));
	assert(seen == 1);
}

static void
test_completed_sleep_between_ticks_resets_once(void)
{
	uint32_t seen = 0;
	uint32_t last_irqs = 100;
	uint8_t quiet = 0;

	/* Before sleep: one unanswered poke leaves quiet == 1 (one tick away from reset). */
	assert(!sm8750_guard_cpu_quiet(100, &last_irqs, &quiet, true, true));
	assert(quiet == 1);

	/* Full s2idle cycle enters (epoch=1) and exits (epoch=2) between guard ticks. */
	assert(sm8750_guard_cpu_s2idle_reset(false, 2, &seen));
	assert(seen == 2);

	/* Simulating machine_routines.c resetting quiet/poked and capturing baseline irqs on wake. */
	quiet = 0;
	bool poked = false;
	last_irqs = 100;

	/* Next tick after wake is normal (no epoch change): not yet poked, so quiet stays 0. */
	assert(!sm8750_guard_cpu_s2idle_reset(false, 2, &seen));
	assert(!sm8750_guard_cpu_quiet(100, &last_irqs, &quiet, poked, true));
	assert(quiet == 0);
	poked = true;

	/* Genuinely stuck CPU after wake still triggers after SM8750_GUARD_QUIET_TICKS unanswered pokes. */
	assert(!sm8750_guard_cpu_quiet(100, &last_irqs, &quiet, poked, true));
	assert(quiet == 1);
	assert(sm8750_guard_cpu_quiet(100, &last_irqs, &quiet, poked, true));
	assert(quiet == SM8750_GUARD_QUIET_TICKS);
}

static void
test_epoch_wraparound(void)
{
	uint32_t seen = UINT32_MAX;
	assert(!sm8750_guard_cpu_s2idle_reset(false, UINT32_MAX, &seen));
	assert(sm8750_guard_cpu_s2idle_reset(false, 0, &seen));
	assert(seen == 0);
	assert(!sm8750_guard_cpu_s2idle_reset(false, 0, &seen));
}

int
main(void)
{
	test_active_sleep_always_resets();
	test_completed_sleep_between_ticks_resets_once();
	test_epoch_wraparound();
	puts("kernel-guard-s2idle: passed");
	return 0;
}
