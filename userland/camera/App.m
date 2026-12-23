// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#include "ErhaiCameraIsp.h"
#include <stdatomic.h>
@interface FocusPreviewView : NSImageView
@property(nonatomic, copy) void (^onTap)(uint32_t roiX, uint32_t roiY);
@property(nonatomic) int currentTransform;
@end
@implementation FocusPreviewView {
    NSPoint _reticlePoint;
    BOOL _showReticle;
    uint64_t _reticleGen;
}
- (NSRect)fittedImageRect {
    NSImage *img = self.image;
    if (!img || img.size.width <= 0 || img.size.height <= 0) return self.bounds;
    NSRect b = self.bounds;
    CGFloat sx = b.size.width / img.size.width;
    CGFloat sy = b.size.height / img.size.height;
    CGFloat scale = sx < sy ? sx : sy;
    CGFloat w = img.size.width * scale;
    CGFloat h = img.size.height * scale;
    return NSMakeRect(b.origin.x + (b.size.width - w) * 0.5,
                      b.origin.y + (b.size.height - h) * 0.5, w, h);
}
- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    NSRect r = [self fittedImageRect];
    if (r.size.width <= 1 || r.size.height <= 1 || !NSPointInRect(pt, r)) return;
    double nx = (pt.x - r.origin.x) / r.size.width;
    double ny = 1.0 - (pt.y - r.origin.y) / r.size.height; // AppKit Y=0 is bottom; display image Y=0 is top
    uint32_t roiX = 500u, roiY = 500u;
    erhaiIspInverseRoi(nx, ny, self.currentTransform, &roiX, &roiY);
    _reticlePoint = pt;
    _showReticle = YES;
    uint64_t gen = ++_reticleGen;
    [self setNeedsDisplay:YES];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (self->_reticleGen == gen) {
            self->_showReticle = NO;
            [self setNeedsDisplay:YES];
        }
    });
    if (self.onTap) self.onTap(roiX, roiY);
}
- (void)drawRect:(NSRect)dirtyRect {
    [super drawRect:dirtyRect];
    if (_showReticle) {
        NSRect box = NSMakeRect(_reticlePoint.x - 36, _reticlePoint.y - 36, 72, 72);
        [[NSColor systemYellowColor] setStroke];
        NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:box xRadius:6 yRadius:6];
        p.lineWidth = 2.0;
        [p stroke];
    }
}
@end

@interface CameraApp : NSObject <NSApplicationDelegate>
@end
@implementation CameraApp {
    NSWindow *_window; FocusPreviewView *_view; NSTextField *_status;
    NSPopUpButton *_sensor; NSButton *_mirror; NSButton *_afBtn; NSSlider *_focusSlider;
    NSBitmapImageRep *_latest;
    dispatch_queue_t _queue;
    atomic_uint _generation;
    atomic_bool _mirrorX;
    atomic_int _pendingFocusCmd;   // -1 none, 0 auto, 1 manual, 3 roi
    atomic_uint _pendingFocusDac;
    atomic_uint _pendingRoiX;
    atomic_uint _pendingRoiY;
}
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    atomic_store(&_pendingFocusCmd, -1);
    _queue = dispatch_queue_create("org.unixnu.erhai-camera.capture", DISPATCH_QUEUE_SERIAL);
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,700,660)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.minSize = NSMakeSize(560, 420);
    _window.title = @"Erhai 相机";
    _view = [[FocusPreviewView alloc] initWithFrame:NSMakeRect(0,72,700,588)];
    _view.imageScaling = NSImageScaleProportionallyUpOrDown;
    _view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    __weak CameraApp *weakSelf = self;
    _view.onTap = ^(uint32_t rx, uint32_t ry) {
        CameraApp *s = weakSelf;
        if (!s || !s->_afBtn.enabled) return;
        atomic_store(&s->_pendingRoiX, rx);
        atomic_store(&s->_pendingRoiY, ry);
        atomic_store(&s->_pendingFocusCmd, kSm8750CameraFocusCmdSetRoi);
    };
    [_window.contentView addSubview:_view];
    _sensor = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(12,38,128,28) pullsDown:NO];
    [_sensor addItemsWithTitles:@[@"后置主摄", @"前置摄像头", @"超广角镜头", @"长焦镜头"]];
    _sensor.target=self; _sensor.action=@selector(switchCamera:);
    [_window.contentView addSubview:_sensor];
    NSButton *photo = [NSButton buttonWithTitle:@"拍照" target:self action:@selector(takePhoto:)];
    photo.frame=NSMakeRect(146,38,66,28); [_window.contentView addSubview:photo];
    _mirror = [NSButton checkboxWithTitle:@"水平镜像" target:self action:@selector(toggleMirror:)];
    _mirror.frame=NSMakeRect(218,40,80,24); [_window.contentView addSubview:_mirror];
    _afBtn = [NSButton buttonWithTitle:@"自动对焦" target:self action:@selector(triggerAutoFocus:)];
    _afBtn.frame=NSMakeRect(304,38,80,28); [_window.contentView addSubview:_afBtn];
    _focusSlider = [NSSlider sliderWithValue:512 minValue:0 maxValue:kSm8750CameraFocusMax target:self action:@selector(manualFocusChanged:)];
    _focusSlider.frame=NSMakeRect(392,41,296,22);
    _focusSlider.autoresizingMask = NSViewWidthSizable;
    _focusSlider.continuous = YES;
    [_window.contentView addSubview:_focusSlider];
    _status=[NSTextField labelWithString:@"正在启动摄像头…"]; _status.frame=NSMakeRect(14,10,672,22);
    _status.autoresizingMask=NSViewWidthSizable; [_window.contentView addSubview:_status];
    NSMenu *menu=[NSMenu new]; NSMenuItem *app=[NSMenuItem new]; [menu addItem:app];
    app.submenu=[NSMenu new]; [app.submenu addItemWithTitle:@"退出 Erhai 相机" action:@selector(terminate:) keyEquivalent:@"q"];
    NSApp.mainMenu=menu;
    [_window center]; [_window makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
    [self switchCamera:nil];
}
- (void)toggleMirror:(id)sender {
    (void)sender;
    BOOL on = _mirror.state == NSControlStateValueOn;
    atomic_store(&_mirrorX, on);
}
- (void)triggerAutoFocus:(id)sender {
    (void)sender;
    atomic_store(&_pendingFocusCmd, kSm8750CameraFocusCmdAuto);
}
- (void)manualFocusChanged:(id)sender {
    (void)sender;
    uint32_t dac = (uint32_t)_focusSlider.intValue;
    atomic_store(&_pendingFocusDac, dac);
    atomic_store(&_pendingFocusCmd, kSm8750CameraFocusCmdManual);
}
static NSString *focusStatusText(const Sm8750CameraFocusStatus *st) {
    switch (st->state) {
    case kSm8750CameraFocusStateInit:
    case kSm8750CameraFocusStateSearching:
        return st->dac <= kSm8750CameraFocusMax
            ? [NSString stringWithFormat:@"对焦中… (DAC %u)", st->dac]
            : @"对焦中…";
    case kSm8750CameraFocusStateLocked:
        return [NSString stringWithFormat:@"自动对焦已合焦 (DAC %u · 点击画面可重对焦)", st->dac];
    case kSm8750CameraFocusStateManual:
        return [NSString stringWithFormat:@"手动对焦 (DAC %u)", st->dac];
    case kSm8750CameraFocusStateUnavailable:
        return @"预览中（固定焦距）";
    case kSm8750CameraFocusStateFailed:
        return @"预览中（对焦马达异常）";
    default:
        return @"预览中";
    }
}
- (void)switchCamera:(id)sender {
    (void)sender;
    unsigned generation=atomic_fetch_add(&_generation,1)+1;
    unsigned sensor=(unsigned)_sensor.indexOfSelectedItem+1;
    BOOL defaultMirror = (sensor == kSm8750CameraFront);
    BOOL hasAf = (sensor != kSm8750CameraFront);
    _mirror.state = defaultMirror ? NSControlStateValueOn : NSControlStateValueOff;
    atomic_store(&_mirrorX, defaultMirror);
    _afBtn.enabled = hasAf;
    _focusSlider.enabled = hasAf;
    atomic_store(&_pendingFocusCmd, -1);
    _latest=nil; _view.image=nil; _status.stringValue=@"正在启动摄像头…";
    dispatch_async(_queue, ^{
        @autoreleasepool {
            CameraClient *client=[CameraClient new];
            BOOL ready=[client open] && [client start:sensor];
            NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:10];
            unsigned frameCount = 0;
            while (ready && generation==atomic_load(&self->_generation)) {
                @autoreleasepool {
                    int fcmd = atomic_exchange(&self->_pendingFocusCmd, -1);
                    if (fcmd == kSm8750CameraFocusCmdAuto) {
                        [client setAutoFocus];
                    } else if (fcmd == kSm8750CameraFocusCmdManual) {
                        [client setManualFocus:atomic_load(&self->_pendingFocusDac)];
                    } else if (fcmd == kSm8750CameraFocusCmdSetRoi) {
                        [client triggerFocusAtX:atomic_load(&self->_pendingRoiX) y:atomic_load(&self->_pendingRoiY)];
                    }
                    client.mirrorX = atomic_load(&self->_mirrorX);
                    NSBitmapImageRep *frame=[client frame];
                    if (!frame) {
                        if (client.lastError==kIOReturnTimeout && [deadline timeIntervalSinceNow]>0) continue;
                        break;
                    }
                    deadline=[NSDate dateWithTimeIntervalSinceNow:10];
                    ++frameCount;
                    Sm8750CameraFocusStatus fst = {0};
                    BOOL haveFocus = (frameCount == 1 || (frameCount % 4u) == 0u) && [client focusStatus:&fst];
                    const int tr = client.lastTransform;
                    dispatch_sync(dispatch_get_main_queue(), ^{
                        if (generation!=atomic_load(&self->_generation)) return;
                        self->_latest=frame;
                        self->_view.currentTransform = tr;
                        NSImage *image=[[NSImage alloc] initWithSize:NSMakeSize(frame.pixelsWide,frame.pixelsHigh)];
                        [image addRepresentation:frame]; self->_view.image=image;
                        if (haveFocus) {
                            self->_status.stringValue = focusStatusText(&fst);
                            if (fst.state != kSm8750CameraFocusStateManual && fst.dac <= kSm8750CameraFocusMax) {
                                self->_focusSlider.intValue = (int)fst.dac;
                            }
                        }
                    });
                }
            }
            unsigned error=client.lastError; [client close];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (generation==atomic_load(&self->_generation))
                    self->_status.stringValue=(error == (unsigned)kIOReturnBusy)
                        ? @"摄像头正被其他应用占用（请先关闭 Photo Booth 等）"
                        : [NSString stringWithFormat:@"摄像头不可用（0x%x）",error];
            });
        }
    });
}
- (void)takePhoto:(id)sender {
    (void)sender;
    if (!_latest) return;
    NSString *dir=[NSHomeDirectory() stringByAppendingPathComponent:@"Pictures"];
    NSError *error=nil;
    if (![[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:&error]) {
        _status.stringValue=error.localizedDescription; return;
    }
    NSString *file=[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"Erhai-%@.png",NSUUID.UUID.UUIDString]];
    NSData *data=[_latest representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    _status.stringValue=data && [data writeToFile:file options:NSDataWritingAtomic error:&error]
        ? [NSString stringWithFormat:@"已保存：%@", file.lastPathComponent]
        : error.localizedDescription ?: @"PNG 编码失败";
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { (void)app; return YES; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    (void)app; atomic_fetch_add(&_generation,1);
    dispatch_async(_queue, ^{ dispatch_async(dispatch_get_main_queue(), ^{ [NSApp replyToApplicationShouldTerminate:YES]; }); });
    return NSTerminateLater;
}
@end
int main(void) { @autoreleasepool {
    NSApplication *app=NSApplication.sharedApplication;
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    CameraApp *delegate=[CameraApp new]; app.delegate=delegate; [app run];
} return 0; }
