#include <catch2/catch_test_macros.hpp>
#include "guest_output.hpp"

TEST_CASE( "An XDG configure uses the current guest mode even before the first commit", "[guest_output]" )
{
	wlr_xdg_surface base{};
	wlr_xdg_toplevel window{};
	window.base = &base;
	auto &state = window.scheduled;
	window.requested.fullscreen = true;
	gamescope::xdg::ConfigureToplevel( &window, { 1280, 720 } );
	CHECK( state.fullscreen );
	CHECK( state.width == 1280 );
	CHECK( state.height == 720 );
	gamescope::xdg::ConfigureToplevel( &window, { 800, 600 }, true );
	CHECK( state.width == 800 );
	CHECK( state.height == 600 );
	window.requested.fullscreen = false;
	window.requested.maximized = true;
	gamescope::xdg::ConfigureToplevel( &window, { 640, 480 }, true );
	CHECK_FALSE( state.fullscreen );
	CHECK( state.maximized );
	CHECK( state.width == 640 );
	CHECK( state.height == 480 );
	window.requested.maximized = false;
	gamescope::xdg::ConfigureToplevel( &window, { 640, 480 } );
	CHECK_FALSE( state.maximized );
	CHECK( state.width == 0 );
	CHECK( state.height == 0 );
	state.width = 300;
	state.height = 200;
	gamescope::xdg::ConfigureToplevel( &window, { 800, 600 }, true );
	CHECK( state.width == 300 );
	CHECK( state.height == 200 );
}

TEST_CASE( "A new mapping only inherits the current toplevel requests", "[guest_output]" )
{
	wlr_xdg_surface base{};
	wlr_xdg_toplevel window{};
	window.base = &base;
	window.requested.fullscreen = true;
	gamescope::xdg::ConfigureToplevel( &window, { 1280, 720 } );
	REQUIRE( window.scheduled.fullscreen );
	window.requested = {};
	gamescope::xdg::ConfigureToplevel( &window, { 800, 600 }, true );
	gamescope::xdg::ConfigureToplevel( &window, { 800, 600 } );
	CHECK_FALSE( window.scheduled.fullscreen );
	CHECK( window.scheduled.width == 0 );
	CHECK( window.scheduled.height == 0 );
	window.requested.maximized = true;
	gamescope::xdg::ConfigureToplevel( &window, { 800, 600 } );
	CHECK( window.scheduled.maximized );
	CHECK( window.scheduled.width == 800 );
	CHECK( window.scheduled.height == 600 );
}
