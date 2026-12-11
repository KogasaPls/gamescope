#include <catch2/catch_test_macros.hpp>

#include "pointer_constraint_policy.hpp"

TEST_CASE( "The host pointer request follows the cursor image, focus and constraint", "[pointer_constraint_policy]" )
{
	using gamescope::HostPointerRequest;
	using gamescope::host_pointer_request;
	CHECK( host_pointer_request( { false, false, false, false } ) == HostPointerRequest::Free );
	CHECK( host_pointer_request( { true,  false, false, false } ) == HostPointerRequest::Free );
	CHECK( host_pointer_request( { true,  false, true,  false } ) == HostPointerRequest::Locked );
	CHECK( host_pointer_request( { false, false, true,  false } ) == HostPointerRequest::Confined );
	CHECK( host_pointer_request( { true,  false, true,  true  } ) == HostPointerRequest::Confined );
	CHECK( host_pointer_request( { false, false, true,  true  } ) == HostPointerRequest::Confined );
	CHECK( host_pointer_request( { true,  true,  true,  false } ) == HostPointerRequest::Free );
	CHECK( host_pointer_request( { false, true,  true,  false } ) == HostPointerRequest::Free );
}
