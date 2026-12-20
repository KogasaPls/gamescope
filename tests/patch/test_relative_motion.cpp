#include "relative_motion.hpp"
#include <catch2/catch_test_macros.hpp>

TEST_CASE( "Relative motion retains both deltas and the full host timestamp", "[relative_motion]" )
{
	const auto motion = gamescope::RelativeMotion::FromWayland( 7, 0xfffffff0, 1.25, -4, 0.75, -3 ).Scaled( 2 );
	CHECK( motion.timeUsec == 0x7fffffff0ULL );
	CHECK( motion.dx == 2.5 );
	CHECK( motion.dy == -8 );
	CHECK( motion.rawDx == 1.5 );
	CHECK( motion.rawDy == -6 );
	const auto later = gamescope::RelativeMotion::FromWayland( 8, 2, 1, 0, 1, 0 );
	CHECK( later.timeUsec - motion.timeUsec == 18 );
}
