#include <memory>
#include <X11/extensions/Xfixes.h>
#include "backend.h"
#include "Utils/Defer.h"
#include "xwayland_ctx.hpp"

extern const char *g_pOriginalDisplay;

namespace gamescope
{
	std::shared_ptr<INestedHints::CursorInfo> GetX11HostCursor()
	{
		if ( !g_pOriginalDisplay )
			return nullptr;

		Display *display = XOpenDisplay( g_pOriginalDisplay );
		if ( !display )
			return nullptr;
		defer( XCloseDisplay( display ) );

		int xfixes_event, xfixes_error;
		if ( !XFixesQueryExtension( display, &xfixes_event, &xfixes_error ) )
		{
			xwm_log.errorf("No XFixes extension on current compositor");
			return nullptr;
		}

		XFixesCursorImage *image = XFixesGetCursorImage( display );
		if ( !image )
			return nullptr;
		defer( XFree( image ) );

		// XFixes supplies a flat array of unsigned long pixels, including
		// when the fallback cursor is not square.
		std::vector<uint32_t> cursorData( image->pixels, image->pixels + size_t( image->width ) * image->height );

		return std::make_shared<INestedHints::CursorInfo>(INestedHints::CursorInfo
		{
			.pPixels   = std::move( cursorData ),
			.uWidth    = image->width,
			.uHeight   = image->height,
			.nXHotspot = image->xhot,
			.nYHotspot = image->yhot,
		});
	}
}
