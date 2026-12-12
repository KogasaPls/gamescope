#include <catch2/catch_test_macros.hpp>
#include "child_frame_callback.hpp"
#include "Utils/OutputTiming.h"

TEST_CASE( "Callback-only children wait for a clock even when VRR can flip", "[child_frame_callback]" )
{
    gamescope::OutputTiming timing;
    timing.vrr = timing.canFlip = true;
    for ( int cap : { 0, 144, 240 } )
    {
        timing.SetRefresh( 144000, cap );
        CHECK( timing.IsVBlank() );
        CHECK_FALSE( timing.IsChildCallbackPass( true ) );
    }
    timing.SetRefresh( 144000, 143 );
    CHECK( timing.IsChildCallbackPass( true ) );
    CHECK_FALSE( timing.IsChildCallbackPass( false ) );
    timing.canFlip = false;
    CHECK_FALSE( timing.IsChildCallbackPass( true ) );
    timing.timer = true;
    CHECK( timing.IsChildCallbackPass( false ) );
}

TEST_CASE( "Only a callback on an independent leaf can skip child damage", "[child_frame_callback]" )
{
    wlr_surface root{}, child{};
    wlr_subsurface sub{};
    sub.surface = &child;
    sub.parent = &root;
    child.mapped = true;
    child.current.committed = WLR_SURFACE_STATE_FRAME_CALLBACK_LIST;
    wl_list_init( &child.current.subsurfaces_above );
    wl_list_init( &child.current.subsurfaces_below );
    pixman_region32_init( &child.buffer_damage );

    const auto callback = [&] { return gamescope::IsChildFrameCallback( sub, &root ); };
    CHECK( callback() );
    CHECK_FALSE( gamescope::IsChildFrameCallback( sub, &child ) );
    sub.synchronized = true;
    CHECK_FALSE( callback() );
    sub.synchronized = false;
    sub.has_cache = true;
    CHECK_FALSE( callback() );
    sub.has_cache = false;
    child.mapped = false;
    CHECK_FALSE( callback() );
    child.mapped = true;

    wl_list descendant{};
    for ( auto *list : { &child.current.subsurfaces_above, &child.current.subsurfaces_below } )
    {
        wl_list_insert( list, &descendant );
        CHECK_FALSE( callback() );
        wl_list_remove( &descendant );
    }
    for ( auto flag : { WLR_SURFACE_STATE_BUFFER, WLR_SURFACE_STATE_VIEWPORT,
              WLR_SURFACE_STATE_TRANSFORM, WLR_SURFACE_STATE_SCALE,
              WLR_SURFACE_STATE_BUFFER_DAMAGE, WLR_SURFACE_STATE_SURFACE_DAMAGE } )
    {
        child.current.committed |= flag;
        CHECK_FALSE( callback() );
        child.current.committed &= ~flag;
    }
    CHECK( callback() );
    pixman_region32_union_rect( &child.buffer_damage, &child.buffer_damage, 0, 0, 2, 2 );
    CHECK_FALSE( callback() );
    pixman_region32_fini( &child.buffer_damage );
}
