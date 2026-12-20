#pragma once

#include <cstdint>
#include <pixman.h>
#include <span>
#include <vector>
#include "app_viewport_helpers.hpp"

namespace gamescope
{
// wlroots clips the opaque region to the surface after buffer transform,
// crop and destination sizing. Keep this declaration with the image.
struct SurfaceCoverage
{
	using Rect = app_viewport::Rect;
	bool full = false;
	uint32_t width = 0, height = 0;
	std::vector<Rect> boxes;

	bool operator==( const SurfaceCoverage & ) const = default;

	static SurfaceCoverage Snapshot( pixman_region32_t *region, int32_t w, int32_t h )
	{
		if ( w <= 0 || h <= 0 || !pixman_region32_not_empty( region ) )
			return {};
		pixman_box32_t bounds{ 0, 0, w, h };
		if ( pixman_region32_contains_rectangle( region, &bounds ) == PIXMAN_REGION_IN )
			return { .full = true };

		SurfaceCoverage result{ .width = uint32_t( w ), .height = uint32_t( h ) };
		int count = 0;
		auto *rects = pixman_region32_rectangles( region, &count );
		result.boxes.reserve( count );
		for ( int i = 0; i < count; ++i )
		{
			const auto &b = rects[i];
			result.boxes.push_back( { b.x1, b.y1, uint32_t( b.x2 - b.x1 ), uint32_t( b.y2 - b.y1 ) } );
		}
		return result;
	}

	// Only whole destination pixels inside a declared rectangle can hide
	// another surface. The host plane can be smaller than the clipped image.
	std::vector<Rect> Project( const Rect &layer, const Rect &clip, uint32_t dstWidth, uint32_t dstHeight ) const
	{
		std::vector<Rect> result;
		if ( boxes.empty() || !clip.IsValid() )
			return result;

		auto edge = []( uint32_t pos, uint32_t size, uint32_t extent, int64_t cut,
		                uint32_t visible, uint32_t dest, bool upper )
		{
			int64_t pixel = ( int64_t( pos ) * extent + ( upper ? 0 : size - 1 ) ) / size;
			pixel = std::clamp<int64_t>( pixel - cut, 0, visible );
			return uint32_t( ( pixel * dest + ( upper ? 0 : visible - 1 ) ) / visible );
		};
		const int64_t cutX = int64_t( clip.nX ) - layer.nX;
		const int64_t cutY = int64_t( clip.nY ) - layer.nY;
		for ( const auto &b : boxes )
		{
			auto x1 = edge( b.nX, width, layer.uWidth, cutX, clip.uWidth, dstWidth, false );
			auto y1 = edge( b.nY, height, layer.uHeight, cutY, clip.uHeight, dstHeight, false );
			auto x2 = edge( b.nX + b.uWidth, width, layer.uWidth, cutX, clip.uWidth, dstWidth, true );
			auto y2 = edge( b.nY + b.uHeight, height, layer.uHeight, cutY, clip.uHeight, dstHeight, true );
			if ( x1 < x2 && y1 < y2 )
				result.push_back( { int32_t( x1 ), int32_t( y1 ), x2 - x1, y2 - y1 } );
		}
		return result;
	}
};

// Walk layers from front to back. Each opaque rectangle hides pixels from
// every lower layer, including when several rectangles together cover it.
class LayerCoverage
{
public:
	LayerCoverage() { pixman_region32_init( &m_covered ); }
	~LayerCoverage() { pixman_region32_fini( &m_covered ); }
	LayerCoverage( const LayerCoverage & ) = delete;
	LayerCoverage &operator=( const LayerCoverage & ) = delete;

	uint64_t Add( const pixman_rectangle32_t &rect, bool opaque, std::span<const app_viewport::Rect> partial = {} )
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
		else if ( area )
			for ( const auto &box : partial )
				pixman_region32_union_rect( &m_covered, &m_covered, rect.x + box.nX, rect.y + box.nY, box.uWidth, box.uHeight );
		return area;
	}

private:
	pixman_region32_t m_covered;
};
}
