#pragma once

#include "Utils/Algorithm.h"

#include <cstdint>
#include <vector>

namespace gamescope
{
enum class WindowLayer { Absent, Base, Overlay, ExternalOverlay };

// A skipped output cannot decide the fate of a layer shared with another
// connector. A busy connector has not missed its opportunity yet.
template <typename Outputs, typename Window>
bool CanStillPresent( const Outputs &outputs, Window *win, const std::vector<uint64_t> &missed )
{
	for ( const auto &[key, owner] : outputs )
		if ( owner.LayerFor( win ) != WindowLayer::Absent && !Algorithm::Contains( missed, key ) )
			return true;
	return false;
}

// The layer of a focus's frame that shows w. paint_all paints the override,
// underlay and decoration windows only above a focus window. Without one it
// presents a frame only when it holds a base commit, and paints the overlay,
// notification and external overlay windows above that commit.
template <typename Focus, typename Window>
WindowLayer WindowLayerFor( const Focus &focus, const Window *w, bool bHeldBase )
{
	if ( focus.focusWindow )
	{
		if ( w == focus.focusWindow || ( w->isSteamStreamingClientVideo && focus.focusWindow->isSteamStreamingClient ) )
			return WindowLayer::Base;
		if ( w == focus.overrideWindow || Algorithm::Contains( focus.overrideUnderlayWindows, w ) ||
		     Algorithm::Contains( focus.decorationWindows, w ) )
			return WindowLayer::Overlay;
	}
	else if ( !bHeldBase )
		return WindowLayer::Absent;
	if ( w->opacity && ( w == focus.overlayWindow || w == focus.notificationWindow ) )
		return WindowLayer::Overlay;
	if ( w->opacity && ( w == focus.externalOverlayWindow || Algorithm::Contains( focus.extraExternalOverlayWindows, w ) ) )
		return WindowLayer::ExternalOverlay;
	return WindowLayer::Absent;
}
}
