#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdint>

#include "app_viewport_helpers.hpp"

namespace
{
using gamescope::app_viewport::OutputCoordinateToSurface;
using gamescope::app_viewport::SurfaceCoordinateToOutput;
using Catch::Matchers::WithinAbs;
}

TEST_CASE( "An output pixel maps back to the surface coordinate it came from", "[host_cursor_position]" )
{
	constexpr int32_t nOrigin = 37;
	constexpr uint32_t uExtent = 1920;

	for ( uint32_t uScale : { 120u, 180u, 240u } )
	{
		for ( double flSurface : { 0.0, 12.5, 640.0, 1279.75 } )
		{
			const double flOutputPixel = SurfaceCoordinateToOutput( flSurface, uScale, nOrigin, uExtent ) * uExtent;
			REQUIRE_THAT( OutputCoordinateToSurface( flOutputPixel, uScale, nOrigin ), WithinAbs( flSurface, 1e-9 ) );
		}
	}
}

TEST_CASE( "Output pixels convert to logical surface coordinates", "[host_cursor_position]" )
{
	REQUIRE( OutputCoordinateToSurface( 1920.0, 180, 0 ) == 1280.0 );
	REQUIRE( OutputCoordinateToSurface( 100.0, 120, 60 ) == 40.0 );
}
