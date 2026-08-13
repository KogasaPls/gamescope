#include <catch2/catch_test_macros.hpp>
#include "wayland_selection_pipes.hpp"

#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <string_view>
#include <sys/mman.h>

namespace
{
using gamescope::wayland_selection::SelectionPipes;

struct TransferFixture
{
	std::unique_ptr<wl_event_loop, decltype( &wl_event_loop_destroy )> loop{ wl_event_loop_create(), wl_event_loop_destroy };
	SelectionPipes pipes;
	std::optional<std::string> received;
	uint64_t generation = 0;
	bool failed = false;

	TransferFixture()
	{
		REQUIRE( loop );
		pipes.Attach( loop.get() );
	}

	void Dispatch() { REQUIRE( wl_event_loop_dispatch( loop.get(), 0 ) == 0 ); }

	int ReadClipboard()
	{
		int fds[2];
		REQUIRE( pipe2( fds, O_NONBLOCK | O_CLOEXEC ) == 0 );
		REQUIRE( pipes.WatchRead( GAMESCOPE_SELECTION_CLIPBOARD, fds[0], [this, start = ++generation] { return generation == start; },
			[this]( std::string *text )
			{
				if ( text )
					received = std::move( *text );
				else
					failed = true;
			} ) );
		return fds[1];
	}
};
}

TEST_CASE_METHOD( TransferFixture, "Host reads publish only the current transfer at EOF", "[wayland_selection]" )
{
	int sender = ReadClipboard();
	REQUIRE( write( sender, "old", 3 ) == 3 );
	Dispatch();
	REQUIRE_FALSE( received );
	close( sender );

	SECTION( "an unread EOF cannot replace the new offer" )
	{
		int replacement = ReadClipboard();
		REQUIRE( write( replacement, "new", 3 ) == 3 );
		close( replacement );
		Dispatch();
		REQUIRE_FALSE( received );
		Dispatch();
		REQUIRE( received == "new" );
	}
	SECTION( "a native acquisition invalidates host EOF before the new bytes arrive" )
	{
		++generation;
		Dispatch();
		REQUIRE_FALSE( received );
	}
	SECTION( "a host clear cancels a pending EOF" )
	{
		pipes.CancelRead( GAMESCOPE_SELECTION_CLIPBOARD );
		Dispatch();
		REQUIRE_FALSE( received );
	}
	REQUIRE_FALSE( failed );
}

TEST_CASE_METHOD( TransferFixture, "Incoming selection size is bounded across dispatches", "[wayland_selection]" )
{
	int sender = ReadClipboard();
	const std::string chunk( 4096, 'x' );
	for ( size_t n = 0; n < SelectionPipes::MaxBytes; n += chunk.size() )
	{
		REQUIRE( write( sender, chunk.data(), chunk.size() ) == ssize_t( chunk.size() ) );
		Dispatch();
	}
	REQUIRE_FALSE( failed );
	SECTION( "exactly the limit" )
	{
		close( sender );
		Dispatch();
		REQUIRE( received );
		REQUIRE( received->size() == SelectionPipes::MaxBytes );
	}
	SECTION( "one byte over" )
	{
		REQUIRE( write( sender, "x", 1 ) == 1 );
		close( sender );
		Dispatch();
		REQUIRE( failed );
		REQUIRE_FALSE( received );
	}
}

TEST_CASE_METHOD( TransferFixture, "Outbound text survives host source replacement and partial writes", "[wayland_selection]" )
{
	int fds[2];
	REQUIRE( pipe2( fds, O_NONBLOCK | O_CLOEXEC ) == 0 );
	const int capacity = fcntl( fds[1], F_SETPIPE_SZ, 4096 );
	REQUIRE( capacity > 0 );
	// A host is allowed to hand us a blocking descriptor.
	REQUIRE( fcntl( fds[1], F_SETFL, 0 ) == 0 );
	auto contents = std::make_shared<std::string>( 2 * capacity + 1, 'a' );
	REQUIRE( pipes.WatchWrite( fds[1], contents ) );
	contents = std::make_shared<std::string>( "replacement" );
	std::string output;
	std::vector<char> chunk( capacity );
	for ( int step = 0; step < 8; ++step )
	{
		Dispatch();
		ssize_t count = read( fds[0], chunk.data(), chunk.size() );
		REQUIRE( count >= 0 );
		if ( !count )
			break;
		output.append( chunk.data(), size_t( count ) );
	}
	REQUIRE( output == std::string( 2 * capacity + 1, 'a' ) );
	char byte;
	REQUIRE( read( fds[0], &byte, 1 ) == 0 );
	close( fds[0] );
}

TEST_CASE_METHOD( TransferFixture, "Host paste to a regular file needs no event source", "[wayland_selection]" )
{
	const int fd = memfd_create( "selection", MFD_CLOEXEC );
	REQUIRE( fd >= 0 );
	int writer = dup( fd );
	REQUIRE( writer >= 0 );
	REQUIRE( pipes.WatchWrite( writer, std::make_shared<std::string>( "copy" ) ) );
	REQUIRE( fcntl( writer, F_GETFD ) == -1 );
	REQUIRE( errno == EBADF );
	char text[4];
	REQUIRE( pread( fd, text, sizeof( text ), 0 ) == sizeof( text ) );
	REQUIRE( std::string_view( text, sizeof( text ) ) == "copy" );
	close( fd );
}

TEST_CASE_METHOD( TransferFixture, "Shutdown closes every pending selection pipe", "[wayland_selection]" )
{
	const int sender = ReadClipboard();
	std::vector<int> readers;
	const long page = sysconf( _SC_PAGESIZE );
	REQUIRE( page > 0 );
	for ( size_t i = 0; i <= SelectionPipes::MaxWrites; ++i )
	{
		int fds[2];
		REQUIRE( pipe2( fds, O_NONBLOCK | O_CLOEXEC ) == 0 );
		REQUIRE( fcntl( fds[1], F_SETPIPE_SZ, int( page ) ) == page );
		const bool accepted = pipes.WatchWrite( fds[1], std::make_shared<std::string>( 2 * page, 'x' ) );
		REQUIRE( accepted == ( i < SelectionPipes::MaxWrites ) );
		readers.push_back( fds[0] );
	}
	char byte;
	REQUIRE( read( readers.back(), &byte, 1 ) == 0 );
	close( readers.back() );
	readers.pop_back();
	SECTION( "backend first" ) { pipes.Reset(); }
	SECTION( "display first" ) { loop.reset(); }
	REQUIRE_FALSE( received );
	REQUIRE_FALSE( failed );
	pollfd status{ .fd = sender, .events = POLLOUT, .revents = 0 };
	REQUIRE( poll( &status, 1, 0 ) == 1 );
	REQUIRE( status.revents & POLLERR );
	close( sender );
	std::vector<char> sent( page );
	for ( int fd : readers )
	{
		REQUIRE( read( fd, sent.data(), sent.size() ) == page );
		REQUIRE( read( fd, &byte, 1 ) == 0 );
		close( fd );
	}
}
