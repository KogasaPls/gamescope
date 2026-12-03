#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>

#include "rendervulkan.hpp"
#include "pipewire_gamescope.hpp"
#include "pipewire_capture_pacing.hpp"

struct pipewire_state {
	struct pw_loop *loop;
	struct pw_context *context;
	struct pw_core *core;

	struct pw_stream *stream;
	// Read by the wlserver thread, rewritten when the stream reconnects.
	std::atomic<uint32_t> stream_node_id;
	bool needs_reconnect;
	int reconnect_attempts;
	// Held by the PipeWire thread wherever buffers can be removed or the
	// stream torn down. steamcompmgr only tries it around its dequeue, and
	// skips the frame rather than wait.
	std::mutex stream_lock;
	std::atomic<bool> streaming;
	std::atomic<uint64_t> capture_generation;
	uint64_t format_generation;
	struct spa_video_info_raw video_info;
	struct spa_gamescope gamescope_info;
	std::atomic<uint64_t> focus_appid;
	bool dmabuf;
	int shm_stride;
	uint64_t seq;
	// Negotiated on the PipeWire thread; pacing is used only by steamcompmgr.
	std::atomic<uint64_t> capture_interval_nanos{0};
	gamescope::pipewire_capture::Pacer capture_pacer;
};

/**
 * PipeWire buffers are allocated by the PipeWire thread, and are temporarily
 * shared with the steamcompmgr thread (via dequeue_pipewire_buffer and
 * push_pipewire_buffer) for copying.
 */
struct pipewire_buffer {
	uint64_t format_generation;
	enum spa_data_type type; // SPA_DATA_MemFd or SPA_DATA_DmaBuf
	struct spa_video_info_raw video_info;
	struct spa_gamescope gamescope_info;
	gamescope::PrivateRc<CVulkanTexture> texture;

	// Only used for SPA_DATA_MemFd
	struct {
		int stride;
		uint8_t *data;
		int fd;
	} shm;

	// The following fields are not thread-safe

	// The PipeWire buffer, or nullptr if it's been destroyed.
	std::atomic<struct pw_buffer *> buffer;
	bool IsStale() const 
	{
		return buffer == nullptr;
	}
	// We pass the buffer to the steamcompmgr thread for copying. This is set
	// to true if the buffer is currently owned by the steamcompmgr thread.
	std::atomic<bool> copying;
	// Written by steamcompmgr before handing a submitted buffer to PipeWire.
	uint64_t capture_sequence = 0;
};

struct PipeWireCaptureLimits {
	uint32_t width;
	uint32_t height;
	uint32_t fps;
};

bool init_pipewire(PipeWireCaptureLimits limits);
void shutdown_pipewire(void);
uint32_t get_pipewire_stream_node_id(void);
struct pipewire_buffer *dequeue_pipewire_buffer(void);
bool pipewire_is_streaming();
uint64_t pipewire_focus_appid();
void pipewire_invalidate_capture();
uint64_t pipewire_capture_generation();
void pipewire_capture_if_due(uint64_t refreshPeriod, bool timerWake, const std::function<bool()> &capture);
void pipewire_destroy_buffer(struct pipewire_buffer *buffer);
void push_pipewire_buffer(struct pipewire_buffer *buffer, uint64_t sequence);
void nudge_pipewire(void);
void pipewire_set_capture_crop_size(uint32_t uWidth, uint32_t uHeight);
