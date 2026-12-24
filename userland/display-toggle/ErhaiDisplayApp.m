// SPDX-License-Identifier: BSD-2-Clause-Patent
// ErhaiDisplay menu bar utility + automatic internal-display safety guard for OnePlus 13 macOS.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include "erhai-display-core.h"

static NSString *const kPrefAutoOffOnExternal = @"AutoDisableInternalOnExternal";

@interface ErhaiDisplayDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSTimer *guardTimer;
@property (nonatomic, assign) BOOL externalDisabledByUser;
@property (nonatomic, assign) BOOL autoTriggeredForExternal;
- (void)handleReconfig;
@end

static ErhaiDisplayDelegate *gDelegate = nil;

static void displayReconfigCallback(CGDirectDisplayID display, CGDisplayChangeSummaryFlags flags, void *userInfo) {
    (void)display;
    (void)userInfo;
    if (flags & kCGDisplayBeginConfigurationFlag) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [gDelegate handleReconfig];
    });
}

@implementation ErhaiDisplayDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    gDelegate = self;
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"ErhaiDisplay"];
    menu.delegate = self;
    self.statusItem.menu = menu;

    CGDisplayRegisterReconfigurationCallback(displayReconfigCallback, NULL);
    [[[NSWorkspace sharedWorkspace] notificationCenter]
        addObserver:self selector:@selector(handleWake:) name:NSWorkspaceDidWakeNotification object:nil];

    self.guardTimer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                       target:self
                                                     selector:@selector(guardTick:)
                                                     userInfo:nil
                                                      repeats:YES];
    [self enforceSafetyAndRefresh];
}

- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    CGDisplayRemoveReconfigurationCallback(displayReconfigCallback, NULL);
    [self.guardTimer invalidate];
    // Never leave the built-in display blanked or touch muted if the guard exits.
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    if (!snap.builtinActive || snap.panelBlank || snap.touchMute) {
        (void)erhaiSetInternalDisplay(true, NULL, 0);
    }
}

- (void)handleWake:(NSNotification *)note {
    (void)note;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(500 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
        [self enforceSafetyAndRefresh];
    });
}

- (void)handleReconfig {
    [self enforceSafetyAndRefresh];
}

- (void)guardTick:(NSTimer *)timer {
    (void)timer;
    [self enforceSafetyAndRefresh];
}

- (void)updateIcon:(const ErhaiDisplaySnapshot *)snap {
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn) return;
    NSString *symbol = @"display";
    if (!snap->builtinActive && snap->externalActiveCount > 0) {
        symbol = @"tv";
    } else if (snap->builtinActive && snap->externalActiveCount > 0) {
        symbol = @"display.2";
    }
    NSImage *img = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:@"Display"];
    if (img) {
        [img setTemplate:YES];
        btn.image = img;
        btn.title = @"";
    } else {
        btn.title = (!snap->builtinActive && snap->externalActiveCount > 0) ? @"EXT" : @"DISP";
    }
}

- (void)enforceSafetyAndRefresh {
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);

    // Safety invariant: whenever no physical external display is active (including when
    // Sm8750Dp HPD drops and macOS spawns a headless virtual placeholder display),
    // the built-in screen MUST unconditionally be active, unblanked, and unmuted.
    if (snap.externalActiveCount == 0) {
        self.autoTriggeredForExternal = NO;
        if (snap.dpHpd == 0) self.externalDisabledByUser = NO;
        if (!snap.builtinActive || snap.panelBlank || snap.touchMute) {
            char err[128] = {0};
            if (!erhaiSetInternalDisplay(true, err, sizeof(err))) {
                fprintf(stderr, "ErhaiDisplay: auto-restore built-in failed: %s\n", err);
            }
            erhaiDisplaySnapshot(&snap);
        }
    } else {
        self.externalDisabledByUser = NO;
        const BOOL autoOff = [[NSUserDefaults standardUserDefaults] boolForKey:kPrefAutoOffOnExternal];
        if (autoOff && snap.builtinActive && !self.autoTriggeredForExternal) {
            self.autoTriggeredForExternal = YES;
            char err[128] = {0};
            if (erhaiSetInternalDisplay(false, err, sizeof(err))) {
                erhaiDisplaySnapshot(&snap);
            }
        }
    }
    [self updateIcon:&snap];
}

- (void)menuNeedsUpdate:(NSMenu *)menu {
    [menu removeAllItems];
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    [self updateIcon:&snap];

    NSMenuItem *hdr = [[NSMenuItem alloc] initWithTitle:@"显示器管理 (ErhaiDisplay)" action:nil keyEquivalent:@""];
    hdr.enabled = NO;
    [menu addItem:hdr];

    for (unsigned i = 0; i < snap.count; ++i) {
        const ErhaiDisplayEntry *e = &snap.entries[i];
        NSString *role = e->builtin ? @"内建屏" : @"外接屏";
        NSString *title = [NSString stringWithFormat:@"  %@ #%u：%ux%u @ %.0f Hz%@",
                           role, (unsigned)e->id, e->width, e->height, e->hz,
                           e->active ? @"" : @"（已关闭）"];
        NSMenuItem *row = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
        row.enabled = NO;
        [menu addItem:row];
    }
    if (!snap.builtinActive) {
        NSMenuItem *row = [[NSMenuItem alloc] initWithTitle:@"  内建屏：已关闭（息屏 + 触控已防误触）"
                                                     action:nil keyEquivalent:@""];
        row.enabled = NO;
        [menu addItem:row];
    }
    if (self.externalDisabledByUser && snap.externalActiveCount == 0 && snap.externalId != kCGNullDirectDisplay) {
        NSMenuItem *row = [[NSMenuItem alloc] initWithTitle:@"  外接屏：已手动关闭" action:nil keyEquivalent:@""];
        row.enabled = NO;
        [menu addItem:row];
    }

    [menu addItem:[NSMenuItem separatorItem]];

    if (snap.builtinActive) {
        NSMenuItem *offInternal = [[NSMenuItem alloc] initWithTitle:@"关闭手机内屏（仅用外接屏）"
                                                             action:@selector(actionDisableInternal:)
                                                      keyEquivalent:@""];
        offInternal.target = self;
        offInternal.enabled = (snap.externalActiveCount > 0);
        [menu addItem:offInternal];
    } else {
        NSMenuItem *onInternal = [[NSMenuItem alloc] initWithTitle:@"恢复手机内屏"
                                                            action:@selector(actionEnableInternal:)
                                                     keyEquivalent:@""];
        onInternal.target = self;
        [menu addItem:onInternal];
    }

    if (snap.externalActiveCount > 0) {
        NSMenuItem *offExt = [[NSMenuItem alloc] initWithTitle:@"关闭外接显示器（仅用手机内屏）"
                                                        action:@selector(actionDisableExternal:)
                                                 keyEquivalent:@""];
        offExt.target = self;
        offExt.enabled = snap.builtinActive;
        [menu addItem:offExt];
    } else if (self.externalDisabledByUser && snap.externalId != kCGNullDirectDisplay) {
        NSMenuItem *onExt = [[NSMenuItem alloc] initWithTitle:@"恢复外接显示器"
                                                       action:@selector(actionEnableExternal:)
                                                keyEquivalent:@""];
        onExt.target = self;
        [menu addItem:onExt];
    }

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *autoItem = [[NSMenuItem alloc] initWithTitle:@"接入外接屏时自动关闭手机内屏"
                                                      action:@selector(actionToggleAuto:)
                                               keyEquivalent:@""];
    autoItem.target = self;
    autoItem.state = [[NSUserDefaults standardUserDefaults] boolForKey:kPrefAutoOffOnExternal]
                     ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:autoItem];

    NSMenuItem *restoreAll = [[NSMenuItem alloc] initWithTitle:@"恢复所有显示器"
                                                        action:@selector(actionRestoreAll:)
                                                 keyEquivalent:@""];
    restoreAll.target = self;
    [menu addItem:restoreAll];
}

- (void)actionDisableInternal:(id)sender {
    (void)sender;
    char err[256] = {0};
    if (!erhaiSetInternalDisplay(false, err, sizeof(err))) {
        fprintf(stderr, "ErhaiDisplay: disable internal failed: %s\n", err);
    }
    [self enforceSafetyAndRefresh];
}

- (void)actionEnableInternal:(id)sender {
    (void)sender;
    char err[256] = {0};
    if (!erhaiSetInternalDisplay(true, err, sizeof(err))) {
        fprintf(stderr, "ErhaiDisplay: enable internal failed: %s\n", err);
    }
    [self enforceSafetyAndRefresh];
}

- (void)actionDisableExternal:(id)sender {
    (void)sender;
    char err[256] = {0};
    if (erhaiSetExternalDisplay(false, err, sizeof(err))) {
        self.externalDisabledByUser = YES;
    } else {
        fprintf(stderr, "ErhaiDisplay: disable external failed: %s\n", err);
    }
    [self enforceSafetyAndRefresh];
}

- (void)actionEnableExternal:(id)sender {
    (void)sender;
    char err[256] = {0};
    if (erhaiSetExternalDisplay(true, err, sizeof(err))) {
        self.externalDisabledByUser = NO;
    } else {
        fprintf(stderr, "ErhaiDisplay: enable external failed: %s\n", err);
    }
    [self enforceSafetyAndRefresh];
}

- (void)actionToggleAuto:(id)sender {
    (void)sender;
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    const BOOL next = ![ud boolForKey:kPrefAutoOffOnExternal];
    [ud setBool:next forKey:kPrefAutoOffOnExternal];
    [ud synchronize];
    if (next) {
        self.autoTriggeredForExternal = NO;
        [self enforceSafetyAndRefresh];
    }
}

- (void)actionRestoreAll:(id)sender {
    (void)sender;
    self.externalDisabledByUser = NO;
    (void)erhaiSetInternalDisplay(true, NULL, 0);
    ErhaiDisplaySnapshot snap;
    erhaiDisplaySnapshot(&snap);
    if (snap.externalId != kCGNullDirectDisplay && snap.externalActiveCount == 0) {
        (void)erhaiSetExternalDisplay(true, NULL, 0);
    }
    [self enforceSafetyAndRefresh];
}

@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        ErhaiDisplayDelegate *delegate = [[ErhaiDisplayDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
