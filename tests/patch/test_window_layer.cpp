#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <vector>

#include "window_layer.hpp"

using gamescope::WindowLayer;
using gamescope::WindowLayerFor;

namespace
{
struct Window
{
	unsigned int opacity = 0xffffffff;
	bool isSteamStreamingClient = false;
	bool isSteamStreamingClientVideo = false;
};

struct Focus
{
	Window *focusWindow = nullptr;
	Window *overlayWindow = nullptr;
	Window *externalOverlayWindow = nullptr;
	Window *notificationWindow = nullptr;
	Window *overrideWindow = nullptr;
	std::vector<Window *> overrideUnderlayWindows;
	std::vector<Window *> decorationWindows;
	std::vector<Window *> extraExternalOverlayWindows;
	WindowLayer LayerFor( const Window *win ) const { return WindowLayerFor( *this, win, false ); }
};

struct Windows
{
	Window game, overlay, externalOverlay, notification, menu, underlay, decoration, other;

	Focus Focused( Window *focusWindow )
	{
		return Focus{ focusWindow, &overlay, &externalOverlay, &notification, &menu, { &underlay }, { &decoration } };
	}
};
}

TEST_CASE( "Without a focus window the overlay windows are painted over the held base commit", "[window_layer]" )
{
	Windows windows;
	const Focus focus = windows.Focused( nullptr );
	CHECK( WindowLayerFor( focus, &windows.overlay, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.notification, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.externalOverlay, true ) == WindowLayer::ExternalOverlay );
}

TEST_CASE( "Extra external overlays share the external overlay's layer", "[window_layer]" )
{
	Windows windows;
	Focus focus = windows.Focused( &windows.game );
	focus.extraExternalOverlayWindows = { &windows.other };
	CHECK( WindowLayerFor( focus, &windows.other, false ) == WindowLayer::ExternalOverlay );
	focus.focusWindow = nullptr;
	CHECK( WindowLayerFor( focus, &windows.other, true ) == WindowLayer::ExternalOverlay );
	CHECK( WindowLayerFor( focus, &windows.other, false ) == WindowLayer::Absent );
	windows.other.opacity = 0;
	CHECK( WindowLayerFor( focus, &windows.other, true ) == WindowLayer::Absent );
}

TEST_CASE( "Without a focus window or a held base commit no window is painted", "[window_layer]" )
{
	Windows windows;
	const Focus focus = windows.Focused( nullptr );
	CHECK( WindowLayerFor( focus, &windows.overlay, false ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( focus, &windows.notification, false ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( focus, &windows.externalOverlay, false ) == WindowLayer::Absent );
}

TEST_CASE( "Without a focus window override, underlay and decoration windows are not painted", "[window_layer]" )
{
	Windows windows;
	const Focus focus = windows.Focused( nullptr );
	CHECK( WindowLayerFor( focus, &windows.menu, true ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( focus, &windows.underlay, true ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( focus, &windows.decoration, true ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( focus, &windows.other, true ) == WindowLayer::Absent );
}

TEST_CASE( "With a focus window each painted window has its layer", "[window_layer]" )
{
	Windows windows;
	const Focus focus = windows.Focused( &windows.game );
	CHECK( WindowLayerFor( focus, &windows.game, true ) == WindowLayer::Base );
	CHECK( WindowLayerFor( focus, &windows.menu, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.underlay, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.decoration, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.overlay, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.notification, true ) == WindowLayer::Overlay );
	CHECK( WindowLayerFor( focus, &windows.externalOverlay, true ) == WindowLayer::ExternalOverlay );
	CHECK( WindowLayerFor( focus, &windows.other, true ) == WindowLayer::Absent );
}

TEST_CASE( "A transparent overlay window is not painted", "[window_layer]" )
{
	Windows windows;
	windows.overlay.opacity = windows.notification.opacity = windows.externalOverlay.opacity = 0;
	for ( Window *focusWindow : { &windows.game, static_cast<Window *>( nullptr ) } )
	{
		const Focus focus = windows.Focused( focusWindow );
		CHECK( WindowLayerFor( focus, &windows.overlay, true ) == WindowLayer::Absent );
		CHECK( WindowLayerFor( focus, &windows.notification, true ) == WindowLayer::Absent );
		CHECK( WindowLayerFor( focus, &windows.externalOverlay, true ) == WindowLayer::Absent );
	}
}

TEST_CASE( "The streaming video is a base layer only under a streaming client focus", "[window_layer]" )
{
	Windows windows;
	windows.other.isSteamStreamingClientVideo = true;
	CHECK( WindowLayerFor( windows.Focused( &windows.game ), &windows.other, true ) == WindowLayer::Absent );
	CHECK( WindowLayerFor( windows.Focused( nullptr ), &windows.other, true ) == WindowLayer::Absent );
	windows.game.isSteamStreamingClient = true;
	CHECK( WindowLayerFor( windows.Focused( &windows.game ), &windows.other, true ) == WindowLayer::Base );
}

TEST_CASE( "An unsubmitted frame stays pending only while an output can still sample it", "[window_layer]" )
{
	Windows windows;
	std::vector<std::pair<uint64_t, Focus>> outputs{
		{ 7, windows.Focused( &windows.game ) }, { 8, windows.Focused( &windows.game ) }
	};
	CHECK_FALSE( gamescope::CanStillPresent( outputs, &windows.other, {} ) );
	CHECK( gamescope::CanStillPresent( outputs, &windows.game, {} ) );
	CHECK( gamescope::CanStillPresent( outputs, &windows.game, { 7 } ) );
	CHECK_FALSE( gamescope::CanStillPresent( outputs, &windows.game, { 7, 8 } ) );
	outputs.pop_back();
	CHECK_FALSE( gamescope::CanStillPresent( outputs, &windows.game, { 7 } ) );
}
