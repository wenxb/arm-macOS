// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, const char **argv) { @autoreleasepool {
    unsigned sensor = 0, frames = 1;
    BOOL probe = NO, afWait = NO, focusStatusOnly = NO;
    int manualFocus = -1;
    NSString *path = nil;
    for (int i=1; i<argc; ++i) {
        if (!strcmp(argv[i], "--probe")) probe = YES;
        else if (!strcmp(argv[i], "--focus-status")) focusStatusOnly = YES;
        else if (!strcmp(argv[i], "--af-wait")) afWait = YES;
        else if ((!strcmp(argv[i], "--rear") || !strcmp(argv[i], "--front") ||
                  !strcmp(argv[i], "--ultrawide") || !strcmp(argv[i], "--tele")) && i+1<argc) {
            const char *arg = argv[i];
            sensor = !strcmp(arg, "--rear") ? kSm8750CameraRear :
                     !strcmp(arg, "--front") ? kSm8750CameraFront :
                     !strcmp(arg, "--ultrawide") ? kSm8750CameraUltrawide : kSm8750CameraTele;
            path = @(argv[++i]);
        } else if (!strcmp(argv[i], "--frames") && i+1<argc) {
            char *end = NULL; errno = 0; unsigned long n = strtoul(argv[++i], &end, 10);
            if (errno || !end || *end || !n || n>UINT32_MAX) return 2;
            frames = (unsigned)n;
        } else if (!strcmp(argv[i], "--focus") && i+1<argc) {
            char *end = NULL; errno = 0; unsigned long d = strtoul(argv[++i], &end, 10);
            if (errno || !end || *end || d > kSm8750CameraFocusMax) return 2;
            manualFocus = (int)d;
        } else {
            fprintf(stderr, "Usage: erhai-camera --probe | --focus-status | --rear|--front|--ultrawide|--tele PNG [--frames N] [--af-wait | --focus 0..1023]\n");
            return 2;
        }
    }
    if (!probe && !sensor && !focusStatusOnly) return 2;
    CameraClient *client = [CameraClient new];
    if (![client open]) { fprintf(stderr,"Camera open: 0x%x\n",client.lastError); return 1; }
    if (focusStatusOnly) {
        Sm8750CameraFocusStatus fst = {0};
        if (![client focusStatus:&fst]) { fprintf(stderr, "Focus status: 0x%x\n", client.lastError); [client close]; return 1; }
        printf("focus sensor=%u state=%u dac=%u sharp=%u cont=%u roi=%u,%u scans=%u locks=%u\n",
               fst.sensor, fst.state, fst.dac, fst.sharpness, fst.continuous, fst.roiX, fst.roiY, fst.scans, fst.locks);
        [client close]; return 0;
    }
    for (unsigned s = probe ? 1 : sensor; s <= (probe ? kSm8750CameraTele : sensor); ++s) {
        [client close];
        if (![client open] || ![client start:s]) { fprintf(stderr,"Camera start: 0x%x\n",client.lastError); return 1; }
        if (manualFocus >= 0) {
            if (![client setManualFocus:(uint32_t)manualFocus]) {
                fprintf(stderr, "Focus set: 0x%x\n", client.lastError);
            }
            if (frames < 8) frames = 8;
        }
        NSBitmapImageRep *image = nil;
        Sm8750CameraFocusStatus fst = {0};
        unsigned maxFrames = probe ? 1 : (afWait ? (frames > 140 ? frames : 140) : frames);
        for (unsigned n=0; n<maxFrames; ++n) {
            NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:10];
            do { image = [client frame]; }
            while (!image && client.lastError == kIOReturnTimeout && [deadline timeIntervalSinceNow] > 0);
            if (!image) { fprintf(stderr,"Camera frame: 0x%x\n",client.lastError); return 1; }
            if ([client focusStatus:&fst] && afWait && n + 1 >= frames) {
                if (fst.state == kSm8750CameraFocusStateLocked ||
                    fst.state == kSm8750CameraFocusStateUnavailable ||
                    fst.state == kSm8750CameraFocusStateFailed) {
                    break;
                }
            }
        }
        if ([client focusStatus:&fst] && !probe) {
            printf("af sensor=%u state=%u dac=%u sharp=%u roi=%u,%u scans=%u locks=%u\n",
                   fst.sensor, fst.state, fst.dac, fst.sharpness, fst.roiX, fst.roiY, fst.scans, fst.locks);
        }
        if (probe) printf("sensor=%u frame=%ldx%ld\n",s,(long)image.pixelsWide,(long)image.pixelsHigh);
        else {
            NSError *error = nil;
            NSData *data = [image representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            if (!data || ![data writeToFile:path options:NSDataWritingAtomic error:&error]) {
                fprintf(stderr,"PNG save: %s\n",error.localizedDescription.UTF8String ?: "encoding failed"); return 1;
            }
        }
    }
    [client close]; return 0;
} }
