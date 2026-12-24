// SPDX-License-Identifier: BSD-2-Clause-Patent
// Serializes IOMemoryDescriptor::prepare()/complete() on shared IOSurface descriptors
// across Sm8750Gpu, Sm8750Dpu, and NativeGopDisplay. XNU IOSurface descriptors omit
// kIOMemoryThreadSafe (_prepareLock == NULL), so concurrent prepare/complete across
// drivers races on non-atomic _wireCount and panics in IOMemoryDescriptor.cpp.
#pragma once

#if defined(KERNEL) && !defined(ADRENO830_HOST_TEST)
#include <IOKit/IOLocks.h>

extern "C" IOLock *volatile sm8750_surface_prepare_lock;

inline IOLock *sm8750SurfacePrepareLock()
{
    IOLock *lock = __atomic_load_n(&sm8750_surface_prepare_lock, __ATOMIC_ACQUIRE);
    if (lock) return lock;
    IOLock *fresh = IOLockAlloc();
    if (!fresh) return nullptr;
    if (__atomic_compare_exchange_n(&sm8750_surface_prepare_lock, &lock, fresh, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return fresh;
    }
    IOLockFree(fresh);
    return lock;
}

struct Sm8750SurfacePrepareGuard {
    IOLock *lock = nullptr;
    Sm8750SurfacePrepareGuard() : lock(sm8750SurfacePrepareLock())
    {
        if (lock) IOLockLock(lock);
    }
    ~Sm8750SurfacePrepareGuard()
    {
        if (lock) IOLockUnlock(lock);
    }
    Sm8750SurfacePrepareGuard(const Sm8750SurfacePrepareGuard &) = delete;
    Sm8750SurfacePrepareGuard &operator=(const Sm8750SurfacePrepareGuard &) = delete;
};
#else
struct Sm8750SurfacePrepareGuard {};
#endif
