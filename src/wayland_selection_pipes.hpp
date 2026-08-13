#pragma once

#include "gamescope_shared.h"
#include "wayland_selection_helpers.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>
#include <wayland-server-core.h>

namespace gamescope::wayland_selection
{
// Only the Wayland command thread operates these non-blocking pipes. The
// host queue hands over fds and immutable payloads, never protocol proxies.
class SelectionPipes final : private wl_listener
{
public:
	static constexpr size_t MaxBytes = 4 * 1024 * 1024;
	static constexpr size_t MaxWrites = 16;

	SelectionPipes() : wl_listener{} {}
	SelectionPipes( const SelectionPipes & ) = delete;
	SelectionPipes &operator=( const SelectionPipes & ) = delete;
	~SelectionPipes() { Reset(); }

	void Attach( wl_event_loop *loop )
	{
		assert( loop && !m_loop );
		m_loop = loop;
		notify = []( wl_listener *listener, void * ) { static_cast<SelectionPipes *>( listener )->Reset(); };
		wl_event_loop_add_destroy_listener( loop, this );
	}

	void Reset()
	{
		if ( !m_loop )
			return;
		wl_list_remove( &link );
		for ( auto &read : m_reads )
			read.reset();
		m_writes.clear();
		m_loop = nullptr;
	}

	void CancelRead( GamescopeSelection selection ) { m_reads[selection].reset(); }

	// Both Watch methods take the fd even on failure. A superseded read is
	// silent. A failed read clears the previous import with a null result.
	bool WatchRead( GamescopeSelection selection, int fd, std::function<bool()> current,
	                std::function<void( std::string * )> finish )
	{
		CancelRead( selection );
		auto reader = std::make_unique<Reader>( *this, fd );
		reader->selection = selection;
		reader->current = std::move( current );
		reader->finish = std::move( finish );
		if ( !Watch( *reader, WL_EVENT_READABLE, OnReadable ) )
			return false;
		m_reads[selection] = std::move( reader );
		return true;
	}

	bool WatchWrite( int fd, std::shared_ptr<const std::string> contents )
	{
		auto writer = std::make_unique<Writer>( *this, fd );
		const auto now = std::chrono::steady_clock::now();
		std::erase_if( m_writes, [now]( const auto &entry ) { return now >= entry->deadline; } );
		if ( !m_loop || m_writes.size() >= MaxWrites )
			return false;

		const int flags = fcntl( fd, F_GETFL );
		if ( flags < 0 || fcntl( fd, F_SETFL, flags | O_NONBLOCK ) < 0 )
			return false;

		// Most pastes fit in one write. This also serves regular files,
		// which epoll cannot watch. Retain the payload only for a slow reader.
		writer->contents = std::move( contents );
		if ( writer->WriteSome() )
			return true;
		if ( !Watch( *writer, WL_EVENT_WRITABLE, OnWritable ) )
			return false;
		writer->deadline = now + std::chrono::seconds( 30 );
		m_writes.push_back( std::move( writer ) );
		return true;
	}

private:
	struct Pipe
	{
		SelectionPipes &owner;
		int fd;
		wl_event_source *source = nullptr;

		Pipe( SelectionPipes &owner, int fd ) : owner( owner ), fd( fd ) {}
		Pipe( const Pipe & ) = delete;
		Pipe &operator=( const Pipe & ) = delete;
		~Pipe()
		{
			if ( source )
				wl_event_source_remove( source );
			close( fd );
		}
	};

	template<typename T>
	bool Watch( T &pipe, uint32_t mask, wl_event_loop_fd_func_t callback )
	{
		if ( !m_loop )
			return false;
		pipe.source = wl_event_loop_add_fd( m_loop, pipe.fd, mask, callback, &pipe );
		return pipe.source != nullptr;
	}

	struct Reader : Pipe
	{
		using Pipe::Pipe;
		GamescopeSelection selection;
		std::function<bool()> current;
		std::function<void( std::string * )> finish;
		std::string data;

		~Reader() { ScrubSelectionBytes( data ); }

		void Append( const char *bytes, size_t size )
		{
			// Scrub the old allocation before a growth frees it.
			if ( data.size() + size > data.capacity() )
			{
				std::string grown;
				grown.reserve( std::max( data.capacity() * 2, data.size() + size ) );
				grown.assign( data );
				ScrubSelectionBytes( data );
				data = std::move( grown );
			}
			data.append( bytes, size );
		}
	};

	struct Writer : Pipe
	{
		using Pipe::Pipe;
		std::shared_ptr<const std::string> contents;
		size_t offset = 0;
		std::chrono::steady_clock::time_point deadline;

		// True when the reader has all its bytes or has gone away.
		bool WriteSome()
		{
			const ssize_t count = write( fd, contents->data() + offset, contents->size() - offset );
			if ( count < 0 )
				return errno != EINTR && errno != EAGAIN;
			offset += size_t( count );
			return !count || offset == contents->size();
		}
	};

	static int OnReadable( int fd, uint32_t mask, void *data )
	{
		auto &reader = *static_cast<Reader *>( data );
		auto &slot = reader.owner.m_reads[reader.selection];
		if ( !reader.current() )
		{
			slot.reset();
			return 0;
		}

		bool complete = false;
		if ( mask & ( WL_EVENT_READABLE | WL_EVENT_HANGUP ) )
		{
			char bytes[64 * 1024];
			const ssize_t count = read( fd, bytes, sizeof( bytes ) );
			if ( count > 0 )
			{
				const bool fits = reader.data.size() + size_t( count ) <= MaxBytes;
				if ( fits )
					reader.Append( bytes, size_t( count ) );
				explicit_bzero( bytes, size_t( count ) );
				if ( fits )
					return 0;
			}
			else if ( count < 0 && ( errno == EAGAIN || errno == EINTR ) )
				return 0;
			complete = count == 0;
		}

		// Vacate the slot before delivery, keeping its data and callback
		// alive even if the recipient starts another read.
		auto done = std::move( slot );
		done->finish( complete ? &done->data : nullptr );
		return 0;
	}

	static int OnWritable( int, uint32_t mask, void *data )
	{
		auto &writer = *static_cast<Writer *>( data );
		if ( !( mask & ( WL_EVENT_HANGUP | WL_EVENT_ERROR ) ) && !writer.WriteSome() )
			return 0;
		std::erase_if( writer.owner.m_writes, [ptr = &writer]( const auto &entry ) { return entry.get() == ptr; } );
		return 0;
	}

	wl_event_loop *m_loop = nullptr;
	std::array<std::unique_ptr<Reader>, GAMESCOPE_SELECTION_COUNT> m_reads;
	std::vector<std::unique_ptr<Writer>> m_writes;
};
}
