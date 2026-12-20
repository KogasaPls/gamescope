#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include "Utils/LayerCoverage.h"
#include "refresh_rate.h"

namespace gamescope
{
struct NestedPlaneGeometry
{
	pixman_rectangle32_t rect{};
	bool opaque = false;
	bool onOutput = false;
	std::span<const app_viewport::Rect> partialOpaque{};
};

// Use the largest exposed piece of guest content. An output enter is a
// visibility hint: an entirely covered plane may lose all its outputs.
// Geometry still applies before the first enter and on hosts that keep sending
// enters for occluded surfaces. Plane zero is also the black-only fallback.
template<typename Plane, std::size_t N>
uint32_t NestedContentPlane( const Plane (&planes)[N], uint32_t *exposed = nullptr )
{
	LayerCoverage covered;
	std::pair<bool, uint64_t> best{};
	uint32_t selected = 0;
	for ( std::size_t i = N; i-- > 0; )
	{
		auto [rect, opaque, onOutput, partialOpaque] = planes[i].GetContentGeometry();
		if ( !rect.width || !rect.height )
			continue;

		const uint64_t area = covered.Add( rect, opaque && i, partialOpaque );
		if ( area && exposed )
			*exposed |= 1u << i;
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

// sync_output identifies the monitor whose clock actually sampled the
// content. Until the host supplies one, keep the fastest entered mode.
template<typename Outputs, typename GetRate>
int32_t NestedContentRefresh( const Outputs &outputs, typename Outputs::value_type syncOutput,
	typename Outputs::value_type changedOutput, GetRate getRate )
{
	if ( syncOutput && std::ranges::find( outputs, syncOutput ) != outputs.end() )
		return !changedOutput || changedOutput == syncOutput ? getRate( syncOutput ) : 0;

	if ( changedOutput && std::ranges::find( outputs, changedOutput ) == outputs.end() )
		return 0;

	int32_t rate = 0;
	for ( auto output : outputs )
		rate = std::max( rate, getRate( output ) );
	return rate;
}

// Keep a measured fixed period at the same nominal rate. A mode event
// updates that period on a rate switch, preserving a variable or unknown clock.
inline int64_t NestedHostCycleForMode( int64_t feedbackCycle, int32_t previousRate, int32_t modeRate )
{
	return feedbackCycle > 0 && modeRate > 0 && modeRate != previousRate ? mHzToRefreshCycle( modeRate ) : feedbackCycle;
}
}
