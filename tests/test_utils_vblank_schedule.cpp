#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <limits>
#include "Utils/VBlankSchedule.h"
#include "Utils/OutputTiming.h"

using namespace gamescope;

namespace
{

uint64_t NextWake( uint64_t last, uint64_t interval, uint64_t offset, uint64_t now,
                   const VBlankScheduleTime &consumed, bool vrr = false )
{
	return VBlank::Next({
		.ulLastVBlank = last,
		.ulInterval = interval,
		.ulOffset = offset,
		.ulNow = now,
		.bVRR = vrr,
	}, consumed).ulScheduledWakeupPoint;
}

constexpr VBlankScheduleTime consumed{ 1'004'166'667, 1'000'000'000 };

}

TEST_CASE( "An explicit VRR cap below the mode keeps its scheduling margin", "[vblank_schedule]" )
{
	OutputTiming clock;
	clock.vrr = true;
	clock.SetRefresh( 144'000, 143 );
	constexpr uint64_t start = 1'000'000'000, tolerance = 200'000;
	CHECK( clock.limitedCycle == mHzToRefreshCycle( 143'000 ) );
	CHECK_FALSE( clock.VRRLimiterWake( start, start + clock.cycle, tolerance ) );
	const uint64_t fourth = start + 4 * clock.limitedCycle;
	CHECK( clock.VRRLimiterWake( fourth, start + 5 * clock.cycle, tolerance ) == fourth + clock.limitedCycle );
	CHECK_FALSE( clock.VRRLimiterWake( fourth, fourth + clock.limitedCycle - tolerance, tolerance ) );
	clock.SetRefresh( 144'200, 144 );
	CHECK( clock.limitedCycle == mHzToRefreshCycle( 144'000 ) );
	CHECK( clock.VRRLimiterWake( start, start + 1, tolerance ) == start + clock.limitedCycle );
	for ( int cap : { 0, 144, 145, std::numeric_limits<int>::max() } )
	{
		clock.SetRefresh( 143'980, cap );
		CHECK( clock.limitedCycle == clock.cycle );
		CHECK_FALSE( clock.VRRLimiterWake( start, start + 1, tolerance ) );
	}

	clock.vrr = false;
	clock.SetRefresh( 143'980, 72 );
	CHECK( clock.limitedCycle == clock.cycle * 2 );
	clock.SetRefresh( 144'000, 60 );
	CHECK( clock.limitedCycle == clock.cycle * 2 );
	clock.SetRefresh( 120'000, 60 );
	CHECK( clock.limitedCycle == clock.cycle * 2 );
}

TEST_CASE( "A virtual VRR clock shares its owner's wake but keeps its own phase", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 4'050'000, now = host + 50'000;
	for ( int rate : { 60'000, 144'000, 240'000, 360'000 } )
	{
		CAPTURE( rate );
		const auto cycle = mHzToRefreshCycle( rate );
		const auto shared = NextWake( host, cycle, lead, now, {}, true );
		OutputTiming owner, other;
		CHECK( owner.StepNested( now, host, rate, false, 0, true, true, lead, lead ) == shared );
		CHECK_FALSE( owner.timer );
		CHECK( owner.StepNested( shared, host, rate, false, 0, true, true, lead, lead ) == shared + cycle );
		CHECK( owner.timer );
		CHECK( owner.canFlip );
		CHECK( owner.fired.ulScheduledWakeupPoint == shared );
		owner.StepNested( shared + 1, host, rate, false, 0, true, true, lead, lead );
		CHECK_FALSE( owner.timer );

		const uint64_t ownHost = host - 10'000;
		const uint64_t independent = NextWake( ownHost, cycle, std::min<uint64_t>( lead, cycle / 2 ), now, {}, true );
		CHECK( other.StepNested( now, ownHost, rate, false, 0, true, true, lead ) == independent );
		CHECK( other.StepNested( now, ownHost, rate, false, 0, true, true, lead, lead ) == shared - 10'000 );
	}
}

TEST_CASE( "A second connector keeps its own phase, limiter and VRR feedback", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000;
	constexpr uint64_t slow = mHzToRefreshCycle( 60'000 ), fast = mHzToRefreshCycle( 240'000 );
	OutputTiming fixed, adaptive;
	const auto fixedWake = fixed.StepNested( host, host, 60'000, false, 30, false, true, lead );
	const auto vrrWake = adaptive.StepNested( host, host, 240'000, false, 120, true, true, lead );
	CHECK( fixedWake == host + slow - lead );
	CHECK( vrrWake == host + fast - lead );
	CHECK_FALSE( fixed.IsVBlank() );
	CHECK_FALSE( adaptive.canFlip );
	CHECK( fixed.grid == slow );
	CHECK( fixed.limitedCycle == 2 * slow );
	CHECK( adaptive.grid == 0 );
	CHECK( adaptive.limitedCycle == mHzToRefreshCycle( 120'000 ) );

	adaptive.StepNested( vrrWake, host, 240'000, false, 120, true, true, lead );
	CHECK( adaptive.canFlip );
	CHECK( adaptive.predicted == host + fast );
	fixed.StepNested( vrrWake, host, 60'000, false, 30, false, true, lead );
	CHECK_FALSE( fixed.IsVBlank() );
	fixed.StepNested( fixedWake, host, 60'000, false, 30, false, true, lead );
	CHECK( fixed.timer );
	CHECK( fixed.predicted == host + slow );
	const auto index = fixed.index;
	CHECK( fixed.StepNested( fixedWake + 1, host, 60'000, false, 30, false, true, lead ) == fixedWake + slow );
	CHECK_FALSE( fixed.timer );
	CHECK( fixed.index == index );

	fixed.StepNested( fixedWake + 3 * slow, host, 60'000, false, 30, false, true, lead );
	CHECK( fixed.index == index + 3 );
	CHECK( fixed.fired.ulTargetVBlank == host + 4 * slow );
}

TEST_CASE( "A nested rate override retains its phase across host feedback", "[vblank_schedule]" )
{
	constexpr uint64_t host = 2'000'000'000, lead = 1'000'000;
	constexpr uint64_t cycle = mHzToRefreshCycle( 120'000 );
	OutputTiming timing;
	const auto wake = timing.StepNested( host, host, 120'000, true, 0, false, true, lead );
	CHECK( timing.StepNested( wake, host, 120'000, true, 0, false, true, lead ) == wake + cycle );
	CHECK( timing.fired.ulTargetVBlank == host + cycle );
	CHECK( timing.StepNested( host + cycle + 800'000, host + cycle + 800'000, 120'000, true, 0, false, true, lead ) == wake + cycle );
	CHECK_FALSE( timing.IsVBlank() );
}

TEST_CASE( "The first adaptive latch uses the new period before its first timer wake", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000;
	constexpr uint64_t slow = mHzToRefreshCycle( 60'000 ), fast = mHzToRefreshCycle( 240'000 );
	const VBlankScheduleTime previous{ host, host - lead, slow, 60'000 };
	OutputTiming clock;
	clock.StepTimer( host - lead, host - slow, 60'000, false, 0, false, true, lead, &previous, {} );
	clock.StepTimer( host + 100'000, host, 240'000, false, 120, true, true, lead, nullptr, {} );
	CHECK_FALSE( clock.IsVBlank() );
	CHECK( clock.grid == 0 );
	CHECK( clock.cycle == fast );
	CHECK( clock.limitedCycle == mHzToRefreshCycle( 120'000 ) );
	CHECK( clock.predicted == host + fast );
	PresentTimingAnchor anchor;
	anchor.Latch( 0, clock.predicted, clock.grid );
	CHECK( ResolvePresentTarget( fast, k_uPresentTimingRelative, anchor.time ) == host + 2 * fast );
}

TEST_CASE( "A pending timer for the old fixed rate cannot move the guest onto its grid", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000;
	constexpr uint64_t slow = mHzToRefreshCycle( 60'000 ), fast = mHzToRefreshCycle( 240'000 );
	const VBlankScheduleTime oldPass{ host, host - lead, slow, 60'000 };
	const VBlankScheduleTime oldArmed{ host + slow, host + slow - lead, slow, 60'000 };
	for ( bool overrideRate : { false, true } )
	{
		OutputTiming clock;
		clock.StepTimer( host - lead, host - slow, 60'000, overrideRate, 0, false, true, lead, &oldPass, {} );
		clock.StepTimer( host + 100'000, host, 240'000, overrideRate, 0, false, true, lead, &oldPass, oldArmed );
		CHECK_FALSE( clock.timer );
		CHECK( clock.grid == fast );
		CHECK( clock.gridRate == 240'000 );
		CHECK( clock.predicted == host + fast );
		CHECK( clock.tearing == host + fast );
	}
}

TEST_CASE( "Changing which output supplies the timer lead preserves both FIFO passes", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000, timerLead = 3'000'000;
	constexpr uint64_t cycle = mHzToRefreshCycle( 60'000 );
	OutputTiming a, b;
	for ( bool overrideRate : { false, true } )
	{
		a = {};
		b = {};
		const uint64_t target = host + cycle;
		a.StepNested( target - timerLead, host, 60'000, overrideRate, 30, false, true, lead, timerLead );
		REQUIRE( a.timer );
		const auto passA = a.index;
		// B becomes current before A has received feedback for its submission.
		b.StepNested( target - lead, host, 60'000, overrideRate, 30, false, true, lead, timerLead );
		REQUIRE( b.timer );
		const auto passB = b.index;
		CHECK( a.StepNested( target - lead, host, 60'000, overrideRate, 30, false, true, lead ) == target + cycle - lead );
		CHECK_FALSE( a.timer );
		CHECK( a.index == passA );
		// B closes. A regains the shared timer's draw lead on the same refresh.
		CHECK( a.StepNested( target - lead + 1, host, 60'000, overrideRate, 30, false, true, lead, timerLead ) == target + cycle - timerLead );
		CHECK_FALSE( a.timer );
		CHECK( a.index == passA );
		CHECK( b.StepNested( target, host, 60'000, overrideRate, 30, false, true, lead ) == target + cycle - lead );
		CHECK_FALSE( b.timer );
		CHECK( b.index == passB );
		a.StepNested( target + cycle - timerLead, host, 60'000, overrideRate, 30, false, true, lead, timerLead );
		CHECK( a.fired.ulTargetVBlank == target + cycle );
		CHECK( a.index == passA + 1 );
	}
}

TEST_CASE( "An unsampled virtual output keeps its phase until host feedback arrives", "[vblank_schedule]" )
{
	constexpr uint64_t start = 2'000'123'456, lead = 1'000'000;
	constexpr uint64_t cycle = mHzToRefreshCycle( 60'000 );
	OutputTiming clock;
	const auto wake = clock.StepNested( start, 0, 60'000, false, 0, false, true, lead );
	CHECK( wake == start + cycle - lead );
	CHECK_FALSE( clock.IsVBlank() );
	clock.StepNested( wake, 0, 60'000, false, 0, false, true, lead );
	REQUIRE( clock.IsVBlank() );
	CHECK( clock.fired.ulTargetVBlank == start + cycle );
	clock.StepNested( wake + 10'000, start + 20'000, 60'000, false, 0, false, true, lead );
	CHECK_FALSE( clock.IsVBlank() );
}

TEST_CASE( "An independently phased paint measures only the work after its wake", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 2'000'000, cycle = mHzToRefreshCycle( 60'000 );
	const uint64_t localPhase = host + 8'000'000;
	const auto shared = VBlank::Next( { host, cycle, lead, localPhase, false, true }, { host, host - lead, cycle, 60'000 } );
	std::optional<OutputTiming> local{ std::in_place };
	const auto wake = local->StepNested( localPhase, 0, 60'000, true, 0, false, true, lead );
	const auto eventWake = wake + 100'000; // The event loop dispatched late.
	local->StepNested( eventWake, 0, 60'000, true, 0, false, true, lead );
	REQUIRE( local->timer );
	REQUIRE( wake == shared.ulScheduledWakeupPoint + 8'000'000 );
	CHECK( PaintWakeOverride( local, nullptr, false, eventWake ) == eventWake );
	CHECK( PaintWakeOverride( local, &shared, false, eventWake ) == eventWake );
	// On the shared timer's own pass, its scheduled wake includes dispatch latency.
	CHECK( PaintWakeOverride( local, &local->fired, false, eventWake ) == 0 );
	CHECK( PaintWakeOverride( std::nullopt, &shared, false, eventWake ) == 0 );
	CHECK( PaintWakeOverride( local, &local->fired, true, eventWake ) == eventWake );
	CHECK( PaintWakeOverride( std::nullopt, nullptr, true, eventWake ) == eventWake );
	local->StepNested( eventWake + 1, 0, 60'000, true, 0, false, true, lead );
	REQUIRE_FALSE( local->timer );
	CHECK( PaintWakeOverride( local, &local->fired, false, eventWake + 1 ) == eventWake + 1 );
}

TEST_CASE( "A rearmed shared timer supplies the current phase between fixed passes", "[vblank_schedule]" )
{
	constexpr uint64_t first = 1'000'000'000, lead = 1'000'000, cycle = mHzToRefreshCycle( 60'000 );
	constexpr uint64_t host = first + 2'000'000, now = host + 100'000;
	const VBlankScheduleTime old{ first, first - lead, cycle, 60'000 };
	const VBlankScheduleTime armed{ host + cycle, host + cycle - lead, cycle, 60'000 };
	OutputTiming clock;
	clock.StepTimer( first - lead, first - cycle, 60'000, false, 0, false, true, lead, &old, {} );
	clock.StepTimer( now, host, 60'000, false, 0, false, true, lead, nullptr, armed );
	REQUIRE_FALSE( clock.IsVBlank() );
	CHECK( clock.predicted == armed.ulTargetVBlank );
	CHECK( clock.tearing == armed.ulTargetVBlank );
	CHECK( clock.LatchEstimate( now, clock.predicted, true ).time == armed.ulTargetVBlank );
}

TEST_CASE( "A single-output VRR frame ready between timer wakes measures from its event", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000, cycle = mHzToRefreshCycle( 60'000 );
	const VBlankScheduleTime pass{ host, host - lead, cycle, 60'000 };
	OutputTiming shared;
	shared.StepTimer( host - lead, host - cycle, 60'000, false, 0, true, true, lead, &pass, {} );
	REQUIRE( shared.timer );
	const uint64_t eventWake = host + cycle;
	shared.StepTimer( eventWake, host, 60'000, false, 0, true, true, lead, nullptr, {} );
	REQUIRE( shared.canFlip );
	REQUIRE_FALSE( shared.timer );
	CHECK( PaintWakeOverride( std::nullopt, nullptr, false, eventWake ) == eventWake );
}

TEST_CASE( "Nested latches use the active fixed phase before its first pass", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000;
	constexpr uint64_t oldTarget = host + mHzToRefreshCycle( 60'000 );
	constexpr uint64_t newHost = oldTarget + 2'000'000, now = newHost + 500'000;
	const auto rate = GENERATE( 60'000, 240'000 );
	const bool overrideRate = GENERATE( false, true );
	CAPTURE( rate, overrideRate );
	OutputTiming clock;
	clock.StepNested( host, host, 60'000, overrideRate, 0, false, true, lead );
	clock.StepNested( oldTarget - lead, host, 60'000, overrideRate, 0, false, true, lead );
	REQUIRE( clock.timer );
	const auto wake = clock.StepNested( now, newHost, rate, overrideRate, 0, false, true, lead );
	REQUIRE_FALSE( clock.IsVBlank() );
	const auto cycle = mHzToRefreshCycle( rate );
	const uint64_t scan = ( overrideRate ? oldTarget : newHost ) + cycle;
	CHECK( clock.predicted == scan );
	CHECK( clock.tearing == scan );
	const auto ordinary = clock.LatchEstimate( now, clock.predicted, false );
	const auto timed = clock.LatchEstimate( now, clock.predicted, true );
	CHECK( ordinary.time == scan );
	CHECK( timed.time == scan );
	PresentTimingAnchor source;
	source.Latch( 0, timed.time, clock.grid );
	CHECK( source.grid == cycle );
	CHECK( ResolvePresentTarget( cycle, k_uPresentTimingRelative, source.time ) == scan + cycle );

	clock.StepNested( wake, newHost, rate, overrideRate, 0, false, true, lead );
	REQUIRE( clock.timer );
	CHECK( ordinary.GuestTime( clock.grid, clock.fired.ulTargetVBlank, now ) == scan );
	CHECK( timed.GuestTime( clock.grid, clock.fired.ulTargetVBlank, now ) == scan );
	// The ordinary paint for this scan has run. An immediate submission can still reach it.
	clock.StepNested( wake + 1, newHost, rate, overrideRate, 0, false, true, lead );
	REQUIRE_FALSE( clock.timer );
	CHECK( clock.predicted == scan + cycle );
	CHECK( clock.tearing == scan );
	CHECK( clock.LatchEstimate( wake + 1, clock.predicted, true ).time == scan );
	CHECK( clock.LatchEstimate( scan + 1, clock.predicted, true ).time == scan + cycle );
}

TEST_CASE( "A late fixed FIFO dispatch reports the first scan available at latch", "[vblank_schedule]" )
{
	constexpr uint64_t host = 1'000'000'000, lead = 1'000'000;
	constexpr uint64_t cycle = mHzToRefreshCycle( 60'000 ), target = host + cycle;
	for ( uint64_t wake : { target - lead, target + 200'000 } )
	{
		OutputTiming clock;
		clock.StepNested( host, host, 60'000, false, 0, false, true, lead );
		clock.StepNested( wake, host, 60'000, false, 0, false, true, lead );
		REQUIRE( clock.IsVBlank() );
		// Import can delay latch past the scan even if the timer woke on time.
		const uint64_t latch = target + 400'000;
		const auto estimate = LatchPresentEstimate( clock.predicted, false, latch, clock.fired.ulTargetVBlank, clock.grid );
		CHECK( estimate.time == target + cycle );
		CHECK( estimate.GuestTime( clock.grid, clock.fired.ulTargetVBlank, latch ) == estimate.time );
	}
}

TEST_CASE("A shorter draw estimate cannot schedule a refresh twice", "[vblank_schedule]") {
	REQUIRE(NextWake( 1'000'000'000, 4'166'667, 4'166'667, 1'000'000'000, {} ) == 1'000'000'000);
	REQUIRE(NextWake( 1'000'000'000, 4'166'667, 4'118'333, 1'000'010'000, consumed ) == 1'004'215'001);
}

TEST_CASE("Feedback can refine an unconsumed refresh deadline", "[vblank_schedule]") {
	REQUIRE(NextWake( 1'000'020'000, 4'166'667, 4'118'333, 1'000'030'000, {} ) == 1'000'068'334);
}

TEST_CASE("Feedback phase corrections do not repeat a consumed refresh", "[vblank_schedule]") {
	REQUIRE(NextWake( 1'000'020'000, 4'166'667, 4'118'333, 1'000'030'000, consumed ) == 1'004'235'001);
	REQUIRE(NextWake( 999'980'000, 4'166'667, 4'118'333, 1'000'010'000, consumed ) == 1'004'195'001);
	// Late feedback still targets the next unconsumed cycle on the same grid.
	REQUIRE(NextWake( 995'833'333, 4'166'667, 4'118'333, 1'000'010'000, consumed ) == 1'004'215'001);
}

TEST_CASE("VRR feedback is not quantized to a fixed refresh phase", "[vblank_schedule]") {
	VBlankScheduleTime vrrConsumed{ 1'004'166'667, 1'003'866'667 };
	REQUIRE(NextWake( 1'000'020'000, 4'166'667, 300'000, 1'003'876'667, vrrConsumed, true ) == 1'003'886'667);
}

TEST_CASE("The half-cycle boundary belongs to the consumed refresh", "[vblank_schedule]") {
	REQUIRE(NextWake( 1'002'083'333, 4'166'667, 1'000'000, 1'005'000'000, consumed ) == 1'009'416'667);
	REQUIRE(NextWake( 1'002'083'334, 4'166'667, 1'000'000, 1'005'000'000, consumed ) == 1'005'250'001);
}

TEST_CASE("Refresh changes do not retain several cycles of old draw lead", "[vblank_schedule]") {
	VBlankScheduleTime slowConsumed{ 1'016'666'667, 1'000'000'000 };
	REQUIRE(NextWake( 1'000'000'000, 4'166'667, 4'166'667, 1'000'010'000, slowConsumed ) == 1'004'166'667);
	REQUIRE(NextWake( 1'000'000'000, 16'666'667, 4'650'000, 1'000'010'000, consumed ) == 1'012'016'667);
}

TEST_CASE("Small refresh corrections do not reset consumed cycles", "[vblank_schedule]") {
	REQUIRE(NextWake( 1'000'000'000, 4'166'649, 4'118'333, 1'000'010'000, consumed ) == 1'004'214'965);
	REQUIRE(NextWake( 1'000'000'000, 4'166'684, 4'118'333, 1'000'010'000, consumed ) == 1'004'215'035);
}

TEST_CASE("Missing feedback and idle periods still allow forward progress", "[vblank_schedule]") {
	VBlankScheduleTime last = consumed;
	for ( uint64_t target : { 1'008'333'334ul, 1'012'500'001ul, 1'016'666'668ul } )
	{
		uint64_t wake = NextWake( 1'000'000'000, 4'166'667, 4'118'333, last.ulScheduledWakeupPoint + 10'000, last );
		REQUIRE(wake + 4'118'333 == target);
		last = { target, wake };
	}
	REQUIRE(NextWake( 1'000'000'000, 4'166'667, 4'118'333, 2'000'000'000, last ) == 2'000'048'414);
}

TEST_CASE("Explicit cadence does not follow a faster host feedback grid", "[vblank_schedule]") {
	const VBlankScheduleTime previous{ 16'666'667, 14'666'667 };
	const auto next = VBlank::Next({
		.ulLastVBlank = 12'500'001,
		.ulInterval = 8'333'333,
		.ulOffset = 2'000'000,
		.ulNow = 14'676'667,
		.bRateOverride = true,
	}, previous);
	REQUIRE(next.ulTargetVBlank == 25'000'000);
	REQUIRE(next.ulScheduledWakeupPoint == 23'000'000);
}

TEST_CASE("Explicit cadence stays regular despite late or jittered feedback", "[vblank_schedule]") {
	VBlankScheduleTime previous{ 1'004'166'667, 1'000'000'000 };
	VBlank::ScheduleParams params{
		.ulInterval = 4'166'667,
		.ulOffset = 2'000'000,
		.bRateOverride = true,
	};
	for ( uint64_t feedback : { 1'000'020'000ul, 999'980'000ul, 1'008'340'000ul } )
	{
		params.ulLastVBlank = feedback;
		params.ulNow = previous.ulScheduledWakeupPoint + 10'000;
		auto next = VBlank::Next(params, previous);
		REQUIRE(next.ulTargetVBlank - previous.ulTargetVBlank == 4'166'667);
		previous = next;
	}

	params.ulNow = 2'000'000'000;
	const auto resumed = VBlank::Next(params, previous);
	REQUIRE(resumed.ulScheduledWakeupPoint >= params.ulNow);
	REQUIRE(resumed.ulScheduledWakeupPoint < params.ulNow + 4'166'667);
	REQUIRE((resumed.ulTargetVBlank - previous.ulTargetVBlank) % 4'166'667 == 0);
}

TEST_CASE("An explicit rate needs a full interval before another queued nudge", "[vblank_schedule]") {
	const VBlank::ScheduleParams params{ .ulInterval = 4'166'667, .bRateOverride = true };
	REQUIRE(VBlank::TargetFloor(consumed, params) == 1'008'333'333);
}

TEST_CASE("An explicit rate change clamps old draw lead without wedging", "[vblank_schedule]") {
	const VBlankScheduleTime previous{ 1'016'666'667, 1'000'000'000 };
	const auto next = VBlank::Next({
		.ulLastVBlank = 1'000'000'000,
		.ulInterval = 4'166'667,
		.ulOffset = 4'166'667,
		.ulNow = 1'000'010'000,
		.bRateOverride = true,
	}, previous);
	REQUIRE(next.ulTargetVBlank == 1'008'333'334);
	REQUIRE(next.ulScheduledWakeupPoint == 1'004'166'667);
}

TEST_CASE("Explicit rate selection leaves VRR feedback scheduling intact", "[vblank_schedule]") {
	const auto next = VBlank::Next({
		.ulLastVBlank = 1'000'020'000,
		.ulInterval = 4'166'667,
		.ulOffset = 300'000,
		.ulNow = 1'003'876'667,
		.bVRR = true,
		.bRateOverride = true,
	}, { 1'004'166'667, 1'003'866'667 });
	REQUIRE(next.ulTargetVBlank == 1'004'186'667);
}

TEST_CASE("An explicit cadence starts from feedback before its first accepted wake", "[vblank_schedule]") {
	const auto next = VBlank::Next({
		.ulLastVBlank = 1'000'000'000,
		.ulInterval = 8'333'333,
		.ulOffset = 2'000'000,
		.ulNow = 1'001'000'000,
		.bRateOverride = true,
	}, {});
	REQUIRE(next.ulTargetVBlank == 1'008'333'333);
	REQUIRE(next.ulScheduledWakeupPoint == 1'006'333'333);
}

TEST_CASE("Slowing an explicit cadence waits the new interval", "[vblank_schedule]") {
	const auto next = VBlank::Next({
		.ulLastVBlank = 1'002'000'000,
		.ulInterval = 16'666'667,
		.ulOffset = 2'000'000,
		.ulNow = 1'002'000'000,
		.bRateOverride = true,
	}, consumed);
	REQUIRE(next.ulTargetVBlank == 1'020'833'334);
}

TEST_CASE("Leaving VRR resumes explicit cadence without replaying missed slots", "[vblank_schedule]") {
	const auto next = VBlank::Next({
		.ulLastVBlank = 3'599'999'000'000,
		.ulInterval = 10'000'000,
		.ulOffset = 2'000'000,
		.ulNow = 3'600'000'000'000,
		.bRateOverride = true,
	}, { 20'000'000, 18'000'000 });
	REQUIRE(next.ulTargetVBlank == 3'600'010'000'000);
	REQUIRE(next.ulScheduledWakeupPoint == 3'600'008'000'000);
}

TEST_CASE("High nested rates bound a draw lead longer than one interval", "[vblank_schedule]") {
	const auto next = VBlank::Next({
		.ulLastVBlank = 1'000'000'000,
		.ulInterval = 1'000'000,
		.ulOffset = 1'650'000,
		.ulNow = 1'000'000'000,
		.bRateOverride = true,
	}, {});
	REQUIRE(next.ulTargetVBlank == 1'001'000'000);
	REQUIRE(next.ulScheduledWakeupPoint == 1'000'000'000);
}
