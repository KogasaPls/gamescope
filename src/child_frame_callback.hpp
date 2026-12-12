#pragma once

#include "wlr_begin.hpp"
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_subcompositor.h>
#include "wlr_end.hpp"

namespace gamescope
{
// Only a direct, desynchronized leaf has no other surface state to apply.
// A parent commit can reposition and restack children, including cached ones.
inline bool IsChildFrameCallback( const wlr_subsurface &sub, wlr_surface *root )
{
    auto &surface = *sub.surface;
    return sub.parent == root && !sub.synchronized && !sub.has_cache && surface.mapped &&
        surface.current.committed == WLR_SURFACE_STATE_FRAME_CALLBACK_LIST &&
        wl_list_empty( &surface.current.subsurfaces_above ) &&
        wl_list_empty( &surface.current.subsurfaces_below ) &&
        !pixman_region32_not_empty( &surface.buffer_damage );
}
}
