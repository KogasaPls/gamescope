#pragma once

#include <span>

#include <X11/X.h>
#include <X11/Xatom.h>

namespace gamescope
{
// XGetWindowProperty returns format 32 items as an array of long, but format 8
// and 16 items as arrays of char and short, and a client chooses the format of
// its own properties.
inline std::span<const Atom> AtomsFromProperty( Atom type, int format, unsigned long nitems, const unsigned char *data )
{
	if ( type != XA_ATOM || format != 32 || !data )
		return {};
	return { reinterpret_cast<const Atom *>( data ), nitems };
}
}
