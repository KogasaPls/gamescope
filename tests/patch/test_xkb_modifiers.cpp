#include <catch2/catch_test_macros.hpp>

#include "xkb_modifier_helpers.hpp"

#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace
{
using gamescope::xkb_modifiers::TranslateIndex;
using gamescope::xkb_modifiers::TranslateMask;

constexpr uint32_t k_uInvalid = 0xffffffffu;

struct FakeKeymap
{
	std::vector<const char *> names;

	const char *Name( uint32_t uIndex ) const
	{
		return uIndex < names.size() ? names[ uIndex ] : nullptr;
	}

	uint32_t Index( const char *pszName ) const
	{
		for ( uint32_t i = 0; i < names.size(); i++ )
		{
			if ( names[ i ] && !strcmp( names[ i ], pszName ) )
				return i;
		}
		return k_uInvalid;
	}
};

uint32_t Translate( uint32_t uMask, const FakeKeymap &source, const FakeKeymap &dest )
{
	return TranslateMask( uMask,
		[&]( uint32_t i ) { return source.Name( i ); },
		[&]( const char *pszName ) { return dest.Index( pszName ); } );
}

const FakeKeymap k_Core{ { "Shift", "Lock", "Control", "Mod1", "Mod2", "Mod3", "Mod4", "Mod5" } };
}

TEST_CASE( "Modifiers at the same index in both keymaps pass through", "[xkb_modifiers]" )
{
	FakeKeymap source = k_Core;
	source.names.push_back( "NumLock" );
	FakeKeymap dest = source;

	REQUIRE( Translate( 0x1ff, source, dest ) == 0x1ff );
	REQUIRE( Translate( 0, source, dest ) == 0 );
}

TEST_CASE( "Modifiers are matched by name, not by index", "[xkb_modifiers]" )
{
	FakeKeymap source = k_Core;
	source.names.push_back( "NumLock" );
	source.names.push_back( "LevelThree" );
	FakeKeymap dest = k_Core;
	dest.names.push_back( "LevelThree" );
	dest.names.push_back( "NumLock" );

	REQUIRE( Translate( 1u << 8, source, dest ) == 1u << 9 );
	REQUIRE( Translate( 1u << 9, source, dest ) == 1u << 8 );
	REQUIRE( Translate( ( 1u << 9 ) | 0x4, source, dest ) == ( ( 1u << 8 ) | 0x4 ) );
}

TEST_CASE( "A modifier the destination lacks is dropped", "[xkb_modifiers]" )
{
	FakeKeymap source = k_Core;
	source.names.push_back( "Hyper" );
	const FakeKeymap &dest = k_Core;

	REQUIRE( Translate( ( 1u << 8 ) | 0x1, source, dest ) == 0x1 );
}

TEST_CASE( "A bit the source does not define is dropped", "[xkb_modifiers]" )
{
	REQUIRE( Translate( 0x80000001u, k_Core, k_Core ) == 0x1 );
}

TEST_CASE( "A destination index past 32 bits is dropped", "[xkb_modifiers]" )
{
	const FakeKeymap source{ { "Shift" } };
	FakeKeymap dest;
	for ( int i = 0; i < 32; i++ )
		dest.names.push_back( "Pad" );
	dest.names.push_back( "Shift" );

	REQUIRE( Translate( 0x1, source, dest ) == 0 );
}

TEST_CASE( "A layout is translated by name within the destination's layouts", "[xkb_modifiers]" )
{
	const FakeKeymap source{ { "English (US)", "Russian" } };
	const FakeKeymap dest{ { "Russian", "English (US)" } };
	const FakeKeymap other{ { "German" } };

	auto translate = [&]( uint32_t uIndex, const FakeKeymap &to )
	{
		return TranslateIndex( uIndex,
			[&]( uint32_t i ) { return source.Name( i ); },
			[&]( const char *pszName ) { return to.Index( pszName ); },
			uint32_t( to.names.size() ) );
	};

	REQUIRE( translate( 0, dest ) == 1u );
	REQUIRE( translate( 1, dest ) == 0u );
	REQUIRE_FALSE( translate( 2, dest ).has_value() );
	REQUIRE_FALSE( translate( 0, other ).has_value() );
}

TEST_CASE( "Queued modifiers keep the host names from before a keymap change", "[xkb_modifiers]" )
{
	using gamescope::xkb_modifiers::KeymapNames;
	auto names = []( const char *layout )
	{
		std::unique_ptr<xkb_context, decltype(&xkb_context_unref)> context{
			xkb_context_new( XKB_CONTEXT_NO_ENVIRONMENT_NAMES ), xkb_context_unref };
		REQUIRE( context );
		xkb_rule_names rules{};
		rules.layout = layout;
		std::unique_ptr<xkb_keymap, decltype(&xkb_keymap_unref)> keymap{
			xkb_keymap_new_from_names( context.get(), &rules, XKB_KEYMAP_COMPILE_NO_FLAGS ), xkb_keymap_unref };
		REQUIRE( keymap );
		return std::make_shared<const KeymapNames>( keymap.get() );
	};

	auto host = names( "us,de" );
	auto queued = [host] { return host; };
	host = names( "de,us" );
	auto previous = queued();
	REQUIRE( previous->Modifier( 0 ) );
	REQUIRE( std::string_view( previous->Modifier( 0 ) ) == XKB_MOD_NAME_SHIFT );
	REQUIRE( previous->Modifier( XKB_MOD_INVALID ) == nullptr );
	REQUIRE( previous->Layout( 2 ) == nullptr );
	REQUIRE( previous->Layout( 0 ) );
	REQUIRE( host->Layout( 0 ) );
	REQUIRE( host->Layout( 1 ) );
	REQUIRE( std::string_view( previous->Layout( 0 ) ) == host->Layout( 1 ) );
	REQUIRE( std::string_view( previous->Layout( 0 ) ) != host->Layout( 0 ) );
}
