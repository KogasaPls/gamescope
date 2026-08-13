#pragma once

#include <cstdint>
#include <optional>
#include <utility>

namespace gamescope::hdr_metadata
{
// The color-management-v1 version 1 rules require max L above min L and
// nonzero max_cll and max_fall within the target luminance range (min L, max L].
// Gamescope applies that range check at every bound version. Use the mastering
// range when it is sent, or the PQ range up to 10000 cd/m2 otherwise.
// A forwarded max_fall must also be no greater than a forwarded max_cll.
//
// Units follow the two definitions: hdr_metadata_infoframe carries min
// mastering luminance in 0.0001 cd/m2 and everything else in 1 cd/m2, and
// the protocol's min_lum argument is likewise cd/m2 * 10000 while max_lum,
// max_cll and max_fall are unscaled. Comparisons therefore scale the
// unscaled values by 10000 rather than dividing the minimum.

inline constexpr uint32_t k_uPqPeakLuminance = 10000;

struct SanitizedHdrLuminance
{
	std::optional<std::pair<uint32_t, uint32_t>> masteringLuminance;
	std::optional<uint32_t> maxCll;
	std::optional<uint32_t> maxFall;
};

inline SanitizedHdrLuminance SanitizeHdrLuminance(
	uint32_t uMinMasteringLuminance,
	uint32_t uMaxMasteringLuminance,
	uint32_t uMaxCll,
	uint32_t uMaxFall,
	bool bCanSendMastering )
{
	SanitizedHdrLuminance sanitized;

	if ( uint64_t( uMaxMasteringLuminance ) * 10000u > uint64_t( uMinMasteringLuminance ) )
		sanitized.masteringLuminance = std::make_pair( uMinMasteringLuminance, uMaxMasteringLuminance );

	const bool bMasteringSent = bCanSendMastering && sanitized.masteringLuminance;
	const auto IsForwardable = [&]( uint32_t uLuminance )
	{
		if ( !bMasteringSent )
			return uLuminance != 0 && uLuminance <= k_uPqPeakLuminance;
		return uint64_t( uLuminance ) * 10000u > uint64_t( uMinMasteringLuminance ) &&
			uLuminance <= uMaxMasteringLuminance;
	};

	if ( IsForwardable( uMaxCll ) )
		sanitized.maxCll = uMaxCll;

	if ( IsForwardable( uMaxFall ) && ( !sanitized.maxCll || uMaxFall <= *sanitized.maxCll ) )
		sanitized.maxFall = uMaxFall;

	return sanitized;
}
}
