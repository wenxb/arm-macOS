// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#include "Sm8750CameraABI.h"
@interface CameraClient : NSObject
@property(nonatomic, readonly) kern_return_t lastError;
@property(atomic) BOOL mirrorX;
@property(atomic) int displayRotation; // -1 = follow built-in display rotation automatically, else 0/90/180/270
@property(atomic, readonly) int lastTransform;
- (BOOL)open;
- (BOOL)start:(unsigned)sensor;
- (NSBitmapImageRep *)frame;
- (BOOL)focusStatus:(Sm8750CameraFocusStatus *)out;
- (BOOL)setAutoFocus;
- (BOOL)setManualFocus:(uint32_t)dac;
- (BOOL)triggerFocusScan;
- (BOOL)triggerFocusAtX:(uint32_t)roiX y:(uint32_t)roiY;
- (void)close;
@end
