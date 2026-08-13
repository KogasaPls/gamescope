#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "app_viewport_helpers.hpp"

namespace
{
using gamescope::app_viewport::CaptureLayout;
using gamescope::app_viewport::ClipPlaneToViewport;
using gamescope::app_viewport::ComputeCaptureLayout;
using gamescope::app_viewport::ComputeViewport;
using gamescope::app_viewport::k_uMinDim;
using gamescope::app_viewport::PlaneRect;
using gamescope::app_viewport::Rect;

constexpr uint32_t kOutW = 2560;
constexpr uint32_t kOutH = 1440;
constexpr Rect kOutput{ 0, 0, kOutW, kOutH };
}

TEST_CASE( "No app, or an app that fills the output, shows the whole output", "[app_viewport]" )
{
	REQUIRE( ComputeViewport( std::nullopt, kOutW, kOutH ) == kOutput );
	REQUIRE( ComputeViewport( Rect{ 0, 0, kOutW, kOutH }, kOutW, kOutH ) == kOutput );
	REQUIRE( ComputeViewport( Rect{ 0, 0, 0, 900 }, kOutW, kOutH ) == kOutput );
	REQUIRE( ComputeViewport( Rect{ 100, 100, 800, 600 }, 0, 0 ) == Rect{ 0, 0, 0, 0 } );
}

TEST_CASE( "PipeWire follows the selected window's presented viewport across connector changes", "[app_viewport]" )
{
	struct Window
	{
		int key;
		int GetVirtualConnectorKey( int ) const { return key; }
	};
	struct Connector
	{
		Rect viewport;
		std::optional<Rect> GetCaptureRegion() const { return viewport; }
	};
	struct Focus
	{
		Window *focusWindow;
		Connector *pVirtualConnector;
	};

	Window a{ 1 }, b{ 2 };
	Connector outputA{ { 300, 120, 1280, 720 } }, outputB{ { 800, 400, 640, 480 } };
	std::unordered_map<int, Focus> focuses{ { 1, { &a, &outputA } }, { 2, { &b, &outputB } } };
	Focus targetedA{ &a, nullptr };
	auto region = [&]( const Focus *focus, bool targeted )
	{
		return gamescope::app_viewport::CaptureRegionForFocus( focuses, focus, targeted, 0 );
	};

	REQUIRE( region( &targetedA, true ) == outputA.viewport );
	REQUIRE( region( &focuses.at( 2 ), false ) == outputB.viewport );
	outputB.viewport = { 0, 0, 1920, 1080 };
	REQUIRE( region( &targetedA, true ) == outputA.viewport );
	focuses.erase( 2 );
	REQUIRE( region( &targetedA, true ) == outputA.viewport );

	// A shared output can be presenting a different window from the target.
	focuses.at( 1 ).focusWindow = &b;
	REQUIRE_FALSE( region( &targetedA, true ) );
	focuses.erase( 1 );
	REQUIRE_FALSE( region( &targetedA, true ) );
	REQUIRE_FALSE( region( nullptr, false ) );
}

TEST_CASE( "A smaller app is shown where it sits on the output", "[app_viewport]" )
{
	REQUIRE( ComputeViewport( Rect{ 480, 270, 1600, 900 }, kOutW, kOutH ) == Rect{ 480, 270, 1600, 900 } );
}

TEST_CASE( "A transient tiny buffer is floored, not followed", "[app_viewport]" )
{
	const Rect viewport = ComputeViewport( Rect{ 1279, 719, 1, 1 }, kOutW, kOutH );
	REQUIRE( viewport.uWidth == k_uMinDim );
	REQUIRE( viewport.uHeight == k_uMinDim );
	REQUIRE( viewport.nX == 1279 );
	REQUIRE( viewport.nY == 719 );
}

TEST_CASE( "An app larger than the output, or hanging off its edge, is kept inside", "[app_viewport]" )
{
	REQUIRE( ComputeViewport( Rect{ -100, -100, 4000, 3000 }, kOutW, kOutH ) == kOutput );
	REQUIRE( ComputeViewport( Rect{ 2000, 1000, 800, 600 }, kOutW, kOutH ) == Rect{ 1760, 840, 800, 600 } );
	REQUIRE( ComputeViewport( Rect{ -50, 10, 800, 600 }, kOutW, kOutH ) == Rect{ 0, 10, 800, 600 } );
}

TEST_CASE( "An output below the floor is used whole", "[app_viewport]" )
{
	REQUIRE( ComputeViewport( Rect{ 0, 0, 10, 10 }, 32, 32 ) == Rect{ 0, 0, 32, 32 } );
}

TEST_CASE( "A plane inside the viewport is only translated", "[app_viewport]" )
{
	const Rect viewport{ 480, 270, 1600, 900 };
	const PlaneRect plane{ .nDestX = 480, .nDestY = 270, .flSrcX = 0, .flSrcY = 0, .flSrcWidth = 1600, .flSrcHeight = 900, .nDstWidth = 1600, .nDstHeight = 900 };

	const auto oClipped = ClipPlaneToViewport( plane, viewport );
	REQUIRE( oClipped );
	REQUIRE( *oClipped == PlaneRect{ .nDestX = 0, .nDestY = 0, .flSrcX = 0, .flSrcY = 0, .flSrcWidth = 1600, .flSrcHeight = 900, .nDstWidth = 1600, .nDstHeight = 900 } );
}

TEST_CASE( "A direct base layer may replace the backing when its clipped destination fills the window", "[app_viewport]" )
{
	const Rect viewport{ 320, 180, 1280, 720 };
	REQUIRE( viewport.Contains( viewport ) );
	REQUIRE( Rect{ 319, 180, 1281, 721 }.Contains( viewport ) );
	REQUIRE( Rect{ -1, -1, 1920, 1080 }.Contains( viewport ) );
	REQUIRE_FALSE( Rect{ 321, 180, 1280, 720 }.Contains( viewport ) );
	REQUIRE_FALSE( Rect{ 320, 179, 1280, 720 }.Contains( viewport ) );
	REQUIRE_FALSE( Rect{ 0, 0, 640, 360 }.Contains( Rect{ 0, 0, 1920, 1080 } ) );
}

TEST_CASE( "The composite is cropped to the viewport", "[app_viewport]" )
{
	const Rect viewport{ 480, 270, 1600, 900 };
	const PlaneRect composite{ .nDestX = 0, .nDestY = 0, .flSrcX = 0, .flSrcY = 0, .flSrcWidth = kOutW, .flSrcHeight = kOutH, .nDstWidth = int32_t( kOutW ), .nDstHeight = int32_t( kOutH ) };

	const auto oClipped = ClipPlaneToViewport( composite, viewport );
	REQUIRE( oClipped );
	REQUIRE( *oClipped == PlaneRect{ .nDestX = 0, .nDestY = 0, .flSrcX = 480, .flSrcY = 270, .flSrcWidth = 1600, .flSrcHeight = 900, .nDstWidth = 1600, .nDstHeight = 900 } );
}

TEST_CASE( "A scaled plane crops its source in proportion", "[app_viewport]" )
{
	const Rect viewport{ 400, 0, 800, 600 };
	const PlaneRect plane{ .nDestX = 200, .nDestY = 100, .flSrcX = 0, .flSrcY = 0, .flSrcWidth = 800, .flSrcHeight = 450, .nDstWidth = 1600, .nDstHeight = 900 };

	const auto oClipped = ClipPlaneToViewport( plane, viewport );
	REQUIRE( oClipped );
	REQUIRE( oClipped->nDestX == 0 );
	REQUIRE( oClipped->nDestY == 100 );
	REQUIRE( oClipped->flSrcX == 100.0 );
	REQUIRE( oClipped->flSrcY == 0.0 );
	REQUIRE( oClipped->nDstWidth == 800 );
	REQUIRE( oClipped->nDstHeight == 500 );
	REQUIRE( oClipped->flSrcWidth == 400.0 );
	REQUIRE( oClipped->flSrcHeight == 250.0 );
}

TEST_CASE( "A plane entirely outside the viewport presents nothing", "[app_viewport]" )
{
	const Rect viewport{ 480, 270, 1600, 900 };
	REQUIRE_FALSE( ClipPlaneToViewport( PlaneRect{ .nDestX = 0, .nDestY = 0, .flSrcWidth = 100, .flSrcHeight = 100, .nDstWidth = 100, .nDstHeight = 100 }, viewport ) );
	REQUIRE_FALSE( ClipPlaneToViewport( PlaneRect{ .nDestX = 2100, .nDestY = 300, .flSrcWidth = 100, .flSrcHeight = 100, .nDstWidth = 100, .nDstHeight = 100 }, viewport ) );
	REQUIRE_FALSE( ClipPlaneToViewport( PlaneRect{ .nDestX = 500, .nDestY = 300, .flSrcWidth = 100, .flSrcHeight = 100, .nDstWidth = 0, .nDstHeight = 100 }, viewport ) );
}

TEST_CASE( "A plane touching the far edge keeps its last pixel", "[app_viewport]" )
{
	const Rect viewport{ 0, 0, 100, 100 };
	const auto oClipped = ClipPlaneToViewport( PlaneRect{ .nDestX = 99, .nDestY = 99, .flSrcWidth = 10, .flSrcHeight = 10, .nDstWidth = 10, .nDstHeight = 10 }, viewport );
	REQUIRE( oClipped );
	REQUIRE( oClipped->nDstWidth == 1 );
	REQUIRE( oClipped->nDstHeight == 1 );
	REQUIRE( oClipped->flSrcWidth == 1.0 );
}


TEST_CASE( "A crop below the viewport's fixed-point resolution is dropped", "[app_viewport]" )
{
	using gamescope::app_viewport::ClipPlaneToViewport;
	using gamescope::app_viewport::PlaneRect;
	using gamescope::app_viewport::Rect;

	// One source pixel stretched across a thousand, clipped to its last column:
	// the surviving source width rounds to zero in 24.8 fixed point.
	const PlaneRect plane{ .nDestX = -999, .nDestY = 0, .flSrcX = 0.0, .flSrcY = 0.0,
		.flSrcWidth = 1.0, .flSrcHeight = 1.0, .nDstWidth = 1000, .nDstHeight = 1000 };

	REQUIRE( !ClipPlaneToViewport( plane, Rect{ 0, 0, 1000, 1000 } ).has_value() );
}

TEST_CASE( "A left crop moves the source origin by the source-per-destination ratio", "[app_viewport]" )
{
	using gamescope::app_viewport::ClipPlaneToViewport;
	using gamescope::app_viewport::PlaneRect;
	using gamescope::app_viewport::Rect;

	// Two source pixels per destination pixel horizontally, four vertically, so
	// swapping the two ratios or dropping either changes the answer.
	const PlaneRect plane{ .nDestX = -10, .nDestY = -10, .flSrcX = 0.0, .flSrcY = 0.0,
		.flSrcWidth = 200.0, .flSrcHeight = 400.0, .nDstWidth = 100, .nDstHeight = 100 };

	const auto oClipped = ClipPlaneToViewport( plane, Rect{ 0, 0, 1000, 1000 } );

	REQUIRE( oClipped.has_value() );
	REQUIRE( oClipped->nDestX == 0 );
	REQUIRE( oClipped->nDestY == 0 );
	REQUIRE( oClipped->flSrcX == 20.0 );
	REQUIRE( oClipped->flSrcY == 40.0 );
	REQUIRE( oClipped->flSrcWidth == 180.0 );
	REQUIRE( oClipped->flSrcHeight == 360.0 );
	REQUIRE( oClipped->nDstWidth == 90 );
	REQUIRE( oClipped->nDstHeight == 90 );
}

namespace
{
using gamescope::app_viewport::DecideHostConfigure;
using gamescope::app_viewport::HostConfigureAction;
using gamescope::app_viewport::HostConfigureInput;
using gamescope::app_viewport::HostConfigureState;
using gamescope::app_viewport::Rect;

constexpr Rect k_Output{ 0, 0, 1280, 720 };
constexpr Rect k_Viewport{ 0, 0, 800, 600 };
}

TEST_CASE( "The first configure is adopted before any Present", "[app_viewport][configure]" )
{
	const auto result = DecideHostConfigure( HostConfigureState{}, HostConfigureInput{ false, Rect{ 0, 0, 1280, 720 }, k_Output, true } );
	REQUIRE( result.eAction == HostConfigureAction::AdoptConfigured );
	REQUIRE( result.outputToAdopt == Rect{ 0, 0, 1280, 720 } );
	REQUIRE( result.state == HostConfigureState{} );
}

TEST_CASE( "A later floating configure is not adopted while tracking", "[app_viewport][configure]" )
{
	const HostConfigureState state{ false, {}, {}, k_Viewport };
	const auto result = DecideHostConfigure( state, HostConfigureInput{ false, Rect{ 0, 0, 1000, 1000 }, k_Output, true } );
	REQUIRE( result.eAction == HostConfigureAction::KeepOutput );
	REQUIRE( result.state == state );
}

TEST_CASE( "A dictated configure sizes the output and remembers the floating geometry", "[app_viewport][configure]" )
{
	const HostConfigureState state{ false, {}, {}, k_Viewport };
	const auto result = DecideHostConfigure( state, HostConfigureInput{ true, Rect{ 0, 0, 1920, 1080 }, k_Output, true } );
	REQUIRE( result.eAction == HostConfigureAction::AdoptConfigured );
	REQUIRE( result.outputToAdopt == Rect{ 0, 0, 1920, 1080 } );
	REQUIRE( result.state.bHostDictated );
	REQUIRE( result.state.floatingOutput == k_Output );
	REQUIRE( result.state.floatingViewport == k_Viewport );
}

TEST_CASE( "Entering a dictated state twice keeps the first floating geometry", "[app_viewport][configure]" )
{
	const HostConfigureState state{ true, k_Output, k_Viewport, Rect{ 0, 0, 1920, 1080 } };
	const auto result = DecideHostConfigure( state, HostConfigureInput{ true, Rect{ 0, 0, 2560, 1440 }, Rect{ 0, 0, 1920, 1080 }, true } );
	REQUIRE( result.eAction == HostConfigureAction::AdoptConfigured );
	REQUIRE( result.state.floatingOutput == k_Output );
	REQUIRE( result.state.floatingViewport == k_Viewport );
}

TEST_CASE( "Leaving a dictated state restores the floating output and viewport", "[app_viewport][configure]" )
{
	const HostConfigureState state{ true, k_Output, k_Viewport, Rect{ 0, 0, 1920, 1080 } };
	const auto result = DecideHostConfigure( state, HostConfigureInput{ false, Rect{ 0, 0, 800, 600 }, Rect{ 0, 0, 1920, 1080 }, true } );
	REQUIRE( result.eAction == HostConfigureAction::RestoreFloating );
	REQUIRE( result.outputToAdopt == k_Output );
	REQUIRE( result.state.viewport == k_Viewport );
	REQUIRE_FALSE( result.state.bHostDictated );
	REQUIRE( result.bCroppingOutput );
}

TEST_CASE( "A window dictated from map keeps the dictated size when it leaves", "[app_viewport][configure]" )
{
	const HostConfigureState state{ true, k_Output, {}, Rect{ 0, 0, 1920, 1080 } };
	const auto result = DecideHostConfigure( state, HostConfigureInput{ false, Rect{ 0, 0, 800, 600 }, Rect{ 0, 0, 1920, 1080 }, true } );
	REQUIRE( result.eAction == HostConfigureAction::KeepOutput );
	REQUIRE_FALSE( result.state.bHostDictated );
}

TEST_CASE( "Tracking off adopts every configure", "[app_viewport][configure]" )
{
	const HostConfigureState state{ true, k_Output, k_Viewport, Rect{ 0, 0, 1920, 1080 } };
	const auto leaving = DecideHostConfigure( state, HostConfigureInput{ false, Rect{ 0, 0, 800, 600 }, Rect{ 0, 0, 1920, 1080 }, false } );
	REQUIRE( leaving.eAction == HostConfigureAction::AdoptConfigured );
	REQUIRE( leaving.outputToAdopt == Rect{ 0, 0, 800, 600 } );
	const auto floating = DecideHostConfigure( HostConfigureState{ false, {}, {}, k_Viewport }, HostConfigureInput{ false, Rect{ 0, 0, 1000, 1000 }, k_Output, false } );
	REQUIRE( floating.eAction == HostConfigureAction::AdoptConfigured );
}

TEST_CASE( "Surface input restores the cropped output origin at fractional scale", "[app_viewport][input]" )
{
    // A touch at logical (100, 40) in a 150%-scaled window cropped at
    // output (320, 180) lands at physical output (470, 240).
    using gamescope::app_viewport::SurfaceCoordinateToOutput;
    REQUIRE( SurfaceCoordinateToOutput( 100.0, 180, 320, 1920 ) == 470.0 / 1920.0 );
    REQUIRE( SurfaceCoordinateToOutput( 40.0, 180, 180, 1080 ) == 240.0 / 1080.0 );
    REQUIRE( SurfaceCoordinateToOutput( 100.0, 120, 0, 1920 ) == 100.0 / 1920.0 );
}

TEST_CASE( "A capture the size of the region shows it unscaled at the buffer origin", "[app_viewport]" )
{
	REQUIRE( ComputeCaptureLayout( Rect{ 880, 420, 800, 600 }, kOutW, kOutH, 800, 600 ) == CaptureLayout{ 2560, 1440, 880.0f, 420.0f } );
}

TEST_CASE( "A capture padded past the region for alignment is not scaled", "[app_viewport]" )
{
	REQUIRE( ComputeCaptureLayout( Rect{ 880, 420, 801, 601 }, kOutW, kOutH, 802, 602 ) == CaptureLayout{ 2560, 1440, 880.0f, 420.0f } );
}

TEST_CASE( "A downscaled capture scales the canvas and the origin", "[app_viewport]" )
{
	REQUIRE( ComputeCaptureLayout( Rect{ 880, 420, 800, 600 }, kOutW, kOutH, 400, 300 ) == CaptureLayout{ 1280, 720, 440.0f, 210.0f } );
}

TEST_CASE( "A capture smaller in one dimension scales only that dimension", "[app_viewport]" )
{
	const CaptureLayout layout = ComputeCaptureLayout( Rect{ 880, 420, 800, 600 }, kOutW, kOutH, 400, 600 );
	REQUIRE( layout.uCanvasWidth == 1280 );
	REQUIRE( layout.uCanvasHeight == 1440 );
	REQUIRE( layout.flOriginX == 440.0f );
	REQUIRE( layout.flOriginY == 420.0f );
}

TEST_CASE( "An empty region lays the scene out on the whole output", "[app_viewport]" )
{
	const CaptureLayout layout = ComputeCaptureLayout( Rect{ 10, 20, 0, 0 }, kOutW, kOutH, 400, 300 );
	REQUIRE( layout.uCanvasWidth == kOutW );
	REQUIRE( layout.uCanvasHeight == kOutH );
}
