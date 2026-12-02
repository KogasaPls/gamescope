#include <catch2/catch_test_macros.hpp>

#include "nested_content_plane.hpp"

using gamescope::NestedContentPlane;

TEST_CASE( "A hidden window uses the toplevel", "[nested_content_plane]" )
{
	REQUIRE( NestedContentPlane( false, false, true, true ) == 0 );
}

TEST_CASE( "A full composite uses the toplevel", "[nested_content_plane]" )
{
	REQUIRE( NestedContentPlane( true, true, true, true ) == 0 );
}

TEST_CASE( "Without a backing plane the toplevel carries layer 0", "[nested_content_plane]" )
{
	REQUIRE( NestedContentPlane( true, false, false, true ) == 0 );
	REQUIRE( NestedContentPlane( true, false, false, false ) == 0 );
}

TEST_CASE( "With a backing plane the first subsurface carries layer 0", "[nested_content_plane]" )
{
	REQUIRE( NestedContentPlane( true, false, true, true ) == 1 );
}

TEST_CASE( "With a backing plane and no layer 0 buffer the toplevel is used", "[nested_content_plane]" )
{
	REQUIRE( NestedContentPlane( true, false, true, false ) == 0 );
}
