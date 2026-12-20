#pragma once

#include <cstdint>

namespace gamescope
{
	// The relative-pointer protocol has its own 64-bit microsecond clock.
	// Keep this event separate from the seat's millisecond motion sequence.
	struct RelativeMotion
	{
		uint64_t timeUsec;
		double dx, dy;
		double rawDx, rawDy;

		static RelativeMotion FromWayland( uint32_t hi, uint32_t lo, double dx, double dy, double rawDx, double rawDy )
		{
			return { ( uint64_t( hi ) << 32 ) | lo, dx, dy, rawDx, rawDy };
		}

		RelativeMotion Scaled( double gain ) const
		{
			return { timeUsec, dx * gain, dy * gain, rawDx * gain, rawDy * gain };
		}
	};
}
