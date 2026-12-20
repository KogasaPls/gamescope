#pragma once

#include <utility>

#include "wlr_begin.hpp"
#include <wlr/types/wlr_xdg_shell.h>
#include "wlr_end.hpp"

namespace gamescope::xdg
{
inline void ConfigureToplevel( wlr_xdg_toplevel *toplevel, std::pair<int, int> output, bool modeChange = false )
{
	const bool maximized = toplevel->requested.maximized;
	const bool fullscreen = toplevel->requested.fullscreen;
	// A request to leave fullscreen needs a configure. An unrelated mode
	// change must leave an already floating window alone.
	if ( modeChange && !maximized && !fullscreen )
		return;

	const bool fill = ( maximized || fullscreen ) && output.first > 0 && output.second > 0;
	const int width = fill ? output.first : 0;
	const int height = fill ? output.second : 0;

	if ( !toplevel->base->initialized )
	{
		toplevel->scheduled.maximized = maximized;
		toplevel->scheduled.fullscreen = fullscreen;
		toplevel->scheduled.width = width;
		toplevel->scheduled.height = height;
		return;
	}

	wlr_xdg_toplevel_set_maximized( toplevel, maximized );
	wlr_xdg_toplevel_set_fullscreen( toplevel, fullscreen );
	wlr_xdg_toplevel_set_size( toplevel, width, height );
}
}
