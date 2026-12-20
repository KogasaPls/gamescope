#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace gamescope::xdg
{
	struct Focus
	{
		uint64_t mapOrder = 0;
		uint64_t parent = 0;
	};

	// Outside Steam mode X11 windows get a nonzero XID as an app ID.
	// Give an untagged native application the same rank without inventing an ID.
	template <typename Window>
	int ApplicationPriority( const Window &window, bool steamMode, bool useless )
	{
		if ( useless )
			return -1;
		return window.appID != 0 || ( !steamMode && window.NativeFocus() );
	}

	// Only X11 pairs may proceed to the X11-specific tie breakers.
	inline std::optional<bool> Prefer( const Focus *a, const Focus *b )
	{
		if ( !a && !b )
			return std::nullopt;
		if ( !a || !b )
			return a != nullptr;
		return a->mapOrder > b->mapOrder;
	}

	template <typename Window>
	bool Focusable( const Window &window )
	{
		return window.IsMapped() && !window.isSysTrayIcon && !window.isOverlay && !window.isExternalOverlay;
	}

	// Toplevel transient links never outlive a snapshot. Use the sequence
	// instead of borrowing a wlroots object across the thread boundary.
	template <typename Window>
	Window *FollowDialogs( Window *focus, const std::vector<Window *> &candidates )
	{
		for ( std::size_t depth = 0; depth < candidates.size(); ++depth )
		{
			Window *child = nullptr;
			for ( auto *win : candidates )
			{
				auto *native = win->NativeFocus();
				if ( native && native->parent == focus->seq &&
					 ( !child || native->mapOrder > child->NativeFocus()->mapOrder ) )
					child = win;
			}
			if ( !child )
				break;
			focus = child;
		}
		return focus;
	}
}
