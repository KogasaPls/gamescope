#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>

namespace gamescope
{
// Matches GuestViewport in the scalar-layout shader uniform. A zero
// destination uses the original full-texture path. Signed extents and
// axis exchange describe the inverse wl_surface buffer transform.
struct GuestViewport
{
	float x = 0, y = 0, width = 0, height = 0;
	int32_t destWidth = 0, destHeight = 0;
	uint32_t swapXY = 0;

	bool operator==( const GuestViewport & ) const = default;
	bool Active() const { return destWidth > 0; }
	bool Transformed() const { return swapXY || width < 0 || height < 0; }

	// Software cursor sampling uses the same pixel centers as composition.
	std::pair<int, int> Pixel( int dx, int dy, int bufferWidth, int bufferHeight ) const
	{
		if ( !Active() )
			return { dx, dy };

		float u = ( dx + 0.5f ) / destWidth;
		float v = ( dy + 0.5f ) / destHeight;
		if ( swapXY )
			std::swap( u, v );
		return { std::clamp( int( x + u * width ), 0, bufferWidth - 1 ),
				 std::clamp( int( y + v * height ), 0, bufferHeight - 1 ) };
	}
};
static_assert( sizeof( GuestViewport ) == 28 );
}
