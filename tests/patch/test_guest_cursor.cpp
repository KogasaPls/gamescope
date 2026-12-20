#include "guest_cursor.hpp"
#include <catch2/catch_test_macros.hpp>
#include <sys/socket.h>
#include <unistd.h>

TEST_CASE( "A shape restores a visible cursor even with missing theme entries", "[guest_cursor]" )
{
	using namespace gamescope::guest_cursor;
	auto theme = LoadTheme( "gamescope-test-missing-cursor-theme", "32" );
	REQUIRE( theme );
	CHECK( theme->size == 32 );
	auto arrow = Shape( theme, "default" );
	REQUIRE_FALSE( arrow.pixels.empty() );
	CHECK( arrow.pixels.size() == size_t( arrow.nWidth ) * arrow.nHeight );
	CHECK( arrow.nHotspotX >= 0 );
	CHECK( arrow.nHotspotX < arrow.nWidth );
	CHECK( arrow.nHotspotY >= 0 );
	CHECK( arrow.nHotspotY < arrow.nHeight );
	CHECK( Shape( theme, "missing-shape" ).pixels == arrow.pixels );
	auto hand = Shape( theme, "pointer" );
	theme.reset();
	CHECK_FALSE( hand.pixels.empty() );
	CHECK( arrow.pixels.size() == size_t( arrow.nWidth ) * arrow.nHeight );
}

TEST_CASE( "Buffer and shape requests cannot reuse an earlier focus serial", "[guest_cursor]" )
{
	using gamescope::guest_cursor::CanSetCursor;
	auto *display = wl_display_create();
	REQUIRE( display );
	int fds[2];
	REQUIRE( socketpair( AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds ) == 0 );
	wlr_seat_client client{}, other{};
	client.client = wl_client_create( display, fds[0] );
	REQUIRE( client.client );
	std::optional<uint32_t> latest;
	auto *listener = wl_display_add_protocol_logger( display, gamescope::guest_cursor::TrackEnter, &latest );
	REQUIRE( listener );
	auto *pointer = wl_resource_create( client.client, &wl_pointer_interface, 1, 0 );
	auto *surface = wl_resource_create( client.client, &wl_surface_interface, 1, 0 );
	REQUIRE( pointer );
	REQUIRE( surface );
	const auto old = wlr_seat_client_next_serial( &client );
	const auto enter = wlr_seat_client_next_serial( &client );
	wl_pointer_send_enter( pointer, enter, surface, 0, 0 );
	REQUIRE( latest == enter );
	CHECK( CanSetCursor( &client, &client, enter, enter ) );
	CHECK_FALSE( CanSetCursor( &client, &client, old, enter ) );
	CHECK_FALSE( CanSetCursor( &client, &client, enter + 1, enter ) );
	CHECK_FALSE( CanSetCursor( &client, &other, enter, enter ) );
	CHECK_FALSE( CanSetCursor( &client, nullptr, enter, enter ) );
	CHECK_FALSE( CanSetCursor( &client, &client, enter, UINT32_MAX ) );
	const auto button = wlr_seat_client_next_serial( &client );
	wl_pointer_send_button( pointer, button, 123, 0x110, WL_POINTER_BUTTON_STATE_PRESSED );
	CHECK_FALSE( CanSetCursor( &client, &client, button, latest ) );
	CHECK( CanSetCursor( &client, &client, enter, latest ) );
	auto *late = wl_resource_create( client.client, &wl_pointer_interface, 1, 0 );
	REQUIRE( late );
	const auto next = wlr_seat_client_next_serial( &client );
	wl_pointer_send_enter( late, next, surface, 0, 0 );
	CHECK_FALSE( CanSetCursor( &client, &client, enter, latest ) );
	CHECK( CanSetCursor( &client, &client, next, latest ) );
	wl_pointer_send_leave( late, wlr_seat_client_next_serial( &client ), surface );
	CHECK_FALSE( CanSetCursor( &client, &client, next, latest ) );
	wl_protocol_logger_destroy( listener );
	wl_display_destroy_clients( display );
	wl_display_destroy( display );
	close( fds[1] );
}

TEST_CASE( "A guest cursor fits within the hardware allocation", "[guest_cursor]" )
{
	int width = 96, height = 48;
	gamescope::guest_cursor::Fit( width, height, 64, 64 );
	CHECK( width == 64 );
	CHECK( height == 32 );
	gamescope::guest_cursor::Fit( width, height, 64, 16 );
	CHECK( width == 32 );
	CHECK( height == 16 );
	gamescope::guest_cursor::Fit( width, height, 64, 64 );
	CHECK( width == 32 );
	CHECK( height == 16 );
}
