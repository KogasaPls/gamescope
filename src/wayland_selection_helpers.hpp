#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace gamescope::wayland_selection
{
// A moved-from short string can retain text past its new length.
// Reach the entire allocation before erasing the previous selection.
inline void ScrubSelectionBytes( std::string &text )
{
	text.resize( text.capacity(), '\0' );
	explicit_bzero( text.data(), text.size() );
	text.clear();
}

// One change waits for host keyboard focus. A null host offer is a change
// too: the host cleared the selection while focus was elsewhere.
template<typename Offer>
class PendingSelection
{
public:
	using Contents = std::shared_ptr<std::string>;
	using HostOffer = std::unique_ptr<Offer>;
	using Value = std::variant<std::monostate, Contents, HostOffer>;

	void NestedCopy( Contents contents ) { m_Value = std::move( contents ); }
	void RevokeNestedCopy()
	{
		if ( std::holds_alternative<Contents>( m_Value ) )
			Clear();
	}

	bool HostChanged( HostOffer offer, bool bOwnEvent )
	{
		if ( bOwnEvent )
		{
			// Every host event ends the previous offer's lifetime. An
			// echo of our source can arrive while a newer nested copy waits.
			if ( std::holds_alternative<HostOffer>( m_Value ) )
				Clear();
			return false;
		}
		m_Value = std::move( offer );
		return true;
	}

	void Clear() { m_Value = {}; }
	Value Take() { return std::exchange( m_Value, {} ); }

private:
	Value m_Value;
};

inline constexpr const char *k_szUtf8MimeType = "text/plain;charset=utf-8";

// SDL_CLIPBOARDUPDATE covers both selections. An unchanged sample of
// the other selection must not cancel a nested conversion in progress.
class SDLSelection
{
public:
	~SDLSelection() { ScrubSelectionBytes( m_text ); }
	bool Update( const char *text, uint64_t generation )
	{
		if ( !text )
			return false;
		// A first sample could predate an in-flight nested copy. Use it
		// as a baseline without reading either selection at startup.
		const bool first = !std::exchange( m_seen, true );
		if ( m_text == text )
			return false;
		ScrubSelectionBytes( m_text );
		m_text = text;
		return !first || generation == 0;
	}

private:
	bool m_seen = false;
	std::string m_text;
};

// One slot per selection. The command thread posts completed reads and
// steamcompmgr takes them. SDL can also start an acquisition on its event thread.
class SelectionTransfer
{
public:
	enum class Source { Host, Wayland, SDL };
	struct Update
	{
		uint64_t generation;
		Source source;
		std::string contents;
		std::string mimeType;

		~Update() { ScrubSelectionBytes( contents ); }
	};

	uint64_t Begin() { return ++m_generation; }
	uint64_t Generation() const { return m_generation; }
	bool Current( uint64_t generation ) const { return generation == m_generation; }

	// SDL only identifies a change after a potentially blocking read.
	// Another client can take ownership while SDL waits for the bytes.
	bool BeginIfCurrent( uint64_t previous )
	{
		return m_generation.compare_exchange_strong( previous, previous + 1 );
	}

	// Only the command thread produces updates, including SDL imports.
	void Post( uint64_t generation, Source source, std::string contents, std::string mimeType = k_szUtf8MimeType )
	{
		if ( Current( generation ) )
			m_pending = std::make_shared<Update>( generation, source, std::move( contents ), std::move( mimeType ) );
	}

	// Called while steamcompmgr waits for the pipe handoff. A completed
	// host import, even a clear, already superseded the old X mirrors.
	// Tell steamcompmgr to release them before the next read finishes.
	bool DiscardHost()
	{
		auto pending = m_pending.load();
		if ( !pending || pending->source != Source::Host )
			return false;
		m_pending = nullptr;
		return Current( pending->generation );
	}

	std::shared_ptr<Update> Take()
	{
		if ( !m_pending.load() )
			return {};
		// X or a native client can take ownership after EOF, before this wake.
		auto update = m_pending.exchange( nullptr );
		return update && Current( update->generation ) ? update : nullptr;
	}

private:
	std::atomic<uint64_t> m_generation{ 0 };
	std::atomic<std::shared_ptr<Update>> m_pending;
};

// MIME types we advertise and accept, in order of preference.
inline constexpr std::array<const char *, 5> k_SupportedMimeTypes = {
	k_szUtf8MimeType, "UTF8_STRING", "text/plain", "STRING", "TEXT"
};

// X selection targets that name a text conversion without naming an encoding.
// UTF8_STRING is not among them: it names UTF-8, so bytes of any other type
// must not be served under it. COMPOUND_TEXT is not either: we have no
// compound text encoder.
inline constexpr std::array<const char *, 2> k_UntypedTextTargets = {
	"TEXT", "STRING"
};

inline constexpr size_t IndexOfMimeType( std::string_view name )
{
	for ( size_t i = 0; i < k_SupportedMimeTypes.size(); i++ )
	{
		if ( std::string_view( k_SupportedMimeTypes[i] ) == name )
			return i;
	}

	return k_SupportedMimeTypes.size();
}

inline constexpr size_t k_uMimeTypeUtf8String = IndexOfMimeType( "UTF8_STRING" );
inline constexpr size_t k_uMimeTypeString = IndexOfMimeType( "STRING" );
inline constexpr size_t k_uMimeTypeText = IndexOfMimeType( "TEXT" );

inline constexpr size_t k_uMimeTypeUtf8Text = IndexOfMimeType( k_szUtf8MimeType );

static_assert( k_uMimeTypeUtf8String < k_SupportedMimeTypes.size() );
static_assert( k_uMimeTypeString < k_SupportedMimeTypes.size() );
static_assert( k_uMimeTypeText < k_SupportedMimeTypes.size() );
static_assert( k_uMimeTypeUtf8Text < k_SupportedMimeTypes.size() );

// The types whose bytes are UTF-8, in preference order.
inline constexpr std::array<const char *, 2> k_Utf8MimeTypes = {
	k_SupportedMimeTypes[k_uMimeTypeUtf8Text], k_SupportedMimeTypes[k_uMimeTypeUtf8String]
};

// Whether pszTarget names one of the MIME types we serve, so bytes we already
// hold can answer a conversion to it.
inline bool IsSupportedMimeType( const char *pszTarget )
{
	if ( !pszTarget )
		return false;

	return std::any_of( k_SupportedMimeTypes.begin(), k_SupportedMimeTypes.end(),
		[ pszTarget ]( const char *pszName ) { return !strcmp( pszName, pszTarget ); } );
}

// ASCII is the subset UTF-8 and ISO 8859-1 agree on, so bytes that stay inside
// it can be served under either name.
inline bool IsAsciiOnly( std::string_view data )
{
	return std::all_of( data.begin(), data.end(),
		[]( char ch ) { return static_cast<unsigned char>( ch ) < 0x80; } );
}

// A source publishes UTF-8 bytes. Only ASCII is also valid under the legacy
// X text targets without conversion.
inline std::span<const char *const> OutboundMimeTypes( std::string_view bytes )
{
	return std::span( k_SupportedMimeTypes ).first( IsAsciiOnly( bytes ) ? k_SupportedMimeTypes.size() : k_uMimeTypeString );
}

inline bool CanSendUtf8( std::string_view target, std::string_view bytes )
{
	const size_t index = IndexOfMimeType( target );
	return index < k_uMimeTypeString || ( index < k_SupportedMimeTypes.size() && IsAsciiOnly( bytes ) );
}

// Whether bytes of this MIME type are UTF-8. ICCCM defines STRING as ISO
// 8859-1, so UTF-8 answered under any target must be typed UTF8_STRING or a
// non-ASCII paste is mangled.
inline bool IsUtf8MimeType( std::string_view name )
{
	return name == k_szUtf8MimeType || name == "UTF8_STRING";
}

// Upstream's order for seat clipboard offers and for reading nested clients.
inline constexpr std::array<const char *, 5> k_NestedClipboardMimeTypes = {
	k_szUtf8MimeType, "UTF8_STRING", "text/plain", "TEXT", "STRING"
};

inline std::span<const char *const> NestedClipboardMimeTypes( std::string_view mimeType, std::string_view bytes )
{
	const std::span<const char *const> types = k_NestedClipboardMimeTypes;
	return IsUtf8MimeType( mimeType ) || IsAsciiOnly( bytes ) ? types : types.subspan( k_Utf8MimeTypes.size() );
}

// ICCCM: the property type names the encoding of the bytes, not the target that
// was asked for. STRING is ISO 8859-1, which ASCII is a subset of, so a requestor
// that asked for STRING or TEXT and discards any other type is still served when
// the bytes stay inside it.
inline bool SelectionPropertyIsUtf8( bool bAsciiFriendlyTarget, std::string_view sMimeType, std::string_view sData )
{
	if ( bAsciiFriendlyTarget && IsAsciiOnly( sData ) )
		return false;

	return IsUtf8MimeType( sMimeType );
}

// The first of our types the offer carries, in our preference order, or
// nullptr. The returned pointer is the entry of `supported`.
inline const char *FirstSupportedMimeType( std::span<const char *const> supported, const std::vector<std::string> &offered )
{
	for ( const char *pMimeType : supported )
	{
		if ( std::find( offered.begin(), offered.end(), pMimeType ) != offered.end() )
			return pMimeType;
	}

	return nullptr;
}

// The selection targets to answer TARGETS with, as indices into
// k_SupportedMimeTypes in our preference order: every one of our types the
// host actually offers, plus the untyped text targets, which any text offer
// serves, plus UTF8_STRING when one of the offered types is UTF-8. The caller adds TARGETS and TIMESTAMP, which are not MIME types.
// MULTIPLE is not served and so is not listed.
inline std::vector<size_t> TargetsForOffer( const std::vector<std::string> &offered )
{
	std::array<bool, k_SupportedMimeTypes.size()> advertised = {};

	for ( size_t i = 0; i < k_SupportedMimeTypes.size(); i++ )
		advertised[i] = std::find( offered.begin(), offered.end(), k_SupportedMimeTypes[i] ) != offered.end();

	if ( std::find( advertised.begin(), advertised.end(), true ) != advertised.end() )
	{
		advertised[k_uMimeTypeString] = true;
		advertised[k_uMimeTypeText] = true;
	}

	if ( advertised[k_uMimeTypeUtf8Text] )
		advertised[k_uMimeTypeUtf8String] = true;

	std::vector<size_t> targets;
	for ( size_t i = 0; i < advertised.size(); i++ )
	{
		if ( advertised[i] )
			targets.push_back( i );
	}

	return targets;
}

// The offered MIME type that answers a conversion to pszTarget, or nullptr
// when we serve nothing for it. An untyped text target resolves to the best
// text type offered, so bytes held as text/plain;charset=utf-8 still serve a
// Wine or Xt client asking for STRING.
inline const char *MimeTypeForTarget( const char *pszTarget, const std::vector<std::string> &offered )
{
	if ( !pszTarget )
		return nullptr;

	auto fnNamed = [ pszTarget ]( const char *pszName ) { return !strcmp( pszName, pszTarget ); };

	for ( const char *pMimeType : k_SupportedMimeTypes )
	{
		if ( fnNamed( pMimeType ) && std::find( offered.begin(), offered.end(), pMimeType ) != offered.end() )
			return pMimeType;
	}

	// A target that names UTF-8 is served only by a type that is UTF-8.
	if ( IsUtf8MimeType( pszTarget ) )
		return FirstSupportedMimeType( k_Utf8MimeTypes, offered );

	const bool bTextTarget =
		std::any_of( k_UntypedTextTargets.begin(), k_UntypedTextTargets.end(), fnNamed ) ||
		IsSupportedMimeType( pszTarget );

	if ( !bTextTarget )
		return nullptr;

	return FirstSupportedMimeType( k_SupportedMimeTypes, offered );
}
}
