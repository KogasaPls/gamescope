#pragma once

#include <cstdint>
#include "../Utils/PresentTiming.h"
#include "gamescope-swapchain-protocol.h"

namespace gamescope
{
	struct PresentTimingRoute
	{
		// Accessed only on the Wayland thread, including resource destruction.
		wl_resource *resource = nullptr;
		// Compositor-owned, including its synchronous child timing commands.
		PresentTimingAnchor source_anchor;
		const bool timing_events = false;
		uint64_t lastCycle = 0;
		uint64_t lastInterval = 0;

		void Refresh( uint64_t cycle, uint64_t interval )
		{
			// Binding another swapchain invalidates the surface cache, but
			// existing resources already know their current properties.
			if ( !resource || ( lastCycle == cycle && lastInterval == interval ) )
				return;
			lastCycle = cycle;
			lastInterval = interval;
			gamescope_swapchain_send_refresh_cycle( resource, cycle >> 32, uint32_t( cycle ) );
			SendTimingProperties( cycle, interval );
		}

		bool SendPresentTiming( uint64_t serial, uint64_t queueEnd, uint64_t dequeued, uint64_t pixelOut ) const
		{
			if ( !resource || !timing_events )
				return false;
			gamescope_swapchain_send_present_timing( resource, serial >> 32, uint32_t(serial),
				queueEnd >> 32, uint32_t(queueEnd), dequeued >> 32, uint32_t(dequeued),
				pixelOut >> 32, uint32_t(pixelOut) );
			return true;
		}

		void SendTimingProperties( uint64_t duration, uint64_t interval ) const
		{
			if ( !resource || !timing_events )
				return;
			gamescope_swapchain_send_timing_properties( resource,
				duration >> 32, uint32_t(duration), interval >> 32, uint32_t(interval) );
		}
	};
}
