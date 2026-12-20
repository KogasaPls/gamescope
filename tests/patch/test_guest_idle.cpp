#include <array>
#include <catch2/catch_test_macros.hpp>
#include "guest_idle.hpp"
#include "guest_surface.hpp"
#include "nested_content_plane.hpp"

TEST_CASE( "Inhibitors follow surface lifetime and reference counts without an image change", "[guest_idle]" )
{
	gamescope::GuestIdle idle;
	CHECK_FALSE( idle.Add() );
	CHECK_FALSE( idle.Active() );
	CHECK( idle.SetMapped( true ) );
	CHECK( idle.Active() );
	CHECK_FALSE( idle.Add() );
	CHECK_FALSE( idle.Remove() );
	CHECK( idle.SetMapped( false ) );
	CHECK_FALSE( idle.Active() );
	CHECK( idle.SetMapped( true ) );
	CHECK( idle.Remove() );
	CHECK_FALSE( idle.Active() );
	CHECK_FALSE( idle.SetMapped( false ) );
}

TEST_CASE( "An inhibitor applies only on the connector showing that surface", "[guest_idle]" )
{
	struct Surface { gamescope::GuestIdle idle; } root, child, other;
	std::array<Surface *, 3> first{ nullptr, &root, &child }, second{ &other };
	root.idle.SetMapped( true );
	other.idle.SetMapped( true );
	child.idle.SetMapped( true );
	child.idle.Add();
	CHECK_FALSE( gamescope::VisibleInhibitor( first, 0b011 ) );
	CHECK( gamescope::VisibleInhibitor( first, 0b110 ) );
	CHECK_FALSE( gamescope::VisibleInhibitor( first, 0 ) );
	CHECK_FALSE( gamescope::VisibleInhibitor( second, 1 ) );
	root.idle.Add();
	child.idle.SetMapped( false );
	CHECK_FALSE( gamescope::VisibleInhibitor( first, 0b100 ) );
	CHECK( gamescope::VisibleInhibitor( first, 0b110 ) );
	root.idle.Remove();
	CHECK_FALSE( gamescope::VisibleInhibitor( first, 0b110 ) );
}

TEST_CASE( "An attachment retry preserves only the idle requests on the retained host plane", "[guest_idle]" )
{
	struct Surface { gamescope::GuestIdle idle; } picture, overlay;
	for ( auto *surface : { &picture, &overlay } )
	{
		surface->idle.SetMapped( true );
		surface->idle.Add();
	}

	gamescope::GuestIdlePlanes<Surface *, 3> planes;
	std::array<Surface *, 3> layers{ nullptr, &picture, &overlay };
	planes.SetComposite( 0b010, [&]( size_t i ) { return layers[i]; } );
	CHECK( planes.Active( 1 ) );
	CHECK_FALSE( planes.Active( 0 ) );
	// A failed replacement on plane zero leaves the old composite there.
	planes.SetPlane( 1, &overlay );
	CHECK( planes.Active( 1 ) );
	CHECK( planes.Active( 2 ) );
	picture.idle.Remove();
	CHECK_FALSE( planes.Active( 1 ) );
	picture.idle.Add();
	planes.SetPlane( 0, nullptr );
	CHECK_FALSE( planes.Active( 1 ) );
	CHECK( planes.Active( 2 ) );

	// Dropping the subsurfaces while the root retries preserves the old root.
	planes.SetPlane( 0, &picture );
	planes.SetPlane( 1, nullptr );
	CHECK_FALSE( planes.Active( 2 ) );
	CHECK( planes.Active( 1 ) );
	planes.SetComposite( 0, [&]( size_t i ) { return layers[i]; } );
	CHECK_FALSE( planes.Active( 1 ) );
}

TEST_CASE( "Opaque regions cover only complete pixels in surface coordinates", "[guest_idle]" )
{
	wlr_surface child{};
	child.current.transform = WL_OUTPUT_TRANSFORM_90;
	child.current.buffer_width = 80;
	child.current.buffer_height = 160;
	child.current.viewport.has_dst = true;
	child.current.width = child.current.viewport.dst_width = 40;
	child.current.height = child.current.viewport.dst_height = 20;
	pixman_region32_init_rect( &child.opaque_region, 0, 0, 40, 20 );
	const auto full = gamescope::SurfaceOpaqueRegion( &child );
	CHECK( full.full );
	CHECK( full.boxes.empty() );

	pixman_region32_clear( &child.opaque_region );
	pixman_region32_union_rect( &child.opaque_region, &child.opaque_region, 1, 0, 39, 20 );
	const auto gap = gamescope::SurfaceOpaqueRegion( &child );
	pixman_region32_fini( &child.opaque_region );
	CHECK_FALSE( gap.full );
	CHECK( full.full );
	const gamescope::app_viewport::Rect rect{ 10, 20, 40, 20 };
	const auto partial = gap.Project( rect, rect, 40, 20 );
	REQUIRE( partial.size() == 1 );
	CHECK( partial[0] == gamescope::app_viewport::Rect{ 1, 0, 39, 20 } );

	gamescope::LayerCoverage covered;
	CHECK( covered.Add( { 10, 20, 40, 20 }, false, partial ) == 800 );
	CHECK( covered.Add( { 10, 20, 40, 20 }, false ) == 20 );
	CHECK( covered.Add( { 11, 20, 39, 20 }, false ) == 0 );
	const auto cropped = gap.Project( rect, { 11, 20, 39, 20 }, 26, 13 );
	REQUIRE( cropped.size() == 1 );
	CHECK( cropped[0] == gamescope::app_viewport::Rect{ 0, 0, 26, 13 } );

	struct Plane
	{
		gamescope::NestedPlaneGeometry geometry;
		auto GetContentGeometry() const { return geometry; }
	} planes[] = { { { { 10, 20, 40, 20 }, true, true } }, { { { 10, 20, 40, 20 }, false, true, partial } } };
	uint32_t exposed = 0;
	gamescope::NestedContentPlane( planes, &exposed );
	CHECK( exposed == 3 );
	planes[0].geometry.rect = { 11, 20, 39, 20 };
	exposed = 0;
	gamescope::NestedContentPlane( planes, &exposed );
	CHECK( exposed == 2 );
	planes[1].geometry.partialOpaque = {};
	exposed = 0;
	gamescope::NestedContentPlane( planes, &exposed );
	CHECK( exposed == 3 );
}

TEST_CASE( "A fading image honors the original surface only while visible and requesting", "[guest_idle]" )
{
	struct Surface { gamescope::GuestIdle idle; } old, next;
	old.idle.SetMapped( true );
	old.idle.Add();
	gamescope::GuestIdlePlanes<Surface *, 2> planes;
	auto image = [&]( size_t i ) { return i ? &next : &old; };
	planes.SetComposite( 3, image );
	CHECK( planes.Active( 1 ) );
	old.idle.Remove();
	CHECK_FALSE( planes.Active( 1 ) );
	old.idle.Add();
	old.idle.SetMapped( false );
	CHECK_FALSE( planes.Active( 1 ) );
	old.idle.SetMapped( true );
	CHECK( planes.Active( 1 ) );
	planes.SetComposite( 2, image );
	CHECK_FALSE( planes.Active( 1 ) );
}
