#pragma once

#include "PresentTiming.h"
#include "VBlankSchedule.h"
#include "../refresh_rate.h"

namespace gamescope
{
    // One compositor pass for the windows sharing a virtual output.
    struct OutputTiming
    {
        VBlankScheduleTime fired{};
        uint64_t index = 0;
        uint64_t previousIndex = 0;
        uint64_t cycle = 16'666'666;
        uint64_t limitedCycle = cycle;
        uint64_t predicted = 0;
        uint64_t tearing = 0; // First scan a tearing or producer-timed paint can reach.
        uint64_t grid = cycle;
        uint32_t gridRate = 0;
        bool vrr = false;
        bool canFlip = false;
        bool timer = false;
        bool IsVBlank() const { return timer || canFlip; }

        PresentEstimate LatchEstimate( uint64_t now, uint64_t scheduled, bool timedPaint ) const
        {
            return LatchPresentEstimate( scheduled, timedPaint, now, tearing, grid );
        }

        void SetRefresh( int32_t rate, int targetFPS )
        {
            cycle = mHzToRefreshCycle( rate );
            limitedCycle = cycle;
            const int hz = std::max( ConvertmHzToHz( rate ), 1 );
            if ( targetFPS > 0 )
            {
                const int target = std::min( targetFPS, hz );
                limitedCycle = vrr ? mHzToRefreshCycle( ConvertHztomHz( target ) ) : cycle * ( hz / target );
            }
        }

        void Advance( const VBlankScheduleTime &pass )
        {
            previousIndex = index;
            const uint64_t lastTarget = VBlank::LastTarget( fired, cycle );
            if ( pass.ulTargetVBlank > lastTarget )
                index += ( pass.ulTargetVBlank - lastTarget + cycle / 2 ) / cycle;
            fired = pass;
        }

        void Predict( uint64_t now, const VBlankScheduleTime &latch, bool inPass, uint64_t lastVBlank, uint64_t lead )
        {
            grid = vrr ? 0 : latch.ulRefreshCycle ? latch.ulRefreshCycle : cycle;
            gridRate = latch.uRefreshRateMilliHz;
            if ( vrr )
                predicted = tearing = PredictPresentTime( now, lead, lastVBlank, cycle );
            else
            {
                predicted = PredictFixedLatchPresentTime( now, latch.ulTargetVBlank, latch.ulScheduledWakeupPoint, grid, inPass );
                // An immediate submission can still reach a scan before the next scheduled paint.
                tearing = now + ( predicted - now ) % grid;
            }
        }

        void StepTimer( uint64_t now, uint64_t lastVBlank, uint32_t rate, bool overrideRate, int targetFPS,
            bool adaptive, bool uncapped, uint64_t lead, const VBlankScheduleTime *pass,
            const std::optional<VBlankScheduleTime> &armed )
        {
            vrr = adaptive;
            SetRefresh( rate, targetFPS );
            const auto matchesRate = [rate]( const VBlankScheduleTime &schedule )
            {
                return !schedule.uRefreshRateMilliHz || schedule.uRefreshRateMilliHz == rate;
            };
            timer = pass && matchesRate( *pass );
            canFlip = vrr && ( timer || !uncapped || now + lead >= lastVBlank + cycle );
            previousIndex = index;
            if ( timer )
                Advance( *pass );
            auto latch = !timer && armed ? *armed : fired;
            if ( !vrr && !matchesRate( latch ) )
            {
                // A mode change can arrive with a wake still queued for the old rate.
                latch = VBlank::Next( { lastVBlank, cycle, std::min( lead, cycle / 2 ), now, false, overrideRate }, fired );
                latch.uRefreshRateMilliHz = rate;
            }
            Predict( now, latch, timer || armed, lastVBlank, lead );
        }

        // Each virtual output owns its consumed pass, whichever one currently
        // supplies the shared timer. An unsampled output starts on its own phase.
        uint64_t StepNested( uint64_t now, uint64_t lastVBlank, uint32_t rate, bool overrideRate,
            int targetFPS, bool adaptive, bool uncapped, uint64_t lead, uint64_t fixedTimerLead = 0 )
        {
            vrr = adaptive;
            SetRefresh( rate, targetFPS );
            const uint64_t offset = !vrr && fixedTimerLead ? std::min( fixedTimerLead, cycle ) : std::min( lead, cycle / 2 );
            if ( !lastVBlank )
                lastVBlank = fired.ulTargetVBlank ? VBlank::LastTarget( fired, cycle ) : now;
            if ( !fired.ulTargetVBlank )
                Advance( { lastVBlank, lastVBlank - std::min( lastVBlank, offset ), cycle, rate } );
            const VBlank::ScheduleParams params{ lastVBlank, cycle, offset, now + 1, vrr, overrideRate };
            auto next = VBlank::Next( params, fired );
            next.uRefreshRateMilliHz = rate;
            // Next() finds the first future deadline. Its predecessor is the
            // latest pass we could consume, including after a missed wake.
            const uint64_t target = next.ulTargetVBlank - cycle;
            timer = target > offset && target - offset <= now &&
                    target > VBlank::LastTarget( fired, cycle ) && target > VBlank::TargetFloor( fired, params ) &&
                    ( !vrr || target > lastVBlank );
            canFlip = vrr && ( timer || !uncapped || now + lead >= lastVBlank + cycle );
            previousIndex = index;
            if ( timer )
                Advance( { target, target - offset, cycle, rate } );
            Predict( now, timer ? fired : next, true, lastVBlank, lead );
            return next.ulScheduledWakeupPoint;
        }
    };

    inline uint64_t PaintWakeOverride( const std::optional<OutputTiming> &nested,
        const VBlankScheduleTime *sharedPass, bool timedPaint, uint64_t eventWake )
    {
        // Keep the timer's scheduling and dispatch latency when this paint shares its wake.
        const bool sharedWake = sharedPass && ( !nested || ( nested->timer &&
            nested->fired.ulScheduledWakeupPoint == sharedPass->ulScheduledWakeupPoint ) );
        return timedPaint || !sharedWake ? eventWake : 0;
    }
}
