#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>

#include "atom_property.hpp"

using gamescope::AtomsFromProperty;

namespace
{
const unsigned char *Bytes( const Atom *atoms )
{
	return reinterpret_cast<const unsigned char *>( atoms );
}
}

TEST_CASE( "An ATOM property of format 32 is read as atoms", "[atom_property]" )
{
	const std::array<Atom, 3> atoms = { 11, 22, 33 };

	const std::span<const Atom> result = AtomsFromProperty( XA_ATOM, 32, atoms.size(), Bytes( atoms.data() ) );

	CHECK( std::ranges::equal( result, atoms ) );
}

TEST_CASE( "An ATOM property of format 8 or 16 yields no atoms", "[atom_property]" )
{
	// Large enough that reading 8 items of format 32 stays inside the array.
	std::array<Atom, 8> storage;
	storage.fill( 0x4141414141414141ul );

	CHECK( AtomsFromProperty( XA_ATOM, 8, 8, Bytes( storage.data() ) ).empty() );
	CHECK( AtomsFromProperty( XA_ATOM, 16, 8, Bytes( storage.data() ) ).empty() );
}

TEST_CASE( "A property of another type yields no atoms", "[atom_property]" )
{
	const std::array<Atom, 3> values = { 11, 22, 33 };

	CHECK( AtomsFromProperty( XA_CARDINAL, 32, values.size(), Bytes( values.data() ) ).empty() );
}

TEST_CASE( "A missing property yields no atoms", "[atom_property]" )
{
	CHECK( AtomsFromProperty( None, 0, 0, nullptr ).empty() );
}
