#pragma once

#include "guest_viewport.hpp"
#include "Utils/LayerCoverage.h"
#include "wlr_begin.hpp"
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_xdg_shell.h>
#include "wlr_end.hpp"

namespace gamescope
{
// The press target keeps its grab across a subsurface or popup boundary.
// wlroots already supplies surface coordinates, including viewport scaling.
inline wlr_surface *PointerSurfaceAt( wlr_xdg_surface *root, wlr_surface *held,
									 double x, double y, double *sx, double *sy )
{
	if ( held == root->surface )
	{
		*sx = x;
		*sy = y;
		return held;
	}
	if ( held )
	{
		struct Grab
		{
			wlr_surface *held;
			int x = 0, y = 0;
			bool found = false;
		} grab{ held };
		wlr_xdg_surface_for_each_surface( root, []( wlr_surface *surface, int dx, int dy, void *data )
		{
			auto &target = *static_cast<Grab *>( data );
			if ( surface == target.held )
				target = { surface, dx, dy, true };
		}, &grab );
		if ( grab.found )
		{
			*sx = x - grab.x;
			*sy = y - grab.y;
			return held;
		}
	}
	return wlr_xdg_surface_surface_at( root, x, y, sx, sy );
}

inline SurfaceCoverage SurfaceOpaqueRegion( wlr_surface *surface )
{
	return SurfaceCoverage::Snapshot( &surface->opaque_region, surface->current.width, surface->current.height );
}

// Snapshot on the Wayland thread. The next commit can replace or clear a
// viewport before the compositor has latched this buffer.
inline GuestViewport SurfaceViewport( wlr_surface *surface )
{
	const auto &s = surface->current;
	if ( s.width <= 0 || s.height <= 0 ||
		 ( !s.viewport.has_src && s.transform == WL_OUTPUT_TRANSFORM_NORMAL &&
		   s.width == s.buffer_width && s.height == s.buffer_height ) )
		return {};

	wlr_fbox box;
	wlr_surface_get_buffer_source_box( surface, &box );
	if ( box.width <= 0 || box.height <= 0 ||
		 ( s.transform == WL_OUTPUT_TRANSFORM_NORMAL && box.x == 0 && box.y == 0 &&
		   box.width == s.width && box.height == s.height &&
		   s.width == s.buffer_width && s.height == s.buffer_height ) )
		return {};

	// wlroots already placed the crop in buffer coordinates. Map the
	// surface axes into that box, reversing the relevant edges.
	const bool flipX = s.transform == WL_OUTPUT_TRANSFORM_180 || s.transform == WL_OUTPUT_TRANSFORM_270 ||
					   s.transform == WL_OUTPUT_TRANSFORM_FLIPPED || s.transform == WL_OUTPUT_TRANSFORM_FLIPPED_270;
	const bool flipY = s.transform == WL_OUTPUT_TRANSFORM_90 || s.transform == WL_OUTPUT_TRANSFORM_180 ||
					   s.transform == WL_OUTPUT_TRANSFORM_FLIPPED_180 || s.transform == WL_OUTPUT_TRANSFORM_FLIPPED_270;

	return {
		float( flipX ? box.x + box.width : box.x ), float( flipY ? box.y + box.height : box.y ),
		float( flipX ? -box.width : box.width ), float( flipY ? -box.height : box.height ),
		s.width, s.height, uint32_t( s.transform & 1 )
	};
}
}
