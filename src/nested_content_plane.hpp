#pragma once

#include <cstdint>

namespace gamescope
{
// The host's scene never samples the black backing buffer, so feedback on the
// backing plane is always discarded.
inline uint32_t NestedContentPlane( bool bVisible, bool bFullComposite, bool bBackingPlane, bool bLayer0Mapped )
{
	return bVisible && !bFullComposite && bBackingPlane && bLayer0Mapped ? 1 : 0;
}
}
