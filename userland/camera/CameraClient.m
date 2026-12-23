// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#import <CoreGraphics/CoreGraphics.h>
#include "CameraFrame.h"
#include <stdlib.h>
_Static_assert(sizeof(Sm8750CameraLiveFrame)==72, "Camera response ABI");
_Static_assert(sizeof(Sm8750CameraLiveStartArgs)==8 && sizeof(Sm8750CameraLiveReleaseArgs)==16, "Camera request ABI");
_Static_assert(sizeof(Sm8750CameraFocusArgs)==24 && sizeof(Sm8750CameraFocusStatus)==40, "Camera focus ABI");

static CGColorSpaceRef erhaiCameraSrgbSpace(void) {
    static CGColorSpaceRef space;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); });
    return space;
}

static int erhaiBuiltinDisplayRotation(void) {
    CGDirectDisplayID displays[8] = {0};
    uint32_t count = 0;
    if (CGGetOnlineDisplayList(8, displays, &count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < count; ++i) {
            if (CGDisplayIsBuiltin(displays[i])) {
                return (int)lround(CGDisplayRotation(displays[i]));
            }
        }
    }
    CGDirectDisplayID mainId = CGMainDisplayID();
    if (mainId) return (int)lround(CGDisplayRotation(mainId));
    return 270;
}

@implementation CameraClient {
    io_connect_t _connection;
    mach_vm_address_t _ring;
    mach_vm_size_t _length;
    BOOL _started;
    unsigned _sensor;
    kern_return_t _lastError;
    uint16_t *_linBuf;
    size_t _linCap;
    uint8_t *_bgraBuf;
    size_t _bgraCap;
    ErhaiIspAwbState _awb;
    int _lastTransform;
}
@synthesize lastError = _lastError;
@synthesize mirrorX = _mirrorX;
@synthesize displayRotation = _displayRotation;
@synthesize lastTransform = _lastTransform;
- (instancetype)init {
    self = [super init];
    if (self) _displayRotation = -1;
    return self;
}
- (BOOL)open {
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Camera"));
    if (!service) { _lastError = kIOReturnNotFound; return NO; }
    _lastError = IOServiceOpen(service, mach_task_self(), 0, &_connection);
    IOObjectRelease(service);
    return !_lastError;
}
- (BOOL)start:(unsigned)sensor {
    _awb = (ErhaiIspAwbState){0};
    _sensor = sensor;
    Sm8750CameraLiveStartArgs args = {kSm8750CameraLiveVersion, sensor};
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraLiveStart, &args, sizeof args, NULL, NULL);
    if (_lastError) return NO;
    _started = YES;
    _lastError = IOConnectMapMemory64(_connection, kSm8750CameraMemoryRing, mach_task_self(), &_ring, &_length,
                                    kIOMapAnywhere | kIOMapReadOnly);
    return !_lastError;
}
- (NSBitmapImageRep *)frame {
    Sm8750CameraLiveFrame f = {0}; size_t size = sizeof f;
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraLiveWait, NULL, 0, &f, &size);
    if (_lastError) return nil;
    NSBitmapImageRep *image = nil;
    const uint64_t offset = (uint64_t)f.slot * kSm8750CameraSlotBytes;
    uint32_t w = 0, h = 0;
    const int dispRot = self.displayRotation >= 0 ? self.displayRotation : erhaiBuiltinDisplayRotation();
    const int transform = erhaiIspTransformForDisplay(_sensor == kSm8750CameraFront ? 1 : 0,
                                                      dispRot, self.mirrorX ? 1 : 0);
    _lastTransform = transform;
    if (size == sizeof f && offset <= _length &&
        erhaiCameraFrameValid(&f, (size_t)(_length - offset)) &&
        erhaiCameraDefaultSizeForTransform(&f, transform, &w, &h) == 0) {
        const size_t needLin = (size_t)f.width * f.height;
        const size_t needBgra = (size_t)w * h * 4u;
        if (needLin > _linCap) {
            uint16_t *next = (uint16_t *)realloc(_linBuf, needLin * sizeof(uint16_t));
            if (next) { _linBuf = next; _linCap = needLin; }
        }
        if (needBgra > _bgraCap) {
            uint8_t *next = (uint8_t *)realloc(_bgraBuf, needBgra);
            if (next) { _bgraBuf = next; _bgraCap = needBgra; }
        }
        if (_linBuf && _linCap >= needLin && _bgraBuf && _bgraCap >= needBgra &&
            erhaiCameraRenderBgraEx(&f, (const uint8_t *)(uintptr_t)(_ring + offset), (size_t)(_length - offset),
                                    _linBuf, _linCap, &_awb, _bgraBuf, (size_t)w * 4u, w, h,
                                    transform) == 0) {
            CFDataRef data = CFDataCreate(kCFAllocatorDefault, _bgraBuf, (CFIndex)needBgra);
            CGDataProviderRef provider = data ? CGDataProviderCreateWithCFData(data) : NULL;
            CGColorSpaceRef srgb = erhaiCameraSrgbSpace();
            const CGBitmapInfo info = (CGBitmapInfo)kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaNoneSkipFirst;
            CGImageRef cg = (provider && srgb)
                ? CGImageCreate(w, h, 8, 32, (size_t)w * 4u, srgb, info, provider, NULL, false, kCGRenderingIntentDefault)
                : NULL;
            if (cg) image = [[NSBitmapImageRep alloc] initWithCGImage:cg];
            if (cg) CGImageRelease(cg);
            if (provider) CGDataProviderRelease(provider);
            if (data) CFRelease(data);
        }
        if (!image) _lastError = kIOReturnNoMemory;
    } else _lastError = kIOReturnBadArgument;
    Sm8750CameraLiveReleaseArgs release = {kSm8750CameraLiveVersion, f.slot, f.sequence};
    kern_return_t rc = IOConnectCallStructMethod(_connection, kSm8750CameraLiveRelease, &release, sizeof release, NULL, NULL);
    if (rc) { _lastError = rc; return nil; }
    return image;
}
- (BOOL)focusStatus:(Sm8750CameraFocusStatus *)out {
    if (!_connection || !out) { _lastError = kIOReturnBadArgument; return NO; }
    size_t size = sizeof(*out);
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraFocusGet, NULL, 0, out, &size);
    return !_lastError && size == sizeof(*out);
}
- (BOOL)sendFocus:(Sm8750CameraFocusArgs)args {
    if (!_connection) { _lastError = kIOReturnNotOpen; return NO; }
    Sm8750CameraFocusStatus st = {0}; size_t outSize = sizeof st;
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraFocusSet, &args, sizeof args, &st, &outSize);
    return !_lastError;
}
- (BOOL)setAutoFocus {
    Sm8750CameraFocusArgs args = {kSm8750CameraLiveVersion, kSm8750CameraFocusCmdAuto, 0, 500, 500, 0};
    return [self sendFocus:args];
}
- (BOOL)setManualFocus:(uint32_t)dac {
    if (dac > kSm8750CameraFocusMax) dac = kSm8750CameraFocusMax;
    Sm8750CameraFocusArgs args = {kSm8750CameraLiveVersion, kSm8750CameraFocusCmdManual, dac, 500, 500, 0};
    return [self sendFocus:args];
}
- (BOOL)triggerFocusScan {
    Sm8750CameraFocusArgs args = {kSm8750CameraLiveVersion, kSm8750CameraFocusCmdScan, 0, 500, 500, 0};
    return [self sendFocus:args];
}
- (BOOL)triggerFocusAtX:(uint32_t)roiX y:(uint32_t)roiY {
    if (roiX > 1000u) roiX = 1000u;
    if (roiY > 1000u) roiY = 1000u;
    Sm8750CameraFocusArgs args = {kSm8750CameraLiveVersion, kSm8750CameraFocusCmdSetRoi, 0, roiX, roiY, 0};
    return [self sendFocus:args];
}
- (void)close {
    if (_started) {
        Sm8750CameraLiveStatus status = {0}; size_t size = sizeof status;
        IOConnectCallStructMethod(_connection, kSm8750CameraLiveStop, NULL, 0, &status, &size);
        _started = NO;
    }
    if (_ring) { IOConnectUnmapMemory64(_connection, kSm8750CameraMemoryRing, mach_task_self(), _ring); _ring = 0; }
    if (_connection) { IOServiceClose(_connection); _connection = 0; }
    free(_linBuf); _linBuf = NULL; _linCap = 0;
    free(_bgraBuf); _bgraBuf = NULL; _bgraCap = 0;
    _awb = (ErhaiIspAwbState){0};
}
- (void)dealloc { [self close]; }
@end
