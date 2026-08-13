#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <xkbcommon/xkbcommon.h>

namespace gamescope::xkb_modifiers
{
// An input event can outlive the host keymap that produced it. Copy just the
// names on keymap changes so XKB objects stay on their respective threads.
class KeymapNames
{
public:
	explicit KeymapNames( xkb_keymap *pKeymap )
		: m_modifiers( xkb_keymap_num_mods( pKeymap ) )
		, m_layouts( xkb_keymap_num_layouts( pKeymap ) )
	{
		for ( uint32_t i = 0; i < m_modifiers.size(); ++i )
			if ( const char *name = xkb_keymap_mod_get_name( pKeymap, i ) )
				m_modifiers[i] = name;
		for ( uint32_t i = 0; i < m_layouts.size(); ++i )
			if ( const char *name = xkb_keymap_layout_get_name( pKeymap, i ) )
				m_layouts[i] = name;
	}

	const char *Modifier( uint32_t i ) const { return Name( m_modifiers, i ); }
	const char *Layout( uint32_t i ) const { return Name( m_layouts, i ); }

private:
	using Names = std::vector<std::optional<std::string>>;
	static const char *Name( const Names &names, uint32_t i )
	{
		return i < names.size() && names[i] ? names[i]->c_str() : nullptr;
	}
	Names m_modifiers;
	Names m_layouts;
};

// Modifier and layout indices are private to a keymap, so state carries over
// to another keymap only through the names behind them. fnSourceName returns
// nullptr for an index the source does not define, and fnDestIndex returns an
// index at or above uDestCount for a name the destination lacks.
template <typename SourceName, typename DestIndex>
inline std::optional<uint32_t> TranslateIndex( uint32_t uIndex, SourceName &&fnSourceName, DestIndex &&fnDestIndex, uint32_t uDestCount )
{
	const char *pszName = fnSourceName( uIndex );
	if ( !pszName )
		return std::nullopt;

	const uint32_t uDest = fnDestIndex( pszName );
	if ( uDest >= uDestCount )
		return std::nullopt;

	return uDest;
}

// A modifier the destination lacks is dropped from the mask.
template <typename SourceName, typename DestIndex>
inline uint32_t TranslateMask( uint32_t uMask, SourceName &&fnSourceName, DestIndex &&fnDestIndex )
{
	uint32_t uResult = 0;
	for ( uint32_t i = 0; i < 32; i++ )
	{
		if ( !( uMask & ( 1u << i ) ) )
			continue;

		if ( std::optional<uint32_t> oDest = TranslateIndex( i, fnSourceName, fnDestIndex, 32 ) )
			uResult |= 1u << *oDest;
	}
	return uResult;
}
}
