// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus 13 AA569 DCS brightness calibration: stock /odm/etc/p_3_a0019_backlight_data.xml
// gives the panel DBV codes at 2 nits (40), 100 nits (1314) and normal maximum (3515).
// This is portable so the host test can exercise the same math as the kext.
#pragma once

#include <stdint.h>

namespace erhaibacklight {

struct DcsCalibration {
  uint32_t maxLevel = 3515;
  uint32_t maxNits = 1000;
  uint32_t nit2Level = 40;
  uint32_t nit100Level = 1314;

  static uint32_t fixed(uint32_t nits) { return nits << 16; }

  // Fixed 16.16 nits -> DCS 0x51 code. Zero stays zero (display off); any positive
  // request stays visible at code 1 even in the sub-2-nit segment.
  uint32_t nitsToLevel(int32_t fixedNits) const
  {
    if (fixedNits <= 0) return 0;
    const uint64_t f = uint64_t(uint32_t(fixedNits));
    const uint64_t f2 = fixed(2), f100 = fixed(100), fMax = fixed(maxNits);
    uint64_t level;
    if (f >= fMax) {
      return maxLevel;
    } else if (f <= f2) {
      level = (f * nit2Level + f2 / 2) / f2;
    } else if (f <= f100) {
      level = nit2Level + ((f - f2) * (nit100Level - nit2Level) + (f100 - f2) / 2) / (f100 - f2);
    } else {
      level = nit100Level + ((f - f100) * (maxLevel - nit100Level) + (fMax - f100) / 2) / (fMax - f100);
    }
    if (level > maxLevel) level = maxLevel;
    if (!level) level = 1;
    return uint32_t(level);
  }

  // DCS 0x51 code -> fixed 16.16 nits, the exact inverse of the stock anchors.
  uint32_t levelToNits(uint32_t level) const
  {
    if (!level) return 0;
    if (level > maxLevel) level = maxLevel;
    const uint64_t l2 = nit2Level, l100 = nit100Level, lMax = maxLevel;
    uint64_t nits;
    if (level <= l2) {
      nits = (uint64_t(level) * fixed(2) + l2 / 2) / l2;
    } else if (level <= l100) {
      nits = fixed(2) + ((uint64_t(level) - l2) * fixed(98) + (l100 - l2) / 2) / (l100 - l2);
    } else {
      nits = fixed(100) + ((uint64_t(level) - l100) * uint64_t(maxNits - 100) * 65536 +
                           (lMax - l100) / 2) / (lMax - l100);
    }
    const uint64_t maxFixed = fixed(maxNits);
    return uint32_t(nits > maxFixed ? maxFixed : nits);
  }
};

}  // namespace erhaibacklight
