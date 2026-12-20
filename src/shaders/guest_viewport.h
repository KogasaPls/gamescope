// Scalar layout matches gamescope::GuestViewport.
struct GuestViewport {
	vec4 source;
	ivec2 dest;
	uint swapXY;
};
#define HAS_GUEST_VIEWPORT 1
