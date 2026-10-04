#pragma once

#include <algorithm>
#include <cstdint>

namespace gamescope::pipewire_capture
{
inline uint64_t Interval(uint32_t numerator, uint32_t denominator)
{
    if (!numerator || !denominator)
        return 0;
    return (1'000'000'000ull * denominator + numerator - 1) / numerator;
}

struct Pacer
{
    uint64_t interval = 0;
    uint64_t next = 0;

    // capture returns whether it submitted a frame. Only a submitted frame
    // uses up the slot, so a due capture that produced none is retried.
    template <typename Capture>
    bool CaptureIfDue(uint64_t now, uint64_t negotiatedInterval, uint64_t refreshPeriod, Capture &&capture, bool timerWake = true)
    {
        const uint64_t period = std::max(negotiatedInterval, refreshPeriod);
        if (interval != period)
        {
            interval = period;
            next = now;
        }
        if (!interval)
            return capture();

        // Vblanks are sampled with jitter around a phase fixed by the first
        // capture, so accept the vblank nearest the deadline rather than
        // skipping it for arriving a few microseconds early.
        const uint64_t slack = (refreshPeriod ? refreshPeriod : interval) / 2;
        // VRR can offer many non-timer wakes for the same refresh. Only
        // an actual timer tick is eligible for the nearest-vblank allowance.
        if (now + (timerWake ? slack : 0) < next || !capture())
            return false;

        // Advance by whole intervals to keep the long-run rate exact. A frame
        // submitted late, after a stall or after retries, schedules from now
        // rather than trying to produce missed frames.
        next = now <= next + slack ? next + interval : now + interval;
        return true;
    }
};
}
