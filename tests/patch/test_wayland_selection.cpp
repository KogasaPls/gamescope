#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

#include "wayland_selection_helpers.hpp"

namespace
{
using gamescope::wayland_selection::FirstSupportedMimeType;

constexpr std::array<const char *, 3> k_Supported = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain" };
}

TEST_CASE( "Only the latest selection reaches the compositor", "[wayland_selection]" )
{
	using gamescope::wayland_selection::SelectionTransfer;
	using Source = SelectionTransfer::Source;
	SelectionTransfer clipboard, primary;
	const auto host = clipboard.Begin();
	clipboard.Post( host, Source::Host, "old", "STRING" );
	primary.Post( primary.Begin(), Source::Host, "primary", "TEXT" );

	SECTION( "a nested acquisition invalidates an already completed host read before its own bytes arrive" )
	{
		clipboard.Begin();
		REQUIRE_FALSE( clipboard.Take() );
	}
	SECTION( "a delayed reply cannot displace a completed native copy" )
	{
		const auto native = clipboard.Begin();
		clipboard.Post( native, Source::Wayland, "new" );
		clipboard.Post( host, Source::Host, "stale", "STRING" );
		REQUIRE_FALSE( clipboard.DiscardHost() );
		auto copy = clipboard.Take();
		REQUIRE( copy );
		REQUIRE( copy->source == Source::Wayland );
		REQUIRE( copy->contents == "new" );
		REQUIRE( copy->mimeType == gamescope::wayland_selection::k_szUtf8MimeType );
	}
	SECTION( "an unfocused host replacement only revokes a host import" )
	{
		REQUIRE( clipboard.DiscardHost() );
		REQUIRE_FALSE( clipboard.Take() );
		const auto nested = clipboard.Begin();
		REQUIRE_FALSE( clipboard.DiscardHost() );
		REQUIRE( clipboard.Current( nested ) );
	}
	SECTION( "a clear immediately followed by a stalled host read still releases the old mirrors" )
	{
		clipboard.Post( clipboard.Begin(), Source::Host, {}, {} );
		REQUIRE( clipboard.DiscardHost() );
		clipboard.Begin();
		REQUIRE_FALSE( clipboard.Take() );
	}
	SECTION( "a cancelled host completion cannot release a newer nested copy" )
	{
		clipboard.Begin();
		REQUIRE_FALSE( clipboard.DiscardHost() );
	}
	SECTION( "a host clear is a delivery, even without bytes" )
	{
		clipboard.Post( clipboard.Begin(), Source::Host, {}, {} );
		auto clear = clipboard.Take();
		REQUIRE( clear );
		REQUIRE( clear->source == Source::Host );
		REQUIRE( clear->contents.empty() );
	}
	SECTION( "a newer SDL copy supersedes a pending native copy" )
	{
		clipboard.Post( clipboard.Begin(), Source::Wayland, "nested" );
		clipboard.Post( clipboard.Begin(), Source::SDL, "external" );
		auto copy = clipboard.Take();
		REQUIRE( copy );
		REQUIRE( copy->source == Source::SDL );
		REQUIRE( copy->contents == "external" );
	}
	REQUIRE_FALSE( clipboard.Take() );
	auto other = primary.Take();
	REQUIRE( other );
	REQUIRE( other->contents == "primary" );
	REQUIRE( other->mimeType == "TEXT" );
	REQUIRE_FALSE( primary.Take() );
}

TEST_CASE( "An SDL event samples both selections but only changes one generation", "[wayland_selection]" )
{
	using namespace gamescope::wayland_selection;
	SelectionTransfer clipboard, primary;
	SDLSelection lastClipboard, lastPrimary;
	const auto copy = clipboard.Begin();
	auto sample = []( SDLSelection &last, SelectionTransfer &transfer, const char *text )
	{
		const auto previous = transfer.Generation();
		if ( last.Update( text, previous ) && transfer.BeginIfCurrent( previous ) )
			transfer.Post( previous + 1, SelectionTransfer::Source::SDL, text );
	};
	sample( lastClipboard, clipboard, "preloaded" );
	sample( lastPrimary, primary, "highlight" );
	REQUIRE( clipboard.Current( copy ) );
	REQUIRE_FALSE( clipboard.Take() );
	auto first = primary.Take();
	REQUIRE( first );
	REQUIRE( first->contents == "highlight" );

	const auto selection = primary.Begin();
	sample( lastClipboard, clipboard, "paste" );
	sample( lastPrimary, primary, "highlight" );
	REQUIRE( primary.Current( selection ) );
	auto second = clipboard.Take();
	REQUIRE( second );
	REQUIRE( second->contents == "paste" );
	REQUIRE( lastPrimary.Update( "", selection ) );
	REQUIRE_FALSE( lastPrimary.Update( "", selection ) );
	REQUIRE_FALSE( lastClipboard.Update( nullptr, clipboard.Generation() ) );

	// SDL echoes our own publication. The next real host change may
	// happen to restore the previous host's exact text.
	lastClipboard.Update( "published", clipboard.Begin() );
	sample( lastClipboard, clipboard, "published" );
	REQUIRE_FALSE( clipboard.Take() );
	sample( lastClipboard, clipboard, "paste" );
	REQUIRE( clipboard.Take() );
}

TEST_CASE( "A blocked SDL read and a queued nested write respect acquisition order", "[wayland_selection]" )
{
	using namespace gamescope::wayland_selection;
	SelectionTransfer clipboard;
	SDLSelection last;
	REQUIRE_FALSE( last.Update( "", 0 ) );
	SECTION( "the host change supersedes an older write before the SDL queue drains" )
	{
		const auto queued = clipboard.Begin();
		const auto previous = clipboard.Generation();
		REQUIRE( last.Update( "host", previous ) );
		REQUIRE( clipboard.BeginIfCurrent( previous ) );
		REQUIRE_FALSE( clipboard.Current( queued ) );
		REQUIRE( clipboard.Current( previous + 1 ) );
	}
	SECTION( "a new nested acquisition during the host read wins" )
	{
		const auto previous = clipboard.Generation();
		const auto queued = clipboard.Begin();
		REQUIRE( last.Update( "host", previous ) );
		REQUIRE_FALSE( clipboard.BeginIfCurrent( previous ) );
		REQUIRE( clipboard.Current( queued ) );
	}
}

TEST_CASE( "The newest selection waits for focus and releases the previous host offer", "[wayland_selection]" )
{
	using Pending = gamescope::wayland_selection::PendingSelection<std::shared_ptr<int>>;
	Pending pending;
	auto contents = std::make_shared<std::string>( "nested copy" );
	auto lifetime = std::make_shared<int>( 0 );
	auto hostOffer = [&] { return std::make_unique<std::shared_ptr<int>>( lifetime ); };

	pending.NestedCopy( contents );
	REQUIRE_FALSE( pending.HostChanged( hostOffer(), true ) );
	REQUIRE( std::get<Pending::Contents>( pending.Take() ) == contents );
	REQUIRE( lifetime.use_count() == 1 );

	REQUIRE( pending.HostChanged( hostOffer(), false ) );
	REQUIRE( lifetime.use_count() == 2 );
	SECTION( "a nested copy replaces an unread host offer" )
	{
		pending.NestedCopy( contents );
		REQUIRE( std::get<Pending::Contents>( pending.Take() ) == contents );
	}
	SECTION( "even an ignored host event retires the old offer" )
	{
		REQUIRE_FALSE( pending.HostChanged( hostOffer(), true ) );
	}
	SECTION( "a refused nested conversion leaves an independent host offer pending" )
	{
		pending.RevokeNestedCopy();
		REQUIRE( *std::get<Pending::HostOffer>( pending.Take() ) == lifetime );
	}
	SECTION( "a null host offer remains a pending clear until focus" )
	{
		REQUIRE( pending.HostChanged( nullptr, false ) );
		REQUIRE( std::get<Pending::HostOffer>( pending.Take() ) == nullptr );
	}
	REQUIRE( lifetime.use_count() == 1 );
	REQUIRE( std::holds_alternative<std::monostate>( pending.Take() ) );
}

TEST_CASE( "The first supported type follows our preference order, not the offer's", "[wayland_selection]" )
{
	const char *pMatch = FirstSupportedMimeType( k_Supported, { "text/plain", "image/png", "UTF8_STRING" } );
	REQUIRE( pMatch == k_Supported[1] );

	REQUIRE( FirstSupportedMimeType( k_Supported, { "text/plain;charset=utf-8" } ) == k_Supported[0] );
	REQUIRE( FirstSupportedMimeType( k_Supported, { "image/png", "text/html" } ) == nullptr );
	REQUIRE( FirstSupportedMimeType( k_Supported, {} ) == nullptr );

	REQUIRE( FirstSupportedMimeType( k_Supported, { "application/octet-stream", "text/plain" } ) == k_Supported[2] );
}

TEST_CASE( "TARGETS lists our types the host offers plus the text targets we serve", "[wayland_selection]" )
{
	using gamescope::wayland_selection::TargetsForOffer;
	using gamescope::wayland_selection::k_SupportedMimeTypes;
	using gamescope::wayland_selection::k_uMimeTypeUtf8String;
	using gamescope::wayland_selection::k_uMimeTypeString;
	using gamescope::wayland_selection::k_uMimeTypeText;

	const std::vector<size_t> targets = TargetsForOffer( { "TEXT", "image/png", "UTF8_STRING" } );
	REQUIRE( targets == std::vector<size_t>{ k_uMimeTypeUtf8String, k_uMimeTypeString, k_uMimeTypeText } );
	REQUIRE( std::string( k_SupportedMimeTypes[ targets[0] ] ) == "UTF8_STRING" );

	// A conversion to any of these is served from a text/plain;charset=utf-8
	// offer, so a toolkit picking strictly from TARGETS has something to pick.
	REQUIRE( TargetsForOffer( { "text/plain;charset=utf-8" } ) ==
		std::vector<size_t>{ 0, k_uMimeTypeUtf8String, k_uMimeTypeString, k_uMimeTypeText } );

	REQUIRE( TargetsForOffer( { "image/png" } ).empty() );
	REQUIRE( TargetsForOffer( {} ).empty() );
}

TEST_CASE( "An untyped text target falls back to the host's best text offer", "[wayland_selection]" )
{
	using gamescope::wayland_selection::MimeTypeForTarget;
	using gamescope::wayland_selection::k_SupportedMimeTypes;

	const std::vector<std::string> utf8Only = { "text/plain;charset=utf-8" };

	REQUIRE( MimeTypeForTarget( "STRING", utf8Only ) == k_SupportedMimeTypes[0] );
	REQUIRE( MimeTypeForTarget( "TEXT", utf8Only ) == k_SupportedMimeTypes[0] );
	REQUIRE( MimeTypeForTarget( "UTF8_STRING", utf8Only ) == k_SupportedMimeTypes[0] );
	REQUIRE( MimeTypeForTarget( "text/plain", utf8Only ) == k_SupportedMimeTypes[0] );
}

TEST_CASE( "A target the host offers by name is asked for by that name", "[wayland_selection]" )
{
	using gamescope::wayland_selection::MimeTypeForTarget;
	using gamescope::wayland_selection::k_SupportedMimeTypes;

	const std::vector<std::string> both = { "text/plain;charset=utf-8", "STRING" };

	REQUIRE( MimeTypeForTarget( "STRING", both ) == k_SupportedMimeTypes[3] );
	REQUIRE( MimeTypeForTarget( "text/plain;charset=utf-8", both ) == k_SupportedMimeTypes[0] );
}

TEST_CASE( "A non-text target and an offer with no text are not served", "[wayland_selection]" )
{
	using gamescope::wayland_selection::MimeTypeForTarget;

	REQUIRE( MimeTypeForTarget( "image/png", { "image/png" } ) == nullptr );
	// We have no compound text encoder, so we do not claim to serve one.
	REQUIRE( MimeTypeForTarget( "COMPOUND_TEXT", { "text/plain;charset=utf-8" } ) == nullptr );
	REQUIRE( MimeTypeForTarget( "TARGETS", { "text/plain" } ) == nullptr );
	REQUIRE( MimeTypeForTarget( nullptr, { "text/plain" } ) == nullptr );
	REQUIRE( MimeTypeForTarget( "STRING", { "image/png" } ) == nullptr );
	REQUIRE( MimeTypeForTarget( "STRING", {} ) == nullptr );
}

TEST_CASE( "An offer with no UTF-8 type neither advertises nor serves UTF8_STRING", "[wayland_selection]" )
{
	using gamescope::wayland_selection::MimeTypeForTarget;
	using gamescope::wayland_selection::TargetsForOffer;
	using gamescope::wayland_selection::k_SupportedMimeTypes;
	using gamescope::wayland_selection::k_uMimeTypeString;
	using gamescope::wayland_selection::k_uMimeTypeText;

	const std::vector<std::string> latin1Only = { "STRING" };

	REQUIRE( TargetsForOffer( latin1Only ) == std::vector<size_t>{ k_uMimeTypeString, k_uMimeTypeText } );
	REQUIRE( MimeTypeForTarget( "UTF8_STRING", latin1Only ) == nullptr );
	REQUIRE( MimeTypeForTarget( "text/plain;charset=utf-8", latin1Only ) == nullptr );
	REQUIRE( MimeTypeForTarget( "TEXT", latin1Only ) == k_SupportedMimeTypes[k_uMimeTypeString] );

	// text/plain leaves the encoding to the sender, so it cannot answer a
	// target that names UTF-8 either.
	const std::vector<std::string> plainOnly = { "text/plain" };

	REQUIRE( TargetsForOffer( plainOnly ) == std::vector<size_t>{ 2, k_uMimeTypeString, k_uMimeTypeText } );
	REQUIRE( MimeTypeForTarget( "UTF8_STRING", plainOnly ) == nullptr );
	REQUIRE( MimeTypeForTarget( "STRING", plainOnly ) == k_SupportedMimeTypes[2] );
}

TEST_CASE( "ASCII is the subset both encodings agree on", "[wayland_selection]" )
{
	using gamescope::wayland_selection::IsAsciiOnly;

	REQUIRE( IsAsciiOnly( "" ) );
	REQUIRE( IsAsciiOnly( "plain text\n" ) );
	REQUIRE( !IsAsciiOnly( "caf\xc3\xa9" ) );
	REQUIRE( !IsAsciiOnly( std::string( 1, char( 0x80 ) ) ) );
}

TEST_CASE( "Only the UTF-8 MIME types are typed UTF8_STRING", "[wayland_selection]" )
{
	using gamescope::wayland_selection::IsUtf8MimeType;

	REQUIRE( IsUtf8MimeType( "text/plain;charset=utf-8" ) );
	REQUIRE( IsUtf8MimeType( "UTF8_STRING" ) );

	// STRING is ISO 8859-1, and TEXT leaves the encoding to the owner.
	REQUIRE( !IsUtf8MimeType( "STRING" ) );
	REQUIRE( !IsUtf8MimeType( "TEXT" ) );
	REQUIRE( !IsUtf8MimeType( "text/plain" ) );
	REQUIRE( !IsUtf8MimeType( "" ) );
}

TEST_CASE( "Native clipboard offers match the host encoding or the ASCII subset", "[wayland_selection]" )
{
	using gamescope::wayland_selection::NestedClipboardMimeTypes;
	const std::vector<std::string_view> all = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING" };
	const std::vector<std::string_view> legacy = { "text/plain", "TEXT", "STRING" };
	for ( std::string_view mime : { "text/plain", "TEXT", "STRING" } )
	{
		REQUIRE( std::ranges::equal( NestedClipboardMimeTypes( mime, "plain ASCII" ), all ) );
		REQUIRE( std::ranges::equal( NestedClipboardMimeTypes( mime, "caf\xe9" ), legacy ) );
		REQUIRE( std::ranges::equal( NestedClipboardMimeTypes( mime, "café" ), legacy ) );
	}
	for ( std::string_view mime : { "text/plain;charset=utf-8", "UTF8_STRING" } )
		REQUIRE( std::ranges::equal( NestedClipboardMimeTypes( mime, "café" ), all ) );
}

TEST_CASE( "The property type follows the bytes, with ASCII under STRING or TEXT typed STRING", "[wayland_selection]" )
{
	using gamescope::wayland_selection::SelectionPropertyIsUtf8;

	REQUIRE_FALSE( SelectionPropertyIsUtf8( true, "text/plain;charset=utf-8", "plain ascii" ) );
	REQUIRE( SelectionPropertyIsUtf8( false, "text/plain;charset=utf-8", "plain ascii" ) );
	REQUIRE( SelectionPropertyIsUtf8( true, "text/plain;charset=utf-8", "caf\xc3\xa9" ) );
	REQUIRE_FALSE( SelectionPropertyIsUtf8( false, "text/plain", "anything" ) );
}

TEST_CASE( "Outbound Wayland targets match the encoding of the current copy", "[wayland_selection]" )
{
	using namespace gamescope::wayland_selection;
	for ( std::string_view bytes : { "cafe", "café" } )
	{
		const auto offers = OutboundMimeTypes( bytes );
		for ( auto name : k_SupportedMimeTypes )
		{
			const bool expected = bytes == "cafe" || ( std::string_view( name ) != "STRING" && std::string_view( name ) != "TEXT" );
			REQUIRE( ( std::find( offers.begin(), offers.end(), name ) != offers.end() ) == expected );
			REQUIRE( CanSendUtf8( name, bytes ) == expected );
		}
		REQUIRE_FALSE( CanSendUtf8( "image/png", bytes ) );
	}
}
