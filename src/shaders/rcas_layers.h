#include "guest_viewport.h"

layout(binding = 0, scalar)
uniform layers_t {
	uvec2 u_layer0Offset;
	vec2 u_scale[VKR_MAX_LAYERS - 1];
	vec2 u_offset[VKR_MAX_LAYERS - 1];
	float u_opacity[VKR_MAX_LAYERS];
	mat3x4 u_ctm[VKR_MAX_LAYERS];
	uint u_borderMask;
	uint u_frameId;
	uint u_c1;

	uint u_shaderFilter;
	uint u_alphaMode;

	// hdr
	float u_linearToNits;
	float u_nitsToLinear;
	float u_itmSdrNits;
	float u_itmTargetNits;

	uint u_rotation;
	GuestViewport u_viewport[VKR_MAX_LAYERS - 1];
};
