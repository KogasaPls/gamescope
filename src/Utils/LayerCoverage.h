#pragma once

#include <cstdint>
#include <pixman.h>

namespace gamescope
{
// Walk layers from front to back. Each opaque rectangle hides pixels from
// every lower layer, including when several rectangles together cover it.
class LayerCoverage
{
public:
	LayerCoverage() { pixman_region32_init( &m_covered ); }
	~LayerCoverage() { pixman_region32_fini( &m_covered ); }
	LayerCoverage( const LayerCoverage & ) = delete;
	LayerCoverage &operator=( const LayerCoverage & ) = delete;

	uint64_t Add( const pixman_rectangle32_t &rect, bool opaque )
	{
		pixman_region32_t visible;
		pixman_region32_init_rect( &visible, rect.x, rect.y, rect.width, rect.height );
		pixman_region32_subtract( &visible, &visible, &m_covered );
		int count = 0;
		const auto *boxes = pixman_region32_rectangles( &visible, &count );
		uint64_t area = 0;
		for ( int i = 0; i < count; ++i )
			area += uint64_t( int64_t( boxes[i].x2 ) - boxes[i].x1 ) * ( int64_t( boxes[i].y2 ) - boxes[i].y1 );
		pixman_region32_fini( &visible );
		if ( opaque && area )
			pixman_region32_union_rect( &m_covered, &m_covered, rect.x, rect.y, rect.width, rect.height );
		return area;
	}

private:
	pixman_region32_t m_covered;
};
}
