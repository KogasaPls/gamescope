#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <time.h>

namespace gamescope
{
    constexpr uint32_t k_uPresentTimingRelative = 1;
    constexpr uint32_t k_uPresentTimingNearest = 2;

    constexpr uint32_t k_uPresentTimingGenerated = 4;

    struct PresentTimingAnchor
    {
        uint64_t time = 0;
        uint64_t grid = 0;

        void Latch( uint32_t flags, uint64_t predicted, uint64_t refreshGrid )
        {
            if ( !( flags & k_uPresentTimingGenerated ) )
            {
                time = predicted;
                grid = refreshGrid;
            }
        }
    };

    inline uint64_t SaturatingPresentAdd( uint64_t a, uint64_t b )
    {
        return a > UINT64_MAX - b ? UINT64_MAX : a + b;
    }

    inline uint64_t ResolvePresentTarget( uint64_t target, uint32_t flags, uint64_t previous )
    {
        if ( target && ( flags & k_uPresentTimingRelative ) )
            return previous ? SaturatingPresentAdd( previous, target ) : 0;
        return target;
    }

    inline uint64_t PresentTargetThreshold( uint64_t target, uint32_t flags, uint64_t cycle )
    {
        // Strictly under half a cycle, so a target exactly between two vblanks keeps the later one.
        uint64_t tolerance = flags & k_uPresentTimingNearest && cycle ? ( cycle - 1 ) / 2 : 0;
        return target > tolerance ? target - tolerance : 0;
    }

    inline uint64_t MonotonicFeedbackTime( clockid_t clock, uint64_t presented, uint64_t received )
    {
        // A different host epoch cannot be fed to the CLOCK_MONOTONIC vblank timer.
        return clock == CLOCK_MONOTONIC ? presented : received;
    }

    // Only the FIFO entry admitted on this fixed refresh can finish on its timer.
    // A different FIFO latch spends the window's opportunity in the meantime.
    struct DeferredFifoLatch
    {
        uint64_t pass = UINT64_MAX;
        uint64_t previousLatch = 0;

        bool CanResume( uint64_t currentPass, uint64_t lastLatch, uint32_t hostCycle ) const
        {
            return hostCycle && pass == currentPass && previousLatch == lastLatch;
        }
    };

    // Each flip re-anchors the vblank grid, so count refreshes from an anchor on the same grid.
    inline bool PresentTargetReached( uint64_t threshold, uint64_t predicted, uint64_t anchor, uint64_t anchorGrid, uint64_t grid, uint32_t milliHz = 0 )
    {
        if ( !anchor || !grid || anchorGrid != grid )
            return threshold <= predicted;
        if ( threshold <= anchor )
            return true;
        const uint64_t span = threshold - anchor;
        const uint64_t elapsed = predicted > anchor ? predicted - anchor : 0;
        const uint64_t cycles = elapsed / grid + ( elapsed % grid >= ( grid + 1 ) / 2 );
        // Apps may request an exact multiple of the advertised integer refresh duration.
        if ( !milliHz || span % grid == 0 )
            return cycles >= span / grid + ( span % grid != 0 );

        // Compare the requested nanoseconds to cycles * 10^12 / milliHz. Three 120 Hz
        // refreshes are exactly 25 ms even though the reported period rounds down.
        // Split the product so even a UINT64_MAX target needs no wider integer.
        constexpr uint64_t scale = 1'000'000'000'000;
        const uint64_t whole = scale / milliHz, remainder = scale % milliHz;
        if ( cycles > span / whole )
            return true;
        const uint64_t fraction = ( cycles / milliHz ) * remainder + ( cycles % milliHz ) * remainder / milliHz;
        return span - cycles * whole <= fraction;
    }

    inline uint64_t PredictFixedPresentTime( uint64_t now, uint64_t target, uint64_t interval )
    {
        if ( target >= now )
            return target;
        if ( !interval )
            return now;
        uint64_t remainder = ( now - target ) % interval;
        return SaturatingPresentAdd( now, remainder ? interval - remainder : 0 );
    }

    struct PresentEstimate
    {
        uint64_t time = 0;
        bool nestedTimedPaint = false;

        uint64_t GuestTime( uint64_t grid, uint64_t dispatchTarget, uint64_t latch ) const
        {
            return grid && !nestedTimedPaint ? PredictFixedPresentTime( latch, dispatchTarget, grid ) : std::max( time, latch );
        }
    };

    inline PresentEstimate LatchPresentEstimate( uint64_t scheduled, bool nestedTimedPaint,
        uint64_t now, uint64_t immediate, uint64_t grid )
    {
        // A timed paint can submit after the normal wake but before that host refresh.
        return { PredictFixedPresentTime( now, nestedTimedPaint ? immediate : scheduled, grid ), nestedTimedPaint };
    }

    // A latch outside the pass that flips for target must also beat its wakeup.
    inline uint64_t PredictFixedLatchPresentTime( uint64_t now, uint64_t target, uint64_t wakeup, uint64_t interval, bool bInPass )
    {
        uint64_t lead = !bInPass && target > wakeup ? target - wakeup : 0;
        return PredictFixedPresentTime( SaturatingPresentAdd( now, lead ), target, interval );
    }

    inline uint64_t PredictPresentTime( uint64_t now, uint64_t offset, uint64_t last, uint64_t interval )
    {
        return std::max( SaturatingPresentAdd( now, offset ), SaturatingPresentAdd( last, interval ) );
    }

    // A hold was predicted before its pass ran, so a wake already due must still fire to re-predict.
    inline std::optional<uint64_t> PresentTargetWake( uint64_t target, uint64_t offset )
    {
        if ( target > offset )
            return target - offset;
        return std::nullopt;
    }
}
