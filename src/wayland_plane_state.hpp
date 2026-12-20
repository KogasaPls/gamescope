#pragma once

#include "gamescope_shared.h"
#include "app_viewport_helpers.hpp"
#include <vector>
#include <memory>
#include <optional>

struct wl_buffer;

namespace gamescope
{
    struct WaylandPlaneState
    {
        wl_buffer *pBuffer;
        int32_t nDestX;
        int32_t nDestY;
        int32_t nOutputX;
        int32_t nOutputY;
        double flSrcX;
        double flSrcY;
        double flSrcWidth;
        double flSrcHeight;
        int32_t nDstWidth;
        int32_t nDstHeight;
        GamescopeAppTextureColorspace eColorspace;
        std::shared_ptr<gamescope::BackendBlob> pHDRMetadata;
        bool bOpaque;
        uint32_t uFractionalScale;
        std::vector<app_viewport::Rect> partialOpaque;
    };

    enum class PlaneUpdate { Skip, Commit, SetLayout };

    // Buffer attachment, damage, synchronization and color are per submission.
    // The viewport, position, opaque region and scale persist on the surface.
    inline PlaneUpdate PlanPlaneUpdate( bool subsurface, const std::optional<WaylandPlaneState> &current,
        const std::optional<WaylandPlaneState> &next )
    {
        if ( !next )
            return subsurface && !current ? PlaneUpdate::Skip : PlaneUpdate::Commit;
        if ( !current || current->flSrcX != next->flSrcX || current->flSrcY != next->flSrcY ||
             current->flSrcWidth != next->flSrcWidth || current->flSrcHeight != next->flSrcHeight ||
             current->nDestX != next->nDestX || current->nDestY != next->nDestY ||
             current->nDstWidth != next->nDstWidth || current->nDstHeight != next->nDstHeight ||
             current->uFractionalScale != next->uFractionalScale || current->bOpaque != next->bOpaque )
            return PlaneUpdate::SetLayout;
        return PlaneUpdate::Commit;
    }
}
