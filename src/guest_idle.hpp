#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cassert>
#include <cstdint>

namespace gamescope
{
// Requests and map transitions belong to the Wayland thread. A displayed
// image can outlive the surface, so only publish the resulting state.
class GuestIdle
{
public:
	bool Add() { ++count; return Update(); }
	bool Remove() { assert( count ); --count; return Update(); }
	bool SetMapped( bool value ) { mapped = value; return count && Update(); }
	bool Active() const { return active.load(); }

private:
	bool Update()
	{
		const bool next = mapped && count;
		return active.exchange( next ) != next;
	}

	uint32_t count = 0;
	bool mapped = false;
	std::atomic<bool> active = false;
};

template<typename Surfaces>
bool VisibleInhibitor( const Surfaces &surfaces, uint32_t exposed )
{
	for ( const auto &surface : surfaces )
	{
		if ( ( exposed & 1 ) && surface && surface->idle.Active() )
			return true;
		exposed >>= 1;
	}
	return false;
}

// The root holds a single direct buffer or a composite of several guests.
// Subsurfaces can be replaced independently while the root keeps its buffer.
template<typename Surface, std::size_t N>
class GuestIdlePlanes
{
public:
	void SetPlane( std::size_t plane, const Surface &surface )
	{
		if ( plane )
			children[plane - 1] = surface;
		else
		{
			root[0] = surface;
			for ( std::size_t i = 1; i < N; ++i )
				root[i] = {};
		}
	}

	template<typename GetSurface>
	void SetComposite( uint32_t exposed, GetSurface get )
	{
		for ( std::size_t i = 0; i < N; ++i )
		{
			if ( exposed & ( 1u << i ) )
				root[i] = get( i );
			else
				root[i] = {};
		}
	}

	bool Active( uint32_t exposedPlanes ) const
	{
		return ( ( exposedPlanes & 1 ) && VisibleInhibitor( root, UINT32_MAX ) ) ||
			   VisibleInhibitor( children, exposedPlanes >> 1 );
	}

private:
	std::array<Surface, N> root{}, children{};
};
}
