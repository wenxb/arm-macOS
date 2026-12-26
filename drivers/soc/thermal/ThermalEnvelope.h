// SPDX-License-Identifier: BSD-2-Clause-Patent
// Thermal zones and cooling devices as Linux runs them (linux-sm8750 e87020348141, erhai-v1.0.2): trip lists
// (thermal_core.c thermal_zone_handle_trips), passive polling (monitor_thermal_zone), step_wise (gov_step_wise.c),
// deepest instance wins (thermal_helpers.c __thermal_cdev_update). Cooling state n is n levels below the fastest.
// CPU junction zones (tau ~30-50 ms < 100 ms poll) use a hysteresis-deadband step integrator so fast high-IPC
// loads lock onto their sustainable OPP instead of bang-bang oscillating between max clock and deep throttle.
// Skin NTC (tau ~60 s >> 1 s poll) uses a direct temperature-to-state table with hysteresis. GPU and XO keep step_wise.
#pragma once

#include <stdint.h>
#include "ErhaiThermalBoard.h"
#include "Scmi.h"

namespace sm8750thermal::envelope {

// NSProcessInfoThermalState order. Fair: a cooling device is below its fastest level. Serious: a hot trip is reached,
// or a device is at its slowest level with a passive trip still reached. Critical: a critical trip, halting.
enum class Stage : uint8_t { Nominal = 0, Fair = 1, Serious = 2, Critical = 3 };

enum Cdev : uint8_t { kCpu0, kCpu1, kGpu, kCdevs };
constexpr int kNoTarget = -1;   // THERMAL_NO_TARGET
enum class Trend : uint8_t { stable, raising, dropping };

struct TripState {
    bool reached = false;
    int threshold(const erhai::Trip &t) const { return reached ? t.milliC - t.hystMilliC : t.milliC; }
    bool crosses(const erhai::Trip &t, int milliC) const { return reached ? milliC < threshold(t) : milliC >= t.milliC; }
};

// struct thermal_instance; THERMAL_NO_LIMIT bounds are 0 and the device's maximum state.
struct Instance {
    uint8_t cdev = kCdevs;
    uint8_t lower = 0;
    int target = kNoTarget;
    bool initialized = false;
};

constexpr int clampState(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// gov_step_wise.c get_target_state.
inline int stepWiseTarget(const Instance &in, unsigned cur, unsigned maxState, Trend trend, bool throttle)
{
    const int upper = int(maxState), lower = in.lower < maxState ? int(in.lower) : upper;
    if (!in.initialized) return throttle ? clampState(int(cur) + 1, lower, upper) : kNoTarget;
    if (throttle) {
        if (trend == Trend::raising) return clampState(int(cur) + 1, lower, upper);
        if (trend == Trend::dropping) return clampState(int(cur) - 1, lower + 1 < upper ? lower + 1 : upper, upper);
    } else if (trend == Trend::dropping) {
        return kNoTarget;
    }
    return in.target;
}

// Direct temperature-to-state mapping with hysteresis. State n is entered at passive.milliC + (n-1)*stepMilliC
// and released once the sensor falls passive.hystMilliC below that threshold, so noise inside the band cannot
// dither the clock. A jump across several thresholds takes the whole step on one poll without derivative overshoot.
inline int tableTarget(Instance &in, const erhai::Trip &trip, int stepMilliC, int milliC, unsigned maxState)
{
    const int maxS = int(maxState);
    const int step = stepMilliC > 0 ? stepMilliC : 1;
    int target = (in.initialized && in.target > 0) ? in.target : 0;
    if (target > maxS) target = maxS;
    while (target < maxS && milliC >= trip.milliC + target * step) ++target;
    while (target > 0 && milliC < trip.milliC + (target - 1) * step - trip.hystMilliC) --target;
    in.target = target;
    in.initialized = true;
    return target;
}

// Hysteresis-deadband step integrator for fast-response silicon junction sensors (tau < pollMs).
// Above passive.milliC, step deeper (+1, or +2 when >= stepMilliC above trip); multi-sensor zones take
// max(target + delta, cur) so simultaneous hot cores do not multiply steps in one poll yet a newly hot
// sensor catches up to an already-throttled cluster in one poll. Inside [passive - hyst, passive), hold
// the current state steady. Below passive - hyst, release at most one state per poll so recovery never
// jumps straight to state 0 and restarts a limit cycle.
inline int integralTarget(Instance &in, unsigned cur, const erhai::Trip &trip, int stepMilliC, int milliC, unsigned maxState)
{
    const int maxS = int(maxState);
    int target = (in.initialized && in.target > 0) ? in.target : 0;
    if (target > maxS) target = maxS;
    const int release = trip.milliC - trip.hystMilliC;
    if (milliC >= trip.milliC) {
        const int delta = (stepMilliC > 0 && milliC >= trip.milliC + stepMilliC) ? 2 : 1;
        const int next = target + delta;
        target = next > int(cur) ? next : int(cur);
        if (target > maxS) target = maxS;
    } else if (milliC < release) {
        if (target > 0) --target;
    }
    in.target = target;
    in.initialized = true;
    return target;
}

struct Zone {
    static constexpr unsigned kMaxPassive = 2, kMaxInstances = 3;
    enum class Policy : uint8_t { stepWise, table, integral };
    Policy policy = Policy::stepWise;
    int stepMilliC = 0;     // table: degrees per state; integral: overshoot above trip for +2 step
    erhai::Trip passive[kMaxPassive]{};
    Instance instances[kMaxPassive][kMaxInstances]{};
    unsigned passiveCount = 0;
    erhai::Trip hot{};
    bool hasHot = false;
    uint32_t pollMs = 0;   // polling-delay-passive

    TripState passiveState[kMaxPassive]{}, hotState{};
    bool seen = false;
    int temperature = 0, lastTemperature = 0;
    uint64_t nextPollMs = 0;

    bool anyPassiveReached() const
    {
        for (unsigned i = 0; i < passiveCount; ++i)
            if (passiveState[i].reached) return true;
        return false;
    }
    bool anyTargetActive() const
    {
        for (unsigned i = 0; i < passiveCount; ++i)
            for (const Instance &in : instances[i])
                if (in.cdev < kCdevs && in.target > 0) return true;
        return false;
    }
    bool crossing(int milliC) const
    {
        for (unsigned i = 0; i < passiveCount; ++i)
            if (passiveState[i].crosses(passive[i], milliC)) return true;
        return hasHot && hotState.crosses(hot, milliC);
    }
};

struct CoolingDevice {
    unsigned maxState = 0, state = 0;
};

class Zones {
public:
    static constexpr unsigned kTsensSensors = 16;
    Zone tsens[4][kTsensSensors]{};
    Zone xo{}, skin{};
    CoolingDevice cdev[kCdevs]{};

    Zones()
    {
        for (unsigned c = 0; c < 4; ++c) {
            for (unsigned s = 0; s < erhai::tsens[c].count && s < kTsensSensors; ++s) {
                Zone &z = tsens[c][s];
                const bool passive = s >= 1 && s <= erhai::tsens[c].passiveLast;
                if (passive && c < 2) {
                    bindPassive(z, erhai::cpuPassive, c == 0 ? kCpu0 : kCpu1);
                    z.pollMs = erhai::cpuPollMs;
                    z.policy = Zone::Policy::integral;
                    z.stepMilliC = erhai::cpuStepMilliC;
                } else if (passive && c == 2) {
                    bindPassive(z, erhai::gpuPassive, kGpu);
                    z.pollMs = erhai::gpuPollMs;
                }
                // gpuss0-7 have no hot trip.
                if (!(passive && c == 2)) {
                    z.hot = erhai::tsensHot;
                    z.hasHot = true;
                }
            }
        }
        bindPassive(xo, erhai::xoPassive0, kCpu0, kCpu1, kGpu);
        xo.instances[0][2].lower = erhai::xoGpuLowerState;
        bindPassive(xo, erhai::xoPassive1, kCpu0, kCpu1);
        xo.hot = erhai::xoHot;
        xo.hasHot = true;
        xo.pollMs = erhai::xoPollMs;
        bindPassive(skin, erhai::skinPassive, kCpu0, kCpu1, kGpu);
        skin.pollMs = erhai::skinPollMs;
        skin.policy = Zone::Policy::table;
        skin.stepMilliC = erhai::skinStepMilliC;
    }

    // Evaluates the zone on a trip crossing (the threshold interrupt) or when its passive poll is due. A sensor without
    // a reading is not sampled and keeps its state, as thermal_zone_recheck does.
    bool sample(Zone &zone, int milliC, uint64_t nowMs)
    {
        const bool active = zone.anyPassiveReached() || zone.anyTargetActive();
        const bool polled = active && nowMs >= zone.nextPollMs;
        if (zone.seen && !polled && !zone.crossing(milliC)) return false;
        zone.lastTemperature = zone.seen ? zone.temperature : INT32_MIN;   // THERMAL_TEMP_INIT
        zone.temperature = milliC;
        zone.seen = true;
        for (unsigned i = 0; i < zone.passiveCount; ++i) cross(zone.passiveState[i], zone.passive[i], milliC);
        if (zone.hasHot) cross(zone.hotState, zone.hot, milliC);
        const Trend trend = milliC > zone.lastTemperature ? Trend::raising
                          : milliC < zone.lastTemperature ? Trend::dropping : Trend::stable;
        for (unsigned i = 0; i < zone.passiveCount; ++i) {
            const bool throttle = milliC >= zone.passiveState[i].threshold(zone.passive[i]);
            for (Instance &in : zone.instances[i]) {
                if (in.cdev >= kCdevs) continue;
                const CoolingDevice &d = cdev[in.cdev];
                if (zone.policy == Zone::Policy::integral) {
                    integralTarget(in, d.state, zone.passive[i], zone.stepMilliC, milliC, d.maxState);
                } else if (zone.policy == Zone::Policy::table) {
                    tableTarget(in, zone.passive[i], zone.stepMilliC, milliC, d.maxState);
                } else {
                    in.target = stepWiseTarget(in, d.state, d.maxState, trend, throttle);
                    in.initialized = true;
                }
            }
        }
        for (unsigned d = 0; d < kCdevs; ++d) update(d);
        if (zone.anyPassiveReached() || zone.anyTargetActive())
            zone.nextPollMs = polled && zone.nextPollMs + zone.pollMs > nowMs ? zone.nextPollMs + zone.pollMs
                                                                              : nowMs + zone.pollMs;
        return true;
    }

    void setMaxState(unsigned d, unsigned maxState)
    {
        if (cdev[d].maxState == maxState) return;
        cdev[d].maxState = maxState;
        update(d);
    }

    Stage stage() const
    {
        bool limited = false;
        for (unsigned d = 0; d < kCdevs; ++d) {
            if (!cdev[d].state) continue;
            limited = true;
            if (cdev[d].state >= cdev[d].maxState && passiveReached(d)) return Stage::Serious;
        }
        for (const auto &controller : tsens)
            for (const Zone &z : controller)
                if (z.hotState.reached) return Stage::Serious;
        if (xo.hotState.reached) return Stage::Serious;
        return limited ? Stage::Fair : Stage::Nominal;
    }

private:
    static void bindPassive(Zone &z, const erhai::Trip &trip, Cdev a, Cdev b = kCdevs, Cdev c = kCdevs)
    {
        const unsigned i = z.passiveCount++;
        z.passive[i] = trip;
        z.instances[i][0].cdev = a;
        z.instances[i][1].cdev = b;
        z.instances[i][2].cdev = c;
    }

    static void cross(TripState &st, const erhai::Trip &t, int milliC)
    {
        if (st.crosses(t, milliC)) st.reached = !st.reached;
    }

    template <typename F> void forEachZone(F f) const
    {
        for (const auto &controller : tsens)
            for (const Zone &z : controller) f(z);
        f(xo);
        f(skin);
    }

    void update(unsigned d)
    {
        int target = 0;
        forEachZone([&](const Zone &z) {
            for (unsigned i = 0; i < z.passiveCount; ++i)
                for (const Instance &in : z.instances[i])
                    if (in.cdev == d && in.target > target) target = in.target;
        });
        cdev[d].state = unsigned(target) > cdev[d].maxState ? cdev[d].maxState : unsigned(target);
    }

    bool passiveReached(unsigned d) const
    {
        bool reached = false;
        forEachZone([&](const Zone &z) {
            for (unsigned i = 0; i < z.passiveCount; ++i)
                for (const Instance &in : z.instances[i])
                    if (in.cdev == d && z.passiveState[i].reached) reached = true;
        });
        return reached;
    }
};

inline unsigned cpuCeilingLevel(const scmi::Domain &dom, unsigned state)
{
    if (!dom.count) return 0;
    return state >= dom.count ? 0 : dom.count - 1 - state;
}

// levels: the GPU driver's levels for the fused bin, lowest first (erhai_gpu_levels_khz). 0 clears the thermal slot.
inline uint32_t gpuCeilingKhz(const uint32_t *levels, unsigned n, unsigned state)
{
    if (!state || !n) return 0;
    return levels[state >= n ? 0 : n - 1 - state];
}

struct GpuVote {
    unsigned acceptedKhz = 0;  // Last accepted thermal slot request, before OPP rounding.

    template <typename Vote, typename ParkIfAbove>
    void update(unsigned cap, unsigned required, Vote vote, ParkIfAbove parkIfAbove)
    {
        if (cap == acceptedKhz) return;
        if (vote(cap)) acceptedKhz = cap;
        else if (required) parkIfAbove(required);
        // Leave failed votes pending on the existing poll. A pre-registration
        // park can be a no-op; a live DCVS park lasts for the boot.
    }
};

// Thermal_Level_Warning. Only Warning (100) and Trap (110) act: IOPMrootDomain sets thermalWarningState, powerd creates
// /private/var/run/thermal/.thermalpressure, ThermalTrap shows its warning and sleeps the system or traps the screen.
// Linux takes no action before the critical trip, which halts here, so neither is sent.
constexpr uint32_t iopmThermalWarningLevel(Stage s)
{
    switch (s) {
    case Stage::Nominal:
        return 0u;
    case Stage::Fair:
    case Stage::Serious:
        return 5u;
    case Stage::Critical:
        return 10u;
    }
    return 0u;
}

// kIOPMCPUPowerLimitProcessorSpeedKey, percent of the fastest level.
constexpr uint32_t cpuSpeedLimitPercent(uint32_t ceilingKhz, uint32_t maxKhz)
{
    if (!maxKhz || ceilingKhz >= maxKhz) return 100u;
    const uint32_t pct = uint32_t((uint64_t(ceilingKhz) * 100u + maxKhz / 2u) / maxKhz);
    return pct ? pct : 1u;
}

}  // namespace sm8750thermal::envelope
