// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// Shared C ABI: the live stream, open to an administrator or a client with the org.erhai.camera.client entitlement.
#pragma once
#include <stdint.h>

enum { kSm8750CameraRear = 1, kSm8750CameraFront = 2, kSm8750CameraUltrawide = 3, kSm8750CameraTele = 4 };
// Bayer order of the first two rows (the kext reports the sensors' order in each frame description).
enum { kSm8750CameraRGGB = 0, kSm8750CameraGRBG = 1, kSm8750CameraGBRG = 2, kSm8750CameraBGGR = 3 };

// ABI v2. Start owns one sensor and one ring until Stop/close. A connection
// starts at most once. Wait sleeps until it leases a ready slot or times out;
// Release must return that slot's sequence. Memory 1 exposes only the payloads.
#define kSm8750CameraLiveVersion 2u
#define kSm8750CameraSlotBytes (16u * 1024u * 1024u)
enum { kSm8750CameraSlots = 3 };
enum {
  kSm8750CameraLiveStart = 2,
  kSm8750CameraLiveStop,
  kSm8750CameraLiveInfo,
  kSm8750CameraLiveWait,
  kSm8750CameraLiveRelease,
  kSm8750CameraFocusGet,
  kSm8750CameraFocusSet,
};
enum { kSm8750CameraMemoryRing = 1 };
enum { kSm8750CameraStarting = 1, kSm8750CameraStreaming, kSm8750CameraStopped, kSm8750CameraFailed };

typedef struct {
  uint32_t version, sensor;
} Sm8750CameraLiveStartArgs;

typedef struct {
  uint32_t version, slot;
  uint64_t sequence;
} Sm8750CameraLiveReleaseArgs;

typedef struct {
  uint32_t version, sensor, slot, width, height, stride, bayer, black;
  uint32_t exposure, gain, gainUnit, bytes;
  uint64_t sequence, sofTicks, drops;
} Sm8750CameraLiveFrame;

typedef struct {
  uint32_t version, sensor, state, failedStep, guardFault, smmuFault, cleanOff, aeSamples;
  uint64_t produced, dropped, paced;
} Sm8750CameraLiveStatus;

// Autofocus / VCM actuator control on an active live stream (rear, ultrawide, tele; front is fixed focus).
enum {
  kSm8750CameraFocusMax = 1023,
  kSm8750CameraFocusUnknown = 1025,
};
enum {
  kSm8750CameraFocusCmdAuto = 0,    // enable continuous AF and trigger fresh scan
  kSm8750CameraFocusCmdManual = 1,  // hold lens at `dac` (0..1023)
  kSm8750CameraFocusCmdScan = 2,    // trigger fresh AF scan (keeps current continuous mode)
  kSm8750CameraFocusCmdSetRoi = 3,  // update AF ROI (roiX, roiY in 0..1000) and trigger fresh scan
};
enum {
  kSm8750CameraFocusStateOff = 0,
  kSm8750CameraFocusStateInit,
  kSm8750CameraFocusStateSearching,
  kSm8750CameraFocusStateLocked,
  kSm8750CameraFocusStateManual,
  kSm8750CameraFocusStateUnavailable,
  kSm8750CameraFocusStateFailed,
};

typedef struct {
  uint32_t version, command, dac, roiX, roiY, reserved;
} Sm8750CameraFocusArgs;

typedef struct {
  uint32_t version, sensor, state, dac, sharpness, continuous, roiX, roiY, scans, locks;
} Sm8750CameraFocusStatus;
