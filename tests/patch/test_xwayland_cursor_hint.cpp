#include <catch2/catch_test_macros.hpp>
#include "xwayland_cursor_hint.hpp"

TEST_CASE( "Only a fresh position hint on an otherwise unchanged surface can skip an image", "[xwayland_cursor_hint]" )
{
    wlr_surface surface{}, other{};
    wl_list_init( &surface.current.frame_callback_list );
    wl_list_init( &surface.current.subsurfaces_below );
    wl_list_init( &surface.current.subsurfaces_above );
    pixman_region32_init( &surface.buffer_damage );

    wlr_pointer_constraint_v1 constraint{};
    constraint.surface = &surface;
    constraint.type = WLR_POINTER_CONSTRAINT_V1_LOCKED;
    constraint.current.cursor_hint.enabled = true;
    const auto hintOnly = [&] { return gamescope::IsCursorHintOnly( surface, &constraint ); };

    CHECK_FALSE( gamescope::IsCursorHintOnly( surface, nullptr ) );
    CHECK_FALSE( hintOnly() ); // The last hint remains enabled across commits.
    constraint.current.committed = WLR_POINTER_CONSTRAINT_V1_STATE_CURSOR_HINT;
    CHECK( hintOnly() );
    constraint.current.committed |= WLR_POINTER_CONSTRAINT_V1_STATE_REGION;
    CHECK_FALSE( hintOnly() );
    constraint.current.committed = WLR_POINTER_CONSTRAINT_V1_STATE_CURSOR_HINT;
    constraint.surface = &other;
    CHECK_FALSE( hintOnly() );
    constraint.surface = &surface;
    constraint.type = WLR_POINTER_CONSTRAINT_V1_CONFINED;
    CHECK_FALSE( hintOnly() );
    constraint.type = WLR_POINTER_CONSTRAINT_V1_LOCKED;

    for ( auto flag : { WLR_SURFACE_STATE_BUFFER, WLR_SURFACE_STATE_FRAME_CALLBACK_LIST,
              WLR_SURFACE_STATE_SURFACE_DAMAGE, WLR_SURFACE_STATE_BUFFER_DAMAGE,
              WLR_SURFACE_STATE_INPUT_REGION, WLR_SURFACE_STATE_OPAQUE_REGION,
              WLR_SURFACE_STATE_VIEWPORT, WLR_SURFACE_STATE_SCALE,
              WLR_SURFACE_STATE_TRANSFORM, WLR_SURFACE_STATE_OFFSET } )
    {
        surface.current.committed = flag;
        CHECK_FALSE( hintOnly() );
    }
    surface.current.committed = 0;
    for ( auto *list : { &surface.current.frame_callback_list,
              &surface.current.subsurfaces_below, &surface.current.subsurfaces_above } )
    {
        wl_list entry{};
        wl_list_insert( list, &entry );
        CHECK_FALSE( hintOnly() );
        wl_list_remove( &entry );
    }
    CHECK( hintOnly() );
    pixman_region32_union_rect( &surface.buffer_damage, &surface.buffer_damage, 0, 0, 1, 1 );
    CHECK_FALSE( hintOnly() );
    pixman_region32_fini( &surface.buffer_damage );
}
