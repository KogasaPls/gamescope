#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include "Utils/LayerCoverage.h"

namespace gamescope
{
struct NestedPlaneGeometry
{
	pixman_rectangle32_t rect{};
	bool opaque = false;
	bool onOutput = false;
};

// Use the largest exposed piece of guest content. An output enter is a
// visibility hint: an entirely covered plane may lose all its outputs.
// Geometry still applies before the first enter and on hosts that keep sending
// enters for occluded surfaces. Plane zero is also the black-only fallback.
template<typename Plane, std::size_t N>
uint32_t NestedContentPlane( const Plane (&planes)[N] )
{
	LayerCoverage covered;
	std::pair<bool, uint64_t> best{};
	uint32_t selected = 0;
	for ( std::size_t i = N; i-- > 0; )
	{
		auto [rect, opaque, onOutput] = planes[i].GetContentGeometry();
		if ( !rect.width || !rect.height )
			continue;

		const uint64_t area = covered.Add( rect, opaque && i );
		const std::pair score{ onOutput, area };
		if ( area && score > best )
		{
			selected = i;
			best = score;
		}
	}
	return selected;
}

template<typename Plane, std::size_t N>
bool NestedFeedbackOnOutput( const Plane (&planes)[N], uint32_t selected )
{
	if ( planes[selected].IsOnOutput() )
		return true;
	// Before a newly mapped plane enters, an entered sibling can establish
	// visibility. If another content plane actually became visible, let the
	// next submission switch feedback to it immediately.
	return std::ranges::any_of( planes, &Plane::IsOnOutput ) && NestedContentPlane( planes ) == selected;
}
}
