// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared CoreGraphics/SkyLight display toggle + OnePlus 13 OLED blank / touch mute helpers.
#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

typedef CGError (*ErhaiCGSConfigureDisplayEnabledFn)(CGDisplayConfigRef, CGDirectDisplayID, bool);

static const char *const kErhaiBuiltinIdFile = "/tmp/erhai-display-builtin.id";
static const char *const kErhaiExternalIdFile = "/tmp/erhai-display-external.id";

typedef struct {
    CGDirectDisplayID id;
    bool builtin;
    bool active;
    bool online;
    uint32_t width;
    uint32_t height;
    double hz;
} ErhaiDisplayEntry;

typedef struct {
    int dpHpd;
    ErhaiDisplayEntry entries[8];
    unsigned count;
    CGDirectDisplayID builtinId;
    bool builtinOnline;
    bool builtinActive;
    CGDirectDisplayID externalId;
    unsigned externalActiveCount;
    int panelBlank;
    int touchMute;
} ErhaiDisplaySnapshot;

static inline ErhaiCGSConfigureDisplayEnabledFn erhaiLoadCgsConfigure(void) {
    static ErhaiCGSConfigureDisplayEnabledFn fn = NULL;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        void *h = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY);
        if (!h) h = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);
        if (h) fn = (ErhaiCGSConfigureDisplayEnabledFn)dlsym(h, "CGSConfigureDisplayEnabled");
    }
    return fn;
}

static inline int erhaiSysctlGetInt(const char *name, int fallback) {
    int val = fallback;
    size_t len = sizeof(val);
    if (sysctlbyname(name, &val, &len, NULL, 0) != 0) return fallback;
    return val;
}

static inline bool erhaiSysctlSetInt(const char *name, int val) {
    return sysctlbyname(name, NULL, NULL, &val, sizeof(val)) == 0;
}
static inline int erhaiDpHardwareConnected(void) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Dp"));
    if (!svc) return -1;
    int result = -1;
    CFTypeRef hpd = IORegistryEntryCreateCFProperty(svc, CFSTR("HPD"), kCFAllocatorDefault, 0);
    if (hpd) {
        if (CFGetTypeID(hpd) == CFBooleanGetTypeID()) {
            result = CFBooleanGetValue((CFBooleanRef)hpd) ? 1 : 0;
        }
        CFRelease(hpd);
    }
    IOObjectRelease(svc);
    return result;
}

static inline bool erhaiIsVirtualPlaceholder(CGDirectDisplayID id, int dpHpd) {
    if (CGDisplayIsBuiltin(id)) return false;
    if (dpHpd == 0) return true;
    const uint32_t vendor = CGDisplayVendorNumber(id);
    return vendor == 0u || vendor == 0x756e6b6eu;
}

static inline CGDirectDisplayID erhaiReadSavedId(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return kCGNullDirectDisplay;
    unsigned int id = 0;
    const int n = fscanf(f, "%u", &id);
    fclose(f);
    return n == 1 ? (CGDirectDisplayID)id : kCGNullDirectDisplay;
}

static inline void erhaiWriteSavedId(const char *path, CGDirectDisplayID id) {
    if (id == kCGNullDirectDisplay) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%u\n", (unsigned int)id);
    fclose(f);
}

static inline void erhaiDisplaySnapshot(ErhaiDisplaySnapshot *out) {
    memset(out, 0, sizeof(*out));
    out->panelBlank = erhaiSysctlGetInt("machdep.erhai_panel_blank", 0);
    out->touchMute = erhaiSysctlGetInt("machdep.erhai_touch_mute", 0);
    out->dpHpd = erhaiDpHardwareConnected();
    CGDirectDisplayID list[8] = {0};
    uint32_t count = 0;
    if (CGGetOnlineDisplayList(8, list, &count) != kCGErrorSuccess) count = 0;
    if (count > 8) count = 8;

    for (uint32_t i = 0; i < count; ++i) {
        ErhaiDisplayEntry *e = &out->entries[out->count++];
        e->id = list[i];
        e->builtin = CGDisplayIsBuiltin(e->id) != 0;
        e->online = CGDisplayIsOnline(e->id) != 0;
        e->active = CGDisplayIsActive(e->id) != 0;
        e->width = (uint32_t)CGDisplayPixelsWide(e->id);
        e->height = (uint32_t)CGDisplayPixelsHigh(e->id);
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(e->id);
        if (mode) {
            e->hz = CGDisplayModeGetRefreshRate(mode);
            CGDisplayModeRelease(mode);
        }
        if (e->builtin && out->builtinId == kCGNullDirectDisplay) {
            out->builtinId = e->id;
            out->builtinOnline = e->online;
            out->builtinActive = e->active;
            erhaiWriteSavedId(kErhaiBuiltinIdFile, e->id);
        } else if (!e->builtin) {
            if (erhaiIsVirtualPlaceholder(e->id, out->dpHpd)) {
                // WindowServer spawns a headless virtual placeholder display when the last
                // physical external monitor unplugs while built-in is disabled; ignore it.
                continue;
            }
            if (out->externalId == kCGNullDirectDisplay) out->externalId = e->id;
            if (e->active) {
                ++out->externalActiveCount;
                out->externalId = e->id;
                erhaiWriteSavedId(kErhaiExternalIdFile, e->id);
            }
        }
    }

    if (out->builtinId == kCGNullDirectDisplay) {
        CGDirectDisplayID saved = erhaiReadSavedId(kErhaiBuiltinIdFile);
        if (saved != kCGNullDirectDisplay) {
            out->builtinId = saved;
        } else if (CGDisplayIsBuiltin(1)) {
            out->builtinId = 1;
        }
    }
    if (out->externalId == kCGNullDirectDisplay) {
        out->externalId = erhaiReadSavedId(kErhaiExternalIdFile);
    }
}

static inline bool erhaiApplyDisplayEnabled(CGDirectDisplayID displayId, bool enabled, char *err, size_t errCap) {
    ErhaiCGSConfigureDisplayEnabledFn fn = erhaiLoadCgsConfigure();
    if (!fn) {
        if (err && errCap) snprintf(err, errCap, "CGSConfigureDisplayEnabled unavailable");
        return false;
    }
    CGDisplayConfigRef cfg = NULL;
    CGError rc = CGBeginDisplayConfiguration(&cfg);
    if (rc != kCGErrorSuccess || !cfg) {
        if (err && errCap) snprintf(err, errCap, "CGBeginDisplayConfiguration failed (%d)", (int)rc);
        return false;
    }
    rc = fn(cfg, displayId, enabled);
    if (rc != kCGErrorSuccess) {
        CGCancelDisplayConfiguration(cfg);
        if (err && errCap) snprintf(err, errCap, "CGSConfigureDisplayEnabled(%u, %d) failed (%d)",
                                    (unsigned)displayId, enabled ? 1 : 0, (int)rc);
        return false;
    }
    rc = CGCompleteDisplayConfiguration(cfg, kCGConfigurePermanently);
    if (rc != kCGErrorSuccess) {
        if (err && errCap) snprintf(err, errCap, "CGCompleteDisplayConfiguration failed (%d)", (int)rc);
        return false;
    }
    return true;
}

static inline bool erhaiSetInternalDisplay(bool enabled, char *err, size_t errCap) {
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    const CGDirectDisplayID target = snap.builtinId ? snap.builtinId : 1;

    if (!enabled) {
        if (snap.externalActiveCount == 0) {
            if (err && errCap) snprintf(err, errCap, "no active external display; refusing to turn off built-in screen");
            return false;
        }
        erhaiWriteSavedId(kErhaiBuiltinIdFile, target);
        if (!erhaiApplyDisplayEnabled(target, false, err, errCap)) return false;
        (void)erhaiSysctlSetInt("machdep.erhai_touch_mute", 1);
        (void)erhaiSysctlSetInt("machdep.erhai_panel_blank", 1);
        return true;
    }

    (void)erhaiSysctlSetInt("machdep.erhai_panel_blank", 0);
    (void)erhaiSysctlSetInt("machdep.erhai_touch_mute", 0);
    if (snap.builtinActive) return true;
    return erhaiApplyDisplayEnabled(target, true, err, errCap);
}

static inline bool erhaiSetExternalDisplay(bool enabled, char *err, size_t errCap) {
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    const CGDirectDisplayID target = snap.externalId;
    if (target == kCGNullDirectDisplay) {
        if (err && errCap) snprintf(err, errCap, "no external display known");
        return false;
    }
    if (!enabled) {
        if (!snap.builtinActive) {
            if (err && errCap) snprintf(err, errCap, "built-in display is off; refusing to turn off last active display");
            return false;
        }
        erhaiWriteSavedId(kErhaiExternalIdFile, target);
        return erhaiApplyDisplayEnabled(target, false, err, errCap);
    }
    return erhaiApplyDisplayEnabled(target, true, err, errCap);
}
