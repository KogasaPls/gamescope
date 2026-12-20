#include "xdg_focus.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>

namespace
{
using namespace gamescope::xdg;

struct TestWindow
{
	uint64_t seq;
	std::optional<Focus> native;
	bool mapped = true;
	bool isSysTrayIcon = false;
	bool isOverlay = false;
	bool isExternalOverlay = false;
	uint32_t appID = 0;
	bool IsMapped() const { return mapped; }
	const Focus *NativeFocus() const { return native ? &*native : nullptr; }
};

TEST_CASE( "Map, unmap and remap select only live guest toplevels", "[xdg_focus]" )
{
	TestWindow launcher{ 1, Focus{ 1 } }, game{ 2, Focus{ 2 } };
	REQUIRE( Prefer( game.NativeFocus(), launcher.NativeFocus() ) == true );
	game.mapped = false;
	REQUIRE_FALSE( Focusable( game ) );
	game.mapped = true;
	REQUIRE( Focusable( game ) );
	launcher.native->mapOrder = 3;
	REQUIRE( Prefer( launcher.NativeFocus(), game.NativeFocus() ) == true );
	launcher.isExternalOverlay = true;
	REQUIRE_FALSE( Focusable( launcher ) );
}

TEST_CASE( "A mixed tie can only fall through to X11 fields for two X11 windows", "[xdg_focus]" )
{
	Focus first{ 1 }, second{ 1 };
	CHECK( Prefer( &first, &first ) == false );
	CHECK( Prefer( &first, &second ) == false );
	CHECK( Prefer( &second, &first ) == false );
	CHECK( Prefer( &first, nullptr ) == true );
	CHECK( Prefer( nullptr, &first ) == false );
	CHECK_FALSE( Prefer( nullptr, nullptr ).has_value() );
	TestWindow x11{ 1, {} }, firstApp{ 2, first }, secondApp{ 3, second };
	std::vector<TestWindow *> windows{ &x11, &firstApp, &secondApp };
	std::stable_sort( windows.begin(), windows.end(), []( auto *a, auto *b ) {
		return Prefer( a->NativeFocus(), b->NativeFocus() ).value_or( false );
	} );
	CHECK( windows == std::vector<TestWindow *>{ &firstApp, &secondApp, &x11 } );
}

TEST_CASE( "A fallback XID cannot steal focus from an untagged application", "[xdg_focus]" )
{
	TestWindow legacy{ 1, {} }, native{ 2, Focus{ 2 } };
	legacy.appID = 42;
	CHECK( ApplicationPriority( legacy, false, true ) < ApplicationPriority( native, false, false ) );
	CHECK( ApplicationPriority( legacy, false, false ) == ApplicationPriority( native, false, false ) );
	CHECK( Prefer( native.NativeFocus(), legacy.NativeFocus() ) == true );
	CHECK( ApplicationPriority( legacy, true, false ) > ApplicationPriority( native, true, false ) );
	CHECK( native.appID == 0 );
}

TEST_CASE( "Focus follows mapped transient chains within an application", "[xdg_focus]" )
{
	TestWindow root{ 1, Focus{ 1 } }, old{ 2, Focus{ 2, 1 } }, settings{ 3, Focus{ 3, 1 } },
		modal{ 4, Focus{ 4, 3 } }, other{ 5, Focus{ 5 } }, x11{ 6, {} };
	std::vector<TestWindow *> windows{ &other, &x11, &old, &settings, &modal, &root };
	CHECK( FollowDialogs( &root, windows ) == &modal );
	std::erase( windows, &modal );
	CHECK( FollowDialogs( &root, windows ) == &settings );
	settings.native->parent = 0;
	CHECK( FollowDialogs( &root, windows ) == &old );
}
}
