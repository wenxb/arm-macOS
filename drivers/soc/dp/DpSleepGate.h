// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

namespace sm8750dp {

constexpr bool sleepGateRefuses(bool sleepBoot, bool joined, bool cancelBoot, bool disabledAtRunTime)
{
  return sleepBoot && !disabledAtRunTime && !(joined && cancelBoot);
}

struct SleepGate {
  bool asleep = false;
  bool quiesced = true;

  void suspend()
  {
    __atomic_store_n(&asleep, true, __ATOMIC_SEQ_CST);
    __atomic_store_n(&quiesced, false, __ATOMIC_RELEASE);
  }
  void resume()
  {
    __atomic_store_n(&asleep, false, __ATOMIC_RELEASE);
    __atomic_store_n(&quiesced, true, __ATOMIC_RELEASE);
  }
  bool blockLive() const { return __atomic_load_n(&asleep, __ATOMIC_ACQUIRE); }
  void confirm(bool live, bool pending)
  {
    if (__atomic_load_n(&asleep, __ATOMIC_ACQUIRE))
      __atomic_store_n(&quiesced, !live && !pending, __ATOMIC_RELEASE);
  }
  bool mayFreeze() const { return !blockLive() || __atomic_load_n(&quiesced, __ATOMIC_ACQUIRE); }
};

} // namespace sm8750dp
