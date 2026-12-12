#include <catch2/catch_test_macros.hpp>
#include "wayland_plane_state.hpp"

using namespace gamescope;

TEST_CASE( "Only an already empty subsurface can skip its commit", "[wayland_plane]" )
{
    const WaylandPlaneState image{ .nDstWidth = 640, .nDstHeight = 360, .uFractionalScale = 120 };
    CHECK( PlanPlaneUpdate( false, {}, {} ) == PlaneUpdate::Commit );
    CHECK( PlanPlaneUpdate( true, {}, {} ) == PlaneUpdate::Skip );
    CHECK( PlanPlaneUpdate( true, {}, image ) == PlaneUpdate::SetLayout );
    CHECK( PlanPlaneUpdate( true, image, {} ) == PlaneUpdate::Commit );
    CHECK( PlanPlaneUpdate( true, image, image ) == PlaneUpdate::Commit );
}

TEST_CASE( "The host layout follows the clipped plane independently of the buffer", "[wayland_plane]" )
{
    const WaylandPlaneState image{ .flSrcWidth = 640, .flSrcHeight = 360,
        .nDstWidth = 640, .nDstHeight = 360, .bOpaque = true, .uFractionalScale = 120 };
    auto next = image;
    next.pBuffer = reinterpret_cast<wl_buffer *>( &next );
    next.eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ;
    next.nOutputX = 100;
    CHECK( PlanPlaneUpdate( false, image, next ) == PlaneUpdate::Commit );

    auto changed = [&]( auto field, auto value )
    {
        auto changedPlane = next;
        changedPlane.*field = value;
        CHECK( PlanPlaneUpdate( true, image, changedPlane ) == PlaneUpdate::SetLayout );
    };
    changed( &WaylandPlaneState::flSrcX, 0.25 );
    changed( &WaylandPlaneState::flSrcY, 0.5 );
    changed( &WaylandPlaneState::flSrcWidth, 600 );
    changed( &WaylandPlaneState::flSrcHeight, 350 );
    changed( &WaylandPlaneState::nDestX, -1 );
    changed( &WaylandPlaneState::nDestY, 8 );
    changed( &WaylandPlaneState::nDstWidth, 620 );
    changed( &WaylandPlaneState::nDstHeight, 340 );
    changed( &WaylandPlaneState::bOpaque, false );
    changed( &WaylandPlaneState::uFractionalScale, 150 );
}
