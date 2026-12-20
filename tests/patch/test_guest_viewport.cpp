#include <catch2/catch_test_macros.hpp>
#include "guest_surface.hpp"
#include "wlr_begin.hpp"
#include <wlr/types/wlr_subcompositor.h>
#include "wlr_end.hpp"

TEST_CASE( "Guest surface sizes remain logical across crop, scale and reset", "[guest_viewport]" )
{
	wlr_surface surface{};
	auto &s = surface.current;
	s.buffer_width = s.width = 800;
	s.buffer_height = s.height = 600;
	s.scale = 1;
	CHECK_FALSE( gamescope::SurfaceViewport( &surface ).Active() );

	s.viewport.has_src = true;
	s.viewport.src = { 0, 0, 800, 600 };
	CHECK_FALSE( gamescope::SurfaceViewport( &surface ).Active() );
	s.viewport.has_src = false;
	s.viewport.has_dst = true;
	s.width = 400;
	s.height = 150;
	auto stretched = gamescope::SurfaceViewport( &surface );
	CHECK( stretched.destWidth == 400 );
	CHECK( stretched.destHeight == 150 );
	CHECK( stretched.Pixel( 100, 100, 800, 600 ) == std::pair{ 201, 402 } );

	s.viewport.has_src = true;
	s.viewport.src = { 10.5, 20.25, 320, 240 };
	s.scale = 2;
	auto cropped = gamescope::SurfaceViewport( &surface );
	CHECK( cropped.x == 21 );
	CHECK( cropped.y == 40.5 );
	CHECK( cropped.width == 640 );
	CHECK( cropped.height == 480 );
	CHECK( cropped.Pixel( 0, 0, 800, 600 ) == std::pair{ 21, 42 } );
	CHECK( cropped.Pixel( 399, 149, 800, 600 ) == std::pair{ 660, 518 } );
	CHECK_FALSE( cropped.Transformed() );
	CHECK( cropped != stretched );

	s.viewport = {};
	s.height = 300;
	auto scaled = gamescope::SurfaceViewport( &surface );
	CHECK( scaled.Pixel( 200, 100, 800, 600 ) == std::pair{ 401, 201 } );
	s.scale = 1;
	s.width = 800;
	s.height = 600;
	CHECK_FALSE( gamescope::SurfaceViewport( &surface ).Active() );
	// Previously queued frames retain their own crop.
	CHECK( cropped.x == 21 );
}

TEST_CASE( "All buffer orientations map surface corners back to their source", "[guest_viewport]" )
{
	wlr_surface surface{};
	auto &s = surface.current;
	s.scale = 1;
	s.buffer_width = 5;
	s.buffer_height = 3;
	const std::pair<int, int> corners[] = {
		{ 0, 0 }, { 0, 2 }, { 4, 2 }, { 4, 0 }, { 4, 0 }, { 0, 0 }, { 0, 2 }, { 4, 2 }
	};
	for ( int i = 0; i < 8; ++i )
	{
		s.transform = wl_output_transform( i );
		s.width = ( i & 1 ) ? 3 : 5;
		s.height = ( i & 1 ) ? 5 : 3;
		auto view = gamescope::SurfaceViewport( &surface );
		CHECK( view.Transformed() == ( i != 0 ) );
		CHECK( view.Pixel( 0, 0, 5, 3 ) == corners[i] );
		CHECK( view.Pixel( s.width - 1, s.height - 1, 5, 3 ) ==
			std::pair{ 4 - corners[i].first, 2 - corners[i].second } );
	}
}

TEST_CASE( "Pointer hits and grabs use the child surface's logical coordinates", "[guest_viewport]" )
{
	wlr_surface root{}, child{};
	for ( auto *surface : { &root, &child } )
	{
		surface->mapped = true;
		wl_list_init( &surface->current.subsurfaces_above );
		wl_list_init( &surface->current.subsurfaces_below );
		pixman_region32_init_rect( &surface->input_region, 0, 0, 640, 480 );
	}
	root.current.width = 640;
	root.current.height = 480;
	child.current.width = 40;
	child.current.height = 20;
	child.current.buffer_width = 80;
	child.current.buffer_height = 40;
	child.current.viewport.has_dst = true;
	child.current.viewport.dst_width = 40;
	child.current.viewport.dst_height = 20;
	wlr_subsurface sub{};
	sub.surface = &child;
	sub.parent = &root;
	sub.current.x = 100;
	sub.current.y = 50;
	wl_list_insert( &root.current.subsurfaces_above, &sub.current.link );
	wlr_xdg_surface xdg{};
	xdg.surface = &root;
	wl_list_init( &xdg.popups );

	double x, y;
	using gamescope::PointerSurfaceAt;
	CHECK( PointerSurfaceAt( &xdg, nullptr, 105, 55, &x, &y ) == &child );
	CHECK( x == 5 );
	CHECK( y == 5 );
	CHECK( PointerSurfaceAt( &xdg, &child, 150, 40, &x, &y ) == &child );
	CHECK( x == 50 );
	CHECK( y == -10 );
	CHECK( PointerSurfaceAt( &xdg, nullptr, 150, 40, &x, &y ) == &root );
	pixman_region32_clear( &child.input_region );
	CHECK( PointerSurfaceAt( &xdg, nullptr, 105, 55, &x, &y ) == &root );
	child.mapped = false;
	CHECK( PointerSurfaceAt( &xdg, &child, 105, 55, &x, &y ) == &root );
	pixman_region32_clear( &root.input_region );
	CHECK_FALSE( PointerSurfaceAt( &xdg, nullptr, 105, 55, &x, &y ) );
	pixman_region32_fini( &root.input_region );
	pixman_region32_fini( &child.input_region );
}
