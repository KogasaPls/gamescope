#pragma once

#include <wayland-server-core.h>
#include "WaylandDecls.h"
#include "SwapchainTiming.h"
#include "../Timeline.h"
#include "../guest_idle.hpp"
#include <memory>
#include <map>
#include <optional>
#include <vector>
#include "vulkan_include.h"


#include "wlr_begin.hpp"
#include <wlr/types/wlr_compositor.h>
#include "wlr_end.hpp"

namespace gamescope
{
    class BackendBlob;
}

// A queued commit can outlive its client, whose disconnect nulls the resource.
struct wlserver_presentation_feedback
{
	struct wl_resource *resource = nullptr;
};
using wlserver_presentation_feedback_ref = std::shared_ptr<wlserver_presentation_feedback>;


struct wlserver_x11_surface_info;
struct wlserver_xdg_surface_info;

namespace gamescope
{
	struct PresentTiming
	{
		std::optional<uint64_t> serial;
		uint64_t target = 0;
		uint32_t flags = 0;
		std::optional<VkPresentTimeGOOGLE> google_feedback;
		std::shared_ptr<PresentTimingRoute> route;

		bool HasFeedback() const { return serial.has_value() || google_feedback.has_value(); }
	};
}

struct wlserver_vk_swapchain_feedback
{
	uint32_t image_count;
	VkFormat vk_format;
	VkColorSpaceKHR vk_colorspace;
	VkCompositeAlphaFlagBitsKHR vk_composite_alpha;
	VkSurfaceTransformFlagBitsKHR vk_pre_transform;
	VkBool32 vk_clipped;
	std::shared_ptr<std::string> vk_engine_name;

	std::shared_ptr<gamescope::BackendBlob> hdr_metadata_blob;
};


// Names a client surface past its lifetime: pSurface becomes nullptr when the
// surface is destroyed. Only the Wayland command thread reads the pointer.
struct wlserver_surface_ref
{
	struct wlr_surface *pSurface = nullptr;
	gamescope::GuestIdle idle;
};

struct wlserver_commit_feedback
{
	std::vector<wlserver_presentation_feedback_ref> feedbacks;
	gamescope::PresentTiming timing;
	std::shared_ptr<wlserver_vk_swapchain_feedback> childSwapchain;

	bool Pending() const { return !feedbacks.empty() || timing.HasFeedback(); }
	void Discard();
};

struct wlserver_child_presentation : wlserver_commit_feedback
{
	std::shared_ptr<wlserver_surface_ref> root;
	std::shared_ptr<wlserver_surface_ref> surface;
	uint64_t queued = 0;
	std::vector<uint64_t> missedOutputs;
};

// wlroots moves this pair with the buffer through synchronized child commits.
struct wlserver_buffer_sync
{
	std::shared_ptr<gamescope::CAcquireTimelinePoint> acquire;
	std::shared_ptr<gamescope::CReleaseTimelinePoint> release;
};

struct wlserver_wl_surface_info
{
	wlserver_x11_surface_info *x11_surface = nullptr;
	wlserver_xdg_surface_info *xdg_surface = nullptr;

	gamescope::WaylandServer::CLinuxDrmSyncobjSurface *pSyncobjSurface = nullptr;

	struct wlr_surface_synced syncState{};
	struct wl_listener syncCommit;
	wlserver_buffer_sync *pendingSync = nullptr;
	wlserver_buffer_sync *appliedSync = nullptr;

	std::shared_ptr<gamescope::CAcquireTimelinePoint> pLastAcquirePoint;
	std::weak_ptr<gamescope::CReleaseTimelinePoint> lastReleasePoint;
	std::shared_ptr<gamescope::CReleaseTimelinePoint> pChildReleasePoint;

	struct wlr_surface *wlr = nullptr;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener clientCommit;
	uint32_t frameLogSurface = 0;
	struct wl_listener destroy;

	std::shared_ptr<wlserver_vk_swapchain_feedback> swapchain_feedback = {};
	wl_resource *feedbackOwner = nullptr;
	// The image currently applied to a synchronized child may belong to
	// the previous swapchain even after a new one has advertised its format.
	std::shared_ptr<wlserver_vk_swapchain_feedback> childSwapchain;
	std::optional<VkPresentModeKHR> oCurrentPresentMode;

	// wlroots can cache several submitted states before applying the first one.
	std::map<uint32_t, wlserver_commit_feedback> feedbackByCommit;
	wlserver_commit_feedback &PendingFeedback() { return feedbackByCommit[wlr->pending.seq]; }
	std::weak_ptr<wlserver_child_presentation> childPresentation;

	std::vector<struct wl_resource *> gamescope_swapchains;

	uint64_t last_refresh_cycle = 0;
	uint64_t last_refresh_interval = 0;

	std::shared_ptr<wlserver_surface_ref> pRef;
};

wlserver_wl_surface_info *get_wl_surface_info(struct wlr_surface *wlr_surf);
