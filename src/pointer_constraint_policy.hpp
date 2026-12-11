#pragma once

namespace gamescope
{
enum class HostPointerRequest { Free, Confined, Locked };

struct PointerConstraintState
{
	bool bCursorImageEmpty;      // the focus cursor exists and its image is empty
	bool bSteamWindow;           // window_is_steam( inputFocusWindow )
	bool bHasConstraint;         // the nested client holds an active pointer constraint
	bool bRelativeFilteredAppId; // the app id is in s_uRelativeMouseFilteredAppids
};

constexpr HostPointerRequest host_pointer_request( const PointerConstraintState &state )
{
	if ( !state.bHasConstraint || state.bSteamWindow )
		return HostPointerRequest::Free;

	if ( state.bCursorImageEmpty && !state.bRelativeFilteredAppId )
		return HostPointerRequest::Locked;

	return HostPointerRequest::Confined;
}
}
