#include <catch2/catch_test_macros.hpp>

#include "nested_content_plane.hpp"

using gamescope::NestedContentPlane;

namespace
{
struct Plane
{
	pixman_rectangle32_t rect{};
	bool opaque = true;
	bool entered = true;
	bool backing = false;
	bool IsOnOutput() const { return entered; }
	gamescope::NestedPlaneGeometry GetContentGeometry() const { return { backing ? pixman_rectangle32_t{} : rect, opaque, entered }; }
};
}

TEST_CASE( "A newly attached full-cover child holds FIFO before its first enter", "[nested_content_plane]" )
{
	Plane planes[] = { { { 0, 0, 320, 200 } }, { { 0, 0, 320, 200 }, true, false } };
	REQUIRE( NestedContentPlane( planes ) == 1 );
	CHECK( gamescope::NestedFeedbackOnOutput( planes, 1 ) );

	// The feedback plane lost its output while another piece remains visible.
	planes[1].rect = { 0, 0, 64, 40 };
	CHECK_FALSE( gamescope::NestedFeedbackOnOutput( planes, 1 ) );
	planes[0].entered = false;
	CHECK_FALSE( gamescope::NestedFeedbackOnOutput( planes, 1 ) );
}

TEST_CASE( "A small child cannot move the base window's presentation clock", "[nested_content_plane]" )
{
	Plane planes[] = { { { 0, 0, 320, 200 } }, { { 200, 80, 64, 40 } } };
	CHECK( NestedContentPlane( planes ) == 0 );

	// The host covered only the child.
	planes[1].entered = false;
	CHECK( NestedContentPlane( planes ) == 0 );

	// The right edge of the window reaches a different output.
	planes[1] = { { 306, 80, 14, 40 } };
	CHECK( NestedContentPlane( planes ) == 0 );
}

TEST_CASE( "Feedback follows the exposed part of the cropped content", "[nested_content_plane]" )
{
	// Both child rectangles have already been clipped to the viewport.
	Plane planes[] = { { { 0, 0, 320, 200 } }, { { 0, 0, 192, 200 } }, {} };
	CHECK( NestedContentPlane( planes ) == 1 );

	// Two non-overlapping children completely cover their larger base.
	planes[2] = { { 192, 0, 128, 200 } };
	CHECK( NestedContentPlane( planes ) == 1 );

	// The full-cover child has not received its first enter event yet.
	planes[1] = {};
	planes[2] = { { 0, 0, 320, 200 }, true, false };
	CHECK( NestedContentPlane( planes ) == 2 );

	// A translucent overlay can leave the full base visible.
	planes[2] = { { 0, 0, 192, 200 }, false };
	CHECK( NestedContentPlane( planes ) == 0 );
}

TEST_CASE( "Letterbox bars cannot be selected over visible content", "[nested_content_plane]" )
{
	Plane planes[] = { { { 0, 0, 320, 200 }, true, true, true }, {},
	                   { { 80, 50, 160, 100 } }, { { 100, 80, 32, 20 } } };
	CHECK( NestedContentPlane( planes ) == 2 );
	// Only the small overlay is still on a host output.
	planes[2].entered = false;
	CHECK( NestedContentPlane( planes ) == 3 );
	planes[2] = {};
	planes[3] = {};
	CHECK( NestedContentPlane( planes ) == 0 );
}
