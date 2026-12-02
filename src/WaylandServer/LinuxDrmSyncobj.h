#include "WaylandProtocol.h"
#include "WaylandServerLegacy.h"
#include "../Timeline.h"

#include "wlr_begin.hpp"
#include <wlr/render/dmabuf.h>
#include <wlr/types/wlr_buffer.h>
#include "wlr_end.hpp"

#include "linux-drm-syncobj-v1-protocol.h"

namespace gamescope::WaylandServer
{

	class CLinuxDrmSyncobjTimeline : public CWaylandResource
	{
	public:
		WL_PROTO_DEFINE( wp_linux_drm_syncobj_timeline_v1, 1 );

		CLinuxDrmSyncobjTimeline( WaylandResourceDesc_t desc, std::shared_ptr<CTimeline> pTimeline )
			: CWaylandResource( desc )
			, m_pTimeline{ std::move( pTimeline ) }
		{
		}

		std::shared_ptr<CTimeline> GetTimeline() const
		{
			return m_pTimeline;
		}

	private:
		std::shared_ptr<CTimeline> m_pTimeline;
	};

	const struct wp_linux_drm_syncobj_timeline_v1_interface CLinuxDrmSyncobjTimeline::Implementation = 
	{
		.destroy = WL_PROTO_DESTROY(),
	};

	class CLinuxDrmSyncobjSurface : public CWaylandResource
	{
	public:
		WL_PROTO_DEFINE( wp_linux_drm_syncobj_surface_v1, 1 );

		CLinuxDrmSyncobjSurface( WaylandResourceDesc_t desc, wlserver_wl_surface_info *pWlSurfaceInfo )
			: CWaylandResource( desc )
			, m_pWlSurfaceInfo{ pWlSurfaceInfo }
		{
		}

		~CLinuxDrmSyncobjSurface()
		{
			Detach();
		}

		// Capture at wl_surface.commit, before wlroots caches a synchronized
		// child. The parent may apply it after this protocol object is gone.
		void CommitPending()
		{
			auto *surface = m_pWlSurfaceInfo->wlr;
			auto &pending = surface->pending;
			if ( !( pending.committed & WLR_SURFACE_STATE_BUFFER ) || !pending.buffer )
			{
				if ( m_pAcquireTimeline || m_pReleaseTimeline )
					wlr_surface_reject_pending( surface, m_pResource, WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_NO_BUFFER, "Sync points without a buffer" );
				return;
			}
			if ( !m_pAcquireTimeline || !m_pReleaseTimeline )
			{
				wlr_surface_reject_pending( surface, m_pResource, !m_pAcquireTimeline ?
					WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_NO_ACQUIRE_POINT : WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_NO_RELEASE_POINT,
					"Buffer requires acquire and release points" );
				return;
			}
			if ( m_pAcquireTimeline == m_pReleaseTimeline && m_ulAcquirePoint >= m_ulReleasePoint )
			{
				wlr_surface_reject_pending( surface, m_pResource, WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_CONFLICTING_POINTS, "Conflicting sync points" );
				return;
			}
			// Importing a data-pointer buffer copies its contents before the acquire wait.
			wlr_dmabuf_attributes attrs{};
			if ( !wlr_buffer_get_dmabuf( pending.buffer, &attrs ) )
			{
				wlr_surface_reject_pending( surface, m_pResource, WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_UNSUPPORTED_BUFFER, "Explicit synchronization requires a DMA-BUF" );
				return;
			}
			m_pWlSurfaceInfo->pendingSync = new wlserver_buffer_sync{
				std::make_shared<CAcquireTimelinePoint>( std::move( m_pAcquireTimeline ), m_ulAcquirePoint ),
				std::make_shared<CReleaseTimelinePoint>( std::move( m_pReleaseTimeline ), m_ulReleasePoint ),
			};
		}

		void Detach()
		{
			if ( m_pWlSurfaceInfo )
			{
				assert( m_pWlSurfaceInfo->pSyncobjSurface == this );
				m_pWlSurfaceInfo->pSyncobjSurface = nullptr;
			}

			m_pWlSurfaceInfo = nullptr;
		}

	protected:

		void SetAcquirePoint( wl_resource *pWlTimeline, uint32_t uPointHi, uint32_t uPointLo )
		{
			if ( !m_pWlSurfaceInfo )
			{
				wl_resource_post_error( m_pResource, WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_NO_SURFACE, "The wl_surface was destroyed" );
				return;
			}

			CLinuxDrmSyncobjTimeline *pTimeline = CWaylandResource::FromWlResource<CLinuxDrmSyncobjTimeline>( pWlTimeline );
			m_pAcquireTimeline = pTimeline->GetTimeline();
			m_ulAcquirePoint = ToUint64( uPointHi, uPointLo );
		}

		void SetReleasePoint( wl_resource *pWlTimeline, uint32_t uPointHi, uint32_t uPointLo )
		{
			if ( !m_pWlSurfaceInfo )
			{
				wl_resource_post_error( m_pResource, WP_LINUX_DRM_SYNCOBJ_SURFACE_V1_ERROR_NO_SURFACE, "The wl_surface was destroyed" );
				return;
			}

			CLinuxDrmSyncobjTimeline *pTimeline = CWaylandResource::FromWlResource<CLinuxDrmSyncobjTimeline>( pWlTimeline );
			m_pReleaseTimeline = pTimeline->GetTimeline();
			m_ulReleasePoint = ToUint64( uPointHi, uPointLo );
		}

	private:
		wlserver_wl_surface_info *m_pWlSurfaceInfo = nullptr;

		std::shared_ptr<CTimeline> m_pAcquireTimeline;
		uint64_t m_ulAcquirePoint = 0;

		std::shared_ptr<CTimeline> m_pReleaseTimeline;
		uint64_t m_ulReleasePoint = 0;
	};

	const struct wp_linux_drm_syncobj_surface_v1_interface CLinuxDrmSyncobjSurface::Implementation = 
	{
		.destroy = WL_PROTO_DESTROY(),
		.set_acquire_point = WL_PROTO( CLinuxDrmSyncobjSurface, SetAcquirePoint ),
		.set_release_point = WL_PROTO( CLinuxDrmSyncobjSurface, SetReleasePoint ),
	};

	class CLinuxDrmSyncobjManager : public CWaylandResource
	{
	public:
		WL_PROTO_DEFINE( wp_linux_drm_syncobj_manager_v1, 1 );
		WL_PROTO_DEFAULT_CONSTRUCTOR();

		void GetSurface( uint32_t uId, wl_resource *pSurfaceResource )
		{
			struct wlr_surface *pWlrSurface = wlr_surface_from_resource( pSurfaceResource );
			struct wlserver_wl_surface_info *pWlSurfaceInfo = get_wl_surface_info( pWlrSurface );
			if ( !pWlSurfaceInfo )
			{
				wl_client_post_implementation_error( m_pClient, "No wl_surface" );
				return;
			}

			if ( pWlSurfaceInfo->pSyncobjSurface )
			{
				wl_resource_post_error( m_pResource,
					WP_LINUX_DRM_SYNCOBJ_MANAGER_V1_ERROR_SURFACE_EXISTS,
					"wp_linux_drm_syncobj_surface_v1 already created for this surface" );
				return;
			}

			if ( !pWlSurfaceInfo->syncState.surface )
			{
				static const wlr_surface_synced_impl impl = {
					.state_size = sizeof( wlserver_buffer_sync * ),
					.finish_state = []( void *state ) { delete *static_cast<wlserver_buffer_sync **>( state ); },
					.move_state = []( void *dst, void *src ) {
						auto &to = *static_cast<wlserver_buffer_sync **>( dst );
						delete to;
						to = std::exchange( *static_cast<wlserver_buffer_sync **>( src ), nullptr );
					},
				};
				if ( !wlr_surface_synced_init( &pWlSurfaceInfo->syncState, pWlrSurface, &impl, &pWlSurfaceInfo->pendingSync, &pWlSurfaceInfo->appliedSync ) )
				{
					wl_resource_post_no_memory( m_pResource );
					return;
				}
				pWlSurfaceInfo->syncCommit.notify = []( wl_listener *listener, void * ) {
					wlserver_wl_surface_info *info = wl_container_of( listener, info, syncCommit );
					if ( info->pSyncobjSurface )
						info->pSyncobjSurface->CommitPending();
				};
				wl_signal_add( &pWlrSurface->events.client_commit, &pWlSurfaceInfo->syncCommit );
			}
			pWlSurfaceInfo->pSyncobjSurface = CWaylandResource::Create<CLinuxDrmSyncobjSurface>( m_pClient, m_uVersion, uId, pWlSurfaceInfo );
		}

		void ImportTimeline( uint32_t uId, int32_t nFd )
		{
			// Transfer nFd to a new CTimeline.
			std::shared_ptr<CTimeline> pTimeline = std::make_shared<CTimeline>( nFd );
			if ( !CheckAllocation( pTimeline ) )
				return;

            if ( !pTimeline->IsValid() )
            {
                wl_resource_post_error( m_pResource,
                    WP_LINUX_DRM_SYNCOBJ_MANAGER_V1_ERROR_INVALID_TIMELINE,
                    "Failed to import syncobj timeline" );
                return;
            }

			CWaylandResource::Create<CLinuxDrmSyncobjTimeline>( m_pClient, m_uVersion, uId, std::move( pTimeline ) );
		}

	};

	const struct wp_linux_drm_syncobj_manager_v1_interface CLinuxDrmSyncobjManager::Implementation =
	{
		.destroy = WL_PROTO_DESTROY(),
		.get_surface = WL_PROTO( CLinuxDrmSyncobjManager, GetSurface ),
		.import_timeline = WL_PROTO( CLinuxDrmSyncobjManager, ImportTimeline ),
	};

}
