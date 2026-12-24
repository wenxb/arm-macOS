// SPDX-License-Identifier: BSD-2-Clause-Patent
// CLI to toggle internal/external displays on OnePlus 13 macOS with OLED blanking & touch mute.
#include "erhai-display-core.h"

static void printStatus(void) {
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    printf("displays: %u (builtin=%u active=%d, external=%u active_ext=%u)\n",
           snap.count, (unsigned)snap.builtinId, snap.builtinActive ? 1 : 0,
           (unsigned)snap.externalId, snap.externalActiveCount);
    printf("kernel:   panel_blank=%d touch_mute=%d\n", snap.panelBlank, snap.touchMute);
    for (unsigned i = 0; i < snap.count; ++i) {
        const ErhaiDisplayEntry *e = &snap.entries[i];
        printf("  id=%-2u %-8s active=%d online=%d %ux%u @ %.1f Hz\n",
               (unsigned)e->id, e->builtin ? "builtin" : "external",
               e->active ? 1 : 0, e->online ? 1 : 0, e->width, e->height, e->hz);
    }
}

static void usage(void) {
    fprintf(stderr,
            "Usage: erhai-display [status | off | on | toggle | restore |\n"
            "                      internal <off|on|toggle> | external <off|on>]\n");
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "status") == 0) {
        printStatus();
        return 0;
    }

    char err[256] = {0};
    bool ok = false;

    if (strcmp(argv[1], "off") == 0) {
        ok = erhaiSetInternalDisplay(false, err, sizeof(err));
    } else if (strcmp(argv[1], "on") == 0) {
        ok = erhaiSetInternalDisplay(true, err, sizeof(err));
    } else if (strcmp(argv[1], "toggle") == 0) {
        ErhaiDisplaySnapshot snap;
        erhaiDisplaySnapshot(&snap);
        ok = erhaiSetInternalDisplay(!snap.builtinActive, err, sizeof(err));
    } else if (strcmp(argv[1], "restore") == 0) {
        ok = erhaiSetInternalDisplay(true, err, sizeof(err));
        ErhaiDisplaySnapshot snap;
        erhaiDisplaySnapshot(&snap);
        if (snap.externalId != kCGNullDirectDisplay && snap.externalActiveCount == 0) {
            (void)erhaiSetExternalDisplay(true, NULL, 0);
        }
    } else if (strcmp(argv[1], "internal") == 0 && argc >= 3) {
        if (strcmp(argv[2], "off") == 0) {
            ok = erhaiSetInternalDisplay(false, err, sizeof(err));
        } else if (strcmp(argv[2], "on") == 0) {
            ok = erhaiSetInternalDisplay(true, err, sizeof(err));
        } else if (strcmp(argv[2], "toggle") == 0) {
            ErhaiDisplaySnapshot snap;
            erhaiDisplaySnapshot(&snap);
            ok = erhaiSetInternalDisplay(!snap.builtinActive, err, sizeof(err));
        } else {
            usage();
            return 2;
        }
    } else if (strcmp(argv[1], "external") == 0 && argc >= 3) {
        if (strcmp(argv[2], "off") == 0) {
            ok = erhaiSetExternalDisplay(false, err, sizeof(err));
        } else if (strcmp(argv[2], "on") == 0) {
            ok = erhaiSetExternalDisplay(true, err, sizeof(err));
        } else {
            usage();
            return 2;
        }
    } else {
        usage();
        return 2;
    }

    if (!ok) {
        fprintf(stderr, "erhai-display: %s\n", err[0] ? err : "failed");
        return 1;
    }
    printStatus();
    return 0;
}
