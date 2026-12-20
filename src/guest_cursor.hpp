#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include "wlr_begin.hpp"
#include <wlr/xcursor.h>
#include <wlr/types/wlr_seat.h>
#include "wlr_end.hpp"

struct ClientCursorImage_t
{
	std::vector<uint32_t> pixels;
	int32_t nWidth = 0;
	int32_t nHeight = 0;
	int32_t nHotspotX = 0;
	int32_t nHotspotY = 0;
};

namespace gamescope::guest_cursor
{
	// Binding another wl_pointer during focus sends a fresh enter without a
	// seat focus change. Remember only the serial actually sent on the wire.
	inline void TrackEnter( void *data, wl_protocol_logger_type type, const wl_protocol_logger_message *event )
	{
		if ( type != WL_PROTOCOL_LOGGER_EVENT )
			return;
		auto &enter = *static_cast<std::optional<uint32_t> *>( data );
		if ( event->message == &wl_pointer_interface.events[WL_POINTER_ENTER] )
			enter = event->arguments[0].u;
		else if ( event->message == &wl_pointer_interface.events[WL_POINTER_LEAVE] )
			enter.reset();
	}

	inline bool CanSetCursor( wlr_seat_client *client, wlr_seat_client *focused, uint32_t serial, std::optional<uint32_t> enter )
	{
		return client && client == focused && enter == serial &&
			wlr_seat_client_validate_event_serial( client, serial );
	}

	// A backend may allocate a fixed-size cursor plane smaller than the
	// requested theme image. Preserve its aspect ratio within that plane.
	inline void Fit( int &width, int &height, int maxWidth, int maxHeight )
	{
		if ( width <= 0 || height <= 0 || ( width <= maxWidth && height <= maxHeight ) )
			return;
		if ( int64_t( width ) * maxHeight > int64_t( height ) * maxWidth )
		{
			height = std::max( 1, int( int64_t( height ) * maxWidth / width ) );
			width = maxWidth;
		}
		else
		{
			width = std::max( 1, int( int64_t( width ) * maxHeight / height ) );
			height = maxHeight;
		}
	}

	using Theme = std::unique_ptr<wlr_xcursor_theme, decltype( &wlr_xcursor_theme_destroy )>;

	inline Theme LoadTheme( const char *name, const char *size )
	{
		const int requested = size ? std::atoi( size ) : 0;
		return Theme{ wlr_xcursor_theme_load( name, requested > 0 ? requested : 24 ), wlr_xcursor_theme_destroy };
	}

	inline ClientCursorImage_t Shape( const Theme &theme, const char *name )
	{
		ClientCursorImage_t image;
		if ( !theme )
			return image;
		auto *cursor = wlr_xcursor_theme_get_cursor( theme.get(), name );
		if ( !cursor )
			cursor = wlr_xcursor_theme_get_cursor( theme.get(), "default" );
		if ( !cursor || !cursor->image_count )
			return image;
		const auto &frame = *cursor->images[0];
		image.nWidth = frame.width;
		image.nHeight = frame.height;
		image.nHotspotX = frame.hotspot_x;
		image.nHotspotY = frame.hotspot_y;
		image.pixels.resize( size_t( frame.width ) * frame.height );
		std::memcpy( image.pixels.data(), frame.buffer, image.pixels.size() * sizeof( uint32_t ) );
		return image;
	}
}
