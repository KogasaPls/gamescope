#pragma once

#include "wlr_begin.hpp"
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include "wlr_end.hpp"

namespace gamescope
{
// wlroots replaces both committed masks when applying a surface state.
// A previously enabled hint alone says nothing about the current commit.
inline bool IsCursorHintOnly( const wlr_surface &surface, const wlr_pointer_constraint_v1 *constraint )
{
    return !surface.current.committed && constraint && constraint->surface == &surface &&
        constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED &&
        constraint->current.committed == WLR_POINTER_CONSTRAINT_V1_STATE_CURSOR_HINT &&
        wl_list_empty( &surface.current.frame_callback_list ) &&
        wl_list_empty( &surface.current.subsurfaces_below ) &&
        wl_list_empty( &surface.current.subsurfaces_above ) &&
        !pixman_region32_not_empty( &surface.buffer_damage );
}
}
