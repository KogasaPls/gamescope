#include "nested_content_plane.hpp"
#include "Utils/PresentTiming.h"
#include "backend.h"
#include "wayland_scale_helpers.hpp"
#include "wayland_plane_state.hpp"
#include "rendervulkan.hpp"
#include "wlserver.hpp"
#include "vblankmanager.hpp"
#include "steamcompmgr.hpp"
#include "edid.h"
#include "Utils/Defer.h"
#include "Utils/Algorithm.h"
#include "app_viewport_helpers.hpp"
#include "WaylandSelection.hpp"
#include "convar.h"
#include "refresh_rate.h"
#include "waitable.h"
#include "dmabuf_feedback_helpers.hpp"
#include "hdr_client_offer.hpp"
#include "hdr_metadata_sanitize.hpp"
#include "Utils/TempFiles.h"
#include "window_icon.hpp"
#include "HostXTestInput.hpp"

#include <cstring>
#include <unordered_map>
#include <shared_mutex>
#include <unordered_set>
#include <csignal>
#include <sys/mman.h>
#include <poll.h>
#include <sys/eventfd.h>
#include "Timeline.h"
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include "xkb_modifier_helpers.hpp"
#include <libdecor.h>

#include "wlr_begin.hpp"
#include <wayland-client.h>
#include <xdg-shell-client-protocol.h>
#include <linux-dmabuf-v1-client-protocol.h>
#include <linux-drm-syncobj-v1-client-protocol.h>
#include <viewporter-client-protocol.h>
#include <single-pixel-buffer-v1-client-protocol.h>
#include <presentation-time-client-protocol.h>
#include <frog-color-management-v1-client-protocol.h>
#include <color-management-v1-client-protocol.h>
#include <pointer-constraints-unstable-v1-client-protocol.h>
#include <relative-pointer-unstable-v1-client-protocol.h>
#include <idle-inhibit-unstable-v1-client-protocol.h>
#include <pointer-warp-v1-client-protocol.h>
#include <primary-selection-unstable-v1-client-protocol.h>
#include <fractional-scale-v1-client-protocol.h>
#include <tearing-control-v1-client-protocol.h>
#include <content-type-v1-client-protocol.h>
#include <xdg-toplevel-icon-v1-client-protocol.h>
#include <xdg-toplevel-tag-v1-client-protocol.h>
#include "wlr_end.hpp"

#include "drm_include.h"

extern int g_nPreferredOutputWidth;
extern int g_nPreferredOutputHeight;
extern bool g_bBorderlessOutputWindow;
extern gamescope::ConVar<bool> cv_adaptive_sync;

extern gamescope::ConVar<bool> cv_composite_force;
extern bool g_bColorSliderInUse;
extern bool fadingOut;
extern std::string g_reshade_effect;

using namespace std::literals;

extern gamescope::CWaiter<> g_SteamCompMgrWaiter;

static LogScope xdg_log( "xdg_backend" );

static const char *GAMESCOPE_proxy_tag = "gamescope-proxy";
static const char *GAMESCOPE_plane_tag = "gamescope-plane";
static const char *GAMESCOPE_toplevel_tag = "gamescope-toplevel";

template <typename Func, typename... Args>
auto CallWithAllButLast(Func pFunc, Args&&... args)
{
    auto Forwarder = [&] <typename Tuple, size_t... idx> (Tuple&& tuple, std::index_sequence<idx...>)
    {
        return pFunc(std::get<idx>(std::forward<Tuple>(tuple))...);
    };
    return Forwarder(std::forward_as_tuple(args...), std::make_index_sequence<sizeof...(Args) - 1>());
}

using gamescope::wayland::WaylandScalePositionToLogical;
using gamescope::wayland::WaylandScaleToLogical;
using gamescope::wayland::WaylandScaleToPhysical;

[[maybe_unused]] static bool IsGamescopeProxy( void *pProxy ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	if ( !pProxy )
		return false;

	const char* const* pTag = wl_proxy_get_tag( (wl_proxy *)pProxy );

	return pTag == &GAMESCOPE_proxy_tag ||
		pTag == &GAMESCOPE_plane_tag ||
		pTag == &GAMESCOPE_toplevel_tag;
}

[[maybe_unused]] static bool IsGamescopePlane( wl_surface *pSurface ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	if ( !pSurface )
		return false;
	const char* const* pTag = wl_proxy_get_tag( (wl_proxy *)pSurface );

	return pTag == &GAMESCOPE_plane_tag ||
		pTag == &GAMESCOPE_toplevel_tag;
}

static bool IsGamescopeToplevel( wl_surface *pSurface ) {
	// HACK: this probably should never be called with a null pointer, but it
	// was happening after a window was closed.
	return pSurface && (wl_proxy_get_tag( (wl_proxy *)pSurface ) == &GAMESCOPE_toplevel_tag);
}

#define WAYLAND_NULL() []<typename... Args> ( void *pData, Args... args ) { }
#define WAYLAND_USERDATA_TO_THIS(type, name) []<typename... Args> ( void *pData, Args... args ) { type *pThing = (type *)pData; pThing->name( std::forward<Args>(args)... ); }

// Libdecor puts its userdata ptr at the end... how fun! I shouldn't have spent so long writing this total atrocity to mankind.
#define LIBDECOR_USERDATA_TO_THIS(type, name) []<typename... Args> ( Args... args ) { type *pThing = (type *)std::get<sizeof...(Args)-1>(std::forward_as_tuple(args...)); CallWithAllButLast([&]<typename... Args2>(Args2... args2){ pThing->name(std::forward<Args2>(args2)...); }, std::forward<Args>(args)...); }

extern gamescope::ConVar<bool> cv_hdr_enabled;

namespace gamescope
{
    extern std::shared_ptr<INestedHints::CursorInfo> GetX11HostCursor();

    gamescope::ConVar<bool> cv_wayland_mouse_warp_without_keyboard_focus( "wayland_mouse_warp_without_keyboard_focus", true, "Should we only forward mouse warps to the app when we have keyboard focus?" );
    gamescope::ConVar<bool> cv_wayland_mouse_relmotion_without_keyboard_focus( "wayland_mouse_relmotion_without_keyboard_focus", false, "Should we only forward mouse relative motion to the app when we have keyboard focus?" );
    gamescope::ConVar<bool> cv_wayland_use_modifiers( "wayland_use_modifiers", true, "Use DMA-BUF modifiers?" );

    gamescope::ConVar<float> cv_wayland_hdr10_saturation_scale( "wayland_hdr10_saturation_scale", 1.0, "Saturation scale for HDR10 content by gamut expansion. 1.0 - 1.2 is a good range to play with." );

    gamescope::ConVar<bool> cv_wayland_output_ring_backpressure( "wayland_output_ring_backpressure", true,
        "Keep displaying the previous frame while the host holds every output ring slot. Disabling this permits overwriting a held buffer." );

    gamescope::ConVar<bool> cv_wayland_explicit_sync( "wayland_explicit_sync", true,
        "Pass completed image writes to the host compositor using DRM syncobj timelines." );

    class CWaylandConnector;
    class CWaylandPlane;
    class CWaylandBackend;
    class CWaylandFb;

    gamescope::ConVar<bool> cv_track_app_size_debug( "track_app_size_debug", false, "Log --track-app-size viewport changes." );

    static constexpr uint32_t k_uHostDictatedWindowStates =
        LIBDECOR_WINDOW_STATE_MAXIMIZED | LIBDECOR_WINDOW_STATE_FULLSCREEN |
        LIBDECOR_WINDOW_STATE_TILED_LEFT | LIBDECOR_WINDOW_STATE_TILED_RIGHT |
        LIBDECOR_WINDOW_STATE_TILED_TOP | LIBDECOR_WINDOW_STATE_TILED_BOTTOM;

    inline std::optional<WaylandPlaneState> ClipPlane( const WaylandPlaneState &state, const app_viewport::Rect &viewport )
    {
        const std::optional<app_viewport::PlaneRect> oClipped = app_viewport::ClipPlaneToViewport(
            app_viewport::PlaneRect
            {
                .nDestX      = state.nDestX,
                .nDestY      = state.nDestY,
                .flSrcX      = state.flSrcX,
                .flSrcY      = state.flSrcY,
                .flSrcWidth  = state.flSrcWidth,
                .flSrcHeight = state.flSrcHeight,
                .nDstWidth   = state.nDstWidth,
                .nDstHeight  = state.nDstHeight,
            },
            viewport );

        // Viewport source and destination sizes must be positive, so present no buffer at all.
        if ( !oClipped )
            return std::nullopt;

        WaylandPlaneState outState = state;
        outState.nDestX      = oClipped->nDestX;
        outState.nDestY      = oClipped->nDestY;
        outState.nOutputX    = oClipped->nDestX + viewport.nX;
        outState.nOutputY    = oClipped->nDestY + viewport.nY;
        outState.flSrcX      = oClipped->flSrcX;
        outState.flSrcY      = oClipped->flSrcY;
        outState.flSrcWidth  = oClipped->flSrcWidth;
        outState.flSrcHeight = oClipped->flSrcHeight;
        outState.nDstWidth   = oClipped->nDstWidth;
        outState.nDstHeight  = oClipped->nDstHeight;
        return outState;
    }

    static int CreateShmBuffer( uint32_t uSize, const void *pData )
    {
        char szShmBufferPath[ PATH_MAX ];
        int nFd = MakeTempFile( szShmBufferPath, k_szGamescopeTempShmTemplate );
        if ( nFd < 0 )
            return -1;

        if ( ftruncate( nFd, uSize ) < 0 )
        {
            close( nFd );
            return -1;
        }

        if ( pData )
        {
            void *pMappedData = mmap( nullptr, uSize, PROT_READ | PROT_WRITE, MAP_SHARED, nFd, 0 );
            if ( pMappedData == MAP_FAILED )
            {
                close( nFd );
                return -1;
            }
            defer( munmap( pMappedData, uSize ) );

            memcpy( pMappedData, pData, uSize );
        }

        return nFd;
    }

    struct WaylandPlaneColorState
    {
        GamescopeAppTextureColorspace eColorspace;
        std::shared_ptr<gamescope::BackendBlob> pHDRMetadata;

        // A client can send the same metadata again in a new blob, and each
        // new image description is a wait on the host.
        bool operator ==( const WaylandPlaneColorState &other ) const
        {
            if ( eColorspace != other.eColorspace )
                return false;
            if ( pHDRMetadata == other.pHDRMetadata )
                return true;
            return pHDRMetadata && other.pHDRMetadata && std::ranges::equal( pHDRMetadata->GetData(), other.pHDRMetadata->GetData() );
        }
        bool operator !=( const WaylandPlaneColorState &other ) const = default;
    };

    // Turns the events of one zwp_linux_dmabuf_feedback_v1 object into
    // tranches, one batch per done event.
    class CWaylandDmabufFeedback : public NonCopyable
    {
    public:
        using DoneCallback = std::function<void( std::vector<DmabufFeedbackTranche> )>;

        CWaylandDmabufFeedback( zwp_linux_dmabuf_feedback_v1 *pFeedback, DoneCallback fnDone )
            : m_pFeedback{ pFeedback }
            , m_fnDone{ std::move( fnDone ) }
        {
            zwp_linux_dmabuf_feedback_v1_add_listener( m_pFeedback, &s_Listener, this );
        }

        ~CWaylandDmabufFeedback()
        {
            zwp_linux_dmabuf_feedback_v1_destroy( m_pFeedback );
        }

    private:
        void Wayland_Done( zwp_linux_dmabuf_feedback_v1 *pFeedback )
        {
            m_fnDone( m_Builder.Done() );
        }

        void Wayland_FormatTable( zwp_linux_dmabuf_feedback_v1 *pFeedback, int32_t nFd, uint32_t uSize )
        {
            void *pTable = mmap( nullptr, uSize, PROT_READ, MAP_PRIVATE, nFd, 0 );
            close( nFd );
            if ( pTable == MAP_FAILED )
            {
                xdg_log.errorf_errno( "Failed to map the host's dmabuf format table" );
                m_Builder.SetFormatTable( nullptr, 0 );
                return;
            }

            m_Builder.SetFormatTable( pTable, uSize );
            munmap( pTable, uSize );
        }

        void Wayland_TrancheDone( zwp_linux_dmabuf_feedback_v1 *pFeedback )
        {
            m_Builder.EndTranche();
        }

        void Wayland_TrancheTargetDevice( zwp_linux_dmabuf_feedback_v1 *pFeedback, wl_array *pDevice )
        {
            dev_t device = 0;
            if ( pDevice->size >= sizeof( device ) )
                memcpy( &device, pDevice->data, sizeof( device ) );
            m_Builder.SetTrancheTargetDevice( device );
        }

        void Wayland_TrancheFormats( zwp_linux_dmabuf_feedback_v1 *pFeedback, wl_array *pIndices )
        {
            m_Builder.AddTrancheFormats( std::span<const uint16_t>{ static_cast<const uint16_t *>( pIndices->data ), pIndices->size / sizeof( uint16_t ) } );
        }

        void Wayland_TrancheFlags( zwp_linux_dmabuf_feedback_v1 *pFeedback, uint32_t uFlags )
        {
            m_Builder.SetTrancheFlags( uFlags );
        }

        static const zwp_linux_dmabuf_feedback_v1_listener s_Listener;

        zwp_linux_dmabuf_feedback_v1 *m_pFeedback = nullptr;
        DoneCallback m_fnDone;
        CDmabufFeedbackBuilder m_Builder;
    };
    const zwp_linux_dmabuf_feedback_v1_listener CWaylandDmabufFeedback::s_Listener =
    {
        .done                  = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_Done ),
        .format_table          = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_FormatTable ),
        .main_device           = WAYLAND_NULL(),
        .tranche_done          = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_TrancheDone ),
        .tranche_target_device = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_TrancheTargetDevice ),
        .tranche_formats       = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_TrancheFormats ),
        .tranche_flags         = WAYLAND_USERDATA_TO_THIS( CWaylandDmabufFeedback, Wayland_TrancheFlags ),
    };

    using ScanoutTrancheForwarder = CScanoutTrancheForwarder<std::shared_ptr<wlserver_surface_ref>>;

    class CWaylandPlane
    {
    public:
        CWaylandPlane( CWaylandConnector *pBackend );
        ~CWaylandPlane();

        void Shutdown();

        bool Init( CWaylandPlane *pParent, CWaylandPlane *pSiblingBelow );

        uint32_t GetScale() const;

        enum class Attachment { Skipped, Attached, Retry };
        Attachment Present( std::optional<WaylandPlaneState> oState, CWaylandFb *pFb = nullptr, const FrameInfo_t::Layer_t *pLayer = nullptr );
        // If the layer places a client surface's buffer on the plane, stores
        // the surface and the host's scanout tranche for the plane in
        // *pScanoutPlane.
        Attachment Present( const FrameInfo_t::Layer_t *pLayer, const app_viewport::Rect &viewport, ScanoutTrancheForwarder::Plane *pScanoutPlane = nullptr );

        void CommitLibDecor( libdecor_configuration *pConfiguration );
        void Commit();
        void ApplyPreferredColor();

        NestedPlaneGeometry GetContentGeometry() const;
        bool IsOnOutput() const { return !m_pOutputs.empty(); }
        void ForgetOutput( wl_output *pOutput ) { std::erase( m_pOutputs, pOutput ); }
        bool UsesExplicitSync() const { return m_pSyncSurface && m_oCurrentPlaneState; }
        wl_surface *GetSurface() const { return m_pSurface; }
        libdecor_frame *GetFrame() const { return m_pFrame; }
        libdecor_window_state GetWindowState() const { return m_eWindowState; }
        void SetNeedsDecorCommit() { m_bNeedsDecorCommit = true; }
        xdg_toplevel *GetXdgToplevel() const;

        std::optional<WaylandPlaneState> GetCurrentState() { std::unique_lock lock( m_PlaneStateLock ); return m_oCurrentPlaneState; }
        const std::vector<wl_output *> &GetOutputs() const { return m_pOutputs; }

        void SetTearingHint( bool bAsync )
        {
            if ( !m_pTearingControl || bAsync == m_bTearingHintAsync )
                return;

            wp_tearing_control_v1_set_presentation_hint( m_pTearingControl,
                bAsync ? WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC : WP_TEARING_CONTROL_V1_PRESENTATION_HINT_VSYNC );
            m_bTearingHintAsync = bAsync;
        }

    private:

        void Wayland_Surface_Enter( wl_surface *pSurface, wl_output *pOutput );
        void Wayland_Surface_Leave( wl_surface *pSurface, wl_output *pOutput );
        static const wl_surface_listener s_SurfaceListener;

        void LibDecor_Frame_Configure( libdecor_frame *pFrame, libdecor_configuration *pConfiguration );
        void LibDecor_Frame_Close( libdecor_frame *pFrame );
        void LibDecor_Frame_Commit( libdecor_frame *pFrame );
        void LibDecor_Frame_DismissPopup( libdecor_frame *pFrame, const char *pSeatName );
        static libdecor_frame_interface s_LibDecorFrameInterface;

        void Wayland_FrogColorManagedSurface_PreferredMetadata(
            frog_color_managed_surface *pFrogSurface,
            uint32_t uTransferFunction,
            uint32_t uOutputDisplayPrimaryRedX,
            uint32_t uOutputDisplayPrimaryRedY,
            uint32_t uOutputDisplayPrimaryGreenX,
            uint32_t uOutputDisplayPrimaryGreenY,
            uint32_t uOutputDisplayPrimaryBlueX,
            uint32_t uOutputDisplayPrimaryBlueY,
            uint32_t uOutputWhitePointX,
            uint32_t uOutputWhitePointY,
            uint32_t uMaxLuminance,
            uint32_t uMinLuminance,
            uint32_t uMaxFullFrameLuminance );
        static const frog_color_managed_surface_listener s_FrogColorManagedSurfaceListener;

        void Wayland_WPColorManagementSurfaceFeedback_PreferredChanged( wp_color_management_surface_feedback_v1 *pColorManagementSurface, uint32_t identity );
        void Wayland_WPColorManagementSurfaceFeedback_PreferredChanged2( wp_color_management_surface_feedback_v1 *pColorManagementSurface, uint32_t identity_hi, uint32_t identity_lo );
        static const wp_color_management_surface_feedback_v1_listener s_WPColorManagementSurfaceListener;
        void UpdateWPPreferredColorManagement();

        void Wayland_WPImageDescriptionInfo_Done( wp_image_description_info_v1 *pImageDescInfo );
        void Wayland_WPImageDescriptionInfo_ICCFile( wp_image_description_info_v1 *pImageDescInfo, int32_t nICCFd, uint32_t uICCSize );
        void Wayland_WPImageDescriptionInfo_Primaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY );
        void Wayland_WPImageDescriptionInfo_PrimariesNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uPrimaries );
        void Wayland_WPImageDescriptionInfo_TFPower( wp_image_description_info_v1 *pImageDescInfo, uint32_t uExp);
        void Wayland_WPImageDescriptionInfo_TFNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uTF);
        void Wayland_WPImageDescriptionInfo_Luminances( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum, uint32_t uRefLum );
        void Wayland_WPImageDescriptionInfo_TargetPrimaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY );
        void Wayland_WPImageDescriptionInfo_TargetLuminance( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum );
        void Wayland_WPImageDescriptionInfo_Target_MaxCLL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxCLL );
        void Wayland_WPImageDescriptionInfo_Target_MaxFALL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxFALL );
        static const wp_image_description_info_v1_listener s_ImageDescriptionInfoListener;

        void Wayland_FractionalScale_PreferredScale( wp_fractional_scale_v1 *pFractionalScale, uint32_t uScale );
        static const wp_fractional_scale_v1_listener s_FractionalScaleListener;

        CWaylandConnector *m_pConnector = nullptr;
        CWaylandBackend *m_pBackend = nullptr;

        CWaylandPlane *m_pParent = nullptr;
        wl_surface *m_pSurface = nullptr;
        wp_viewport *m_pViewport = nullptr;
        frog_color_managed_surface *m_pFrogColorManagedSurface = nullptr;
        wp_color_management_surface_v1 *m_pWPColorManagedSurface = nullptr;
        wp_color_management_surface_feedback_v1 *m_pWPColorManagedSurfaceFeedback = nullptr;
        // A covered surface can stop receiving changes. Keep each surface's
        // description separate so a late event cannot change another plane.
        struct PreferredColor
        {
            uint32_t reference = 203;
            uint32_t maximum = 203;
            uint16_t maxCLL = 500;
            uint16_t maxFALL = 500;
            bool ready = false;
        } m_PreferredColor;
        wp_fractional_scale_v1 *m_pFractionalScale = nullptr;
        std::unique_ptr<CWaylandDmabufFeedback> m_pDmabufFeedback;
        // The host's scanout tranche for this surface, from its latest feedback.
        std::optional<DmabufFeedbackTranche> m_oHostScanoutTranche;
        bool m_bTearingHintAsync = false;
        wp_linux_drm_syncobj_surface_v1 *m_pSyncSurface = nullptr;
        wp_tearing_control_v1 *m_pTearingControl = nullptr;
        wp_content_type_v1 *m_pContentType = nullptr;
        wl_subsurface *m_pSubsurface = nullptr;
        libdecor_frame *m_pFrame = nullptr;
        libdecor_window_state m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;
        std::vector<wl_output *> m_pOutputs;
        bool m_bAdaptiveSyncLaunchTagPending = false;
        bool m_bNeedsDecorCommit = false;
        bool m_bUnmappedAwaitingConfigure = false;
        bool m_bToplevelStateReset = false;
        bool m_bCommitPending = false;
        uint32_t m_uFractionalScale = 120;
        bool m_bHasRecievedScale = false;

        std::optional<WaylandPlaneColorState> m_ColorState{};
        float m_flPreviousSaturationScale = 1.0f;
        wp_image_description_v1 *m_pCurrentImageDescription = nullptr;

        std::mutex m_PlaneStateLock;
        std::optional<WaylandPlaneState> m_oCurrentPlaneState;
    };
    const wl_surface_listener CWaylandPlane::s_SurfaceListener =
    {
        .enter = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_Surface_Enter ),
        .leave = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_Surface_Leave ),
        .preferred_buffer_scale = WAYLAND_NULL(),
        .preferred_buffer_transform = WAYLAND_NULL(),
    };
    // Can't be const, libdecor api bad...
    libdecor_frame_interface CWaylandPlane::s_LibDecorFrameInterface =
    {
	    .configure     = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Configure ),
        .close         = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Close ),
        .commit        = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_Commit ),
        .dismiss_popup = LIBDECOR_USERDATA_TO_THIS( CWaylandPlane, LibDecor_Frame_DismissPopup ),
    };
    const frog_color_managed_surface_listener CWaylandPlane::s_FrogColorManagedSurfaceListener =
    {
        .preferred_metadata = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_FrogColorManagedSurface_PreferredMetadata ),
    };
    const wp_color_management_surface_feedback_v1_listener CWaylandPlane::s_WPColorManagementSurfaceListener =
    {
        .preferred_changed = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPColorManagementSurfaceFeedback_PreferredChanged ),
        .preferred_changed2 = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPColorManagementSurfaceFeedback_PreferredChanged2 ),
    };
    const wp_image_description_info_v1_listener CWaylandPlane::s_ImageDescriptionInfoListener =
    {
        .done = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Done ),
        .icc_file = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_ICCFile ),
        .primaries = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Primaries ),
        .primaries_named = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_PrimariesNamed ),
        .tf_power = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TFPower ),
        .tf_named = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TFNamed ),
        .luminances = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Luminances ),
        .target_primaries = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TargetPrimaries ),
        .target_luminance = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_TargetLuminance ),
        .target_max_cll = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Target_MaxCLL ),
        .target_max_fall = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_WPImageDescriptionInfo_Target_MaxFALL ),
    };
    const wp_fractional_scale_v1_listener CWaylandPlane::s_FractionalScaleListener =
    {
        .preferred_scale = WAYLAND_USERDATA_TO_THIS( CWaylandPlane, Wayland_FractionalScale_PreferredScale ),
    };

    enum WaylandModifierIndex
    {
        GAMESCOPE_WAYLAND_MOD_CTRL,
        GAMESCOPE_WAYLAND_MOD_SHIFT,
        GAMESCOPE_WAYLAND_MOD_ALT,
        GAMESCOPE_WAYLAND_MOD_META, // Super
        GAMESCOPE_WAYLAND_MOD_NUM,
        GAMESCOPE_WAYLAND_MOD_CAPS,

        GAMESCOPE_WAYLAND_MOD_COUNT,
    };

    constexpr const char *WaylandModifierToXkbModifierName( WaylandModifierIndex eIndex )
    {
        switch ( eIndex )
        {
            case GAMESCOPE_WAYLAND_MOD_CTRL:
                return XKB_MOD_NAME_CTRL;
            case GAMESCOPE_WAYLAND_MOD_SHIFT:
                return XKB_MOD_NAME_SHIFT;
            case GAMESCOPE_WAYLAND_MOD_ALT:
                return XKB_MOD_NAME_ALT;
            case GAMESCOPE_WAYLAND_MOD_META:
                return XKB_MOD_NAME_LOGO;
            case GAMESCOPE_WAYLAND_MOD_NUM:
                return XKB_MOD_NAME_NUM;
            case GAMESCOPE_WAYLAND_MOD_CAPS:
                return XKB_MOD_NAME_CAPS;
            default:
                return "Unknown";
        }
    }

    struct WaylandOutputInfo
    {
        uint32_t uGlobalName = 0;
        int32_t nRefresh = 0;
        int32_t nPendingRefresh = 0;
        int32_t nScale = 1;
    };


    class CWaylandConnector final : public CBaseBackendConnector, public INestedHints
    {
    public:
        CWaylandConnector( CWaylandBackend *pBackend, uint64_t ulVirtualConnectorKey );
        virtual ~CWaylandConnector();

        bool UpdateEdid();
        bool Init();
        void UpdateOutputRefresh( wl_output *pChangedOutput = nullptr );
        void ForgetOutput( wl_output *pOutput );
        void SetFullscreen( bool bFullscreen ); // Thread safe, can be called from the input thread.
        void UpdateFullscreenState();
        bool IsFullscreen() const { return !!( m_Planes[0].GetWindowState() & LIBDECOR_WINDOW_STATE_FULLSCREEN ); }

        // Short of a crop the viewport is the output, which a configure can
        // resize before the next Present runs UpdateViewport.
        app_viewport::Rect GetViewport() const
        {
            const app_viewport::Rect output{ 0, 0, g_nOutputWidth, g_nOutputHeight };
            if ( !m_bCroppingOutput || ( m_Planes[0].GetWindowState() & k_uHostDictatedWindowStates ) )
                return output;
            return m_Viewport;
        }
        std::optional<app_viewport::Rect> OnHostConfigure( bool bHostDictated, uint32_t uConfiguredWidth, uint32_t uConfiguredHeight );

        bool HostCompositorIsCurrentlyVRR() const { return m_nHostRefreshCycle.load() == 0; }
        uint32_t HostRefreshCycle() const { return uint32_t( std::max<int64_t>( m_nHostRefreshCycle.load(), 0 ) ); }
        bool CurrentDisplaySupportsVRR() const { return HostCompositorIsCurrentlyVRR(); }
        CWaylandBackend *GetBackend() const { return m_pBackend; }
        wl_surface *GetToplevelSurface() const { return m_Planes[0].GetSurface(); }

        /////////////////////
        // IBackendConnector
        /////////////////////

        virtual int Present( const FrameInfo_t *pFrameInfo, bool bAsync ) override;
        bool WasCompositing() const override { return m_bWasCompositing; }
        bool IsVRRPresentPending( uint64_t now ) override;
        std::optional<HostPresentationClock> GetHostPresentationClock() const override { return m_HostClock; }

        virtual std::optional<app_viewport::Rect> GetCaptureRegion() const override
        {
            return m_bCroppingOutput && !m_bHostDictated ? std::optional{ m_Viewport } : std::nullopt;
        }

        virtual gamescope::GamescopeScreenType GetScreenType() const override;
        virtual GamescopePanelOrientation GetCurrentOrientation() const override;
        virtual bool SupportsHDR() const override;
        virtual bool IsHDRActive() const override;
        virtual const BackendConnectorHDRInfo &GetHDRInfo() const override;
        virtual bool IsVRRActive() const override;
        virtual std::span<const BackendMode> GetModes() const override;

        virtual bool SupportsTearing() const override;
        virtual bool SupportsVRR() const override;

        virtual std::span<const uint8_t> GetRawEDID() const override;
        virtual std::span<const uint32_t> GetValidDynamicRefreshRates() const override;

        virtual void GetNativeColorimetry(
            bool bHDR10,
            displaycolorimetry_t *displayColorimetry, EOTF *displayEOTF,
            displaycolorimetry_t *outputEncodingColorimetry, EOTF *outputEncodingEOTF ) const override;

        virtual const char *GetName() const override
        {
            return "Wayland";
        }
        virtual const char *GetMake() const override
        {
            return "Gamescope";
        }
        virtual const char *GetModel() const override
        {
            return "Virtual Display";
        }

        virtual INestedHints *GetNestedHints() override
        {
            return this;
        }

        ///////////////////
        // INestedHints
        ///////////////////

        virtual void SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info ) override;
        virtual bool ShouldPaintCursor( bool bForceRelative ) override;
        virtual void SetPointerConfined( bool bConfined ) override;
        virtual void SetRelativeMouseMode( bool bRelative ) override;
        void UpdateIdleInhibit();
        virtual void SetVisible( bool bVisible ) override;
        virtual void SetTitle( std::shared_ptr<std::string> szTitle ) override;
        virtual void SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels ) override;
        virtual void SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection, uint64_t generation ) override;
        virtual bool SyncsHostSelections() const override;
        virtual void RevokeSelection( GamescopeSelection eSelection ) override;
    private:

        friend CWaylandPlane;

        BackendConnectorHDRInfo m_HDRInfo{};
        displaycolorimetry_t m_DisplayColorimetry = displaycolorimetry_709;
        std::vector<uint8_t> m_FakeEdid;

        CWaylandBackend *m_pBackend = nullptr;

        // One backing plane plus every layer steamcompmgr can hand us.
        CWaylandPlane m_Planes[k_nMaxLayers + 1];
        ScanoutTrancheForwarder m_ScanoutTranches;
        GuestIdlePlanes<std::shared_ptr<wlserver_surface_ref>, k_nMaxLayers> m_IdlePlanes;
        uint32_t m_uExposed = 0;
        zwp_idle_inhibitor_v1 *m_pIdleInhibitor = nullptr;
        bool m_bVisible = true;
        bool m_bWasCompositing = false;
        std::atomic<bool> m_bDesiredFullscreenState = { false };

        // Before first feedback the interval is unknown. A reported zero selects
        // the existing VRR path. The vblank scheduler can read this concurrently.
        std::atomic<int64_t> m_nHostRefreshCycle{ -1 };

        void SetHostRefresh( int32_t rate );
        HostPresentationClock m_HostClock;
        uint32_t m_uContentPlane = 0;
        wl_output *m_pSyncOutput = nullptr;
        uint64_t m_ulFeedbackDeadline = 0;

        void RequestPresentationFeedback( uint32_t uContentPlane );
        void Wayland_PresentationFeedback_SyncOutput( struct wp_presentation_feedback *pFeedback, wl_output *pOutput );
        void Wayland_PresentationFeedback_Presented( struct wp_presentation_feedback *pFeedback, uint32_t uTVSecHi, uint32_t uTVSecLo, uint32_t uTVNSec, uint32_t uRefresh, uint32_t uSeqHi, uint32_t uSeqLo, uint32_t uFlags );
        void Wayland_PresentationFeedback_Discarded( struct wp_presentation_feedback *pFeedback );
        static const wp_presentation_feedback_listener s_PresentationFeedbackListener;
        static constexpr size_t k_uMaxPendingFeedbacks = 64;
        struct Feedback
        {
            struct wp_presentation_feedback *proxy;
            uint64_t commitNs;
            bool composite;
            bool explicitSync;
            FrameInfo_t::GuestFrameTiming guest{};
            uint32_t contentPlane;
            wl_output *syncOutput = nullptr;
        };
        std::vector<Feedback> m_PendingFeedbacks;
        std::optional<Feedback> FinishFeedback( struct wp_presentation_feedback *proxy, const char *result,
            uint64_t presented = 0, uint64_t sequence = 0, uint32_t refresh = 0, uint32_t flags = 0 );

        void UpdateViewport( const FrameInfo_t *pFrameInfo );
        app_viewport::Rect m_Viewport;
        bool m_bCroppingOutput = false;
        bool m_bHostDictated = false;
        app_viewport::Rect m_FloatingOutput;
        app_viewport::Rect m_FloatingViewport;
    };
    const wp_presentation_feedback_listener CWaylandConnector::s_PresentationFeedbackListener =
    {
        .sync_output = WAYLAND_USERDATA_TO_THIS( CWaylandConnector, Wayland_PresentationFeedback_SyncOutput ),
        .presented   = WAYLAND_USERDATA_TO_THIS( CWaylandConnector, Wayland_PresentationFeedback_Presented ),
        .discarded   = WAYLAND_USERDATA_TO_THIS( CWaylandConnector, Wayland_PresentationFeedback_Discarded ),
    };

    class CWaylandFb final : public CBaseBackendFb
    {
    public:
        CWaylandFb( CWaylandBackend *pBackend, wl_buffer *pHostBuffer );
        ~CWaylandFb();

        void OnCompositorAcquire();
        // Explicit attachments use a distinct wl_buffer. A late wl_buffer.release
        // for one must never drop the implicit hold on the other.
        wl_buffer *m_pExplicitBuffer = nullptr;
        uint32_t m_nExplicitUses = 0;
        void OnCompositorRelease();

        // wl_buffer.release arrives once, on the buffer's last unlock, and a
        // commit that attaches it again locks it before the old lock drops,
        // so the flag stays exact for a buffer re-attached while held.
        virtual bool IsHeldByCompositor() const override { return m_bCompositorAcquired || m_nExplicitUses; }

        wl_buffer *GetHostBuffer() const { return m_pHostBuffer; }
        wlr_buffer *GetClientBuffer() const { return m_pClientBuffer; }

        void Wayland_Buffer_Release( wl_buffer *pBuffer );
        static const wl_buffer_listener s_BufferListener;

    private:
        CWaylandBackend *m_pBackend = nullptr;
        wl_buffer *m_pHostBuffer = nullptr;
        wlr_buffer *m_pClientBuffer = nullptr;
        bool m_bCompositorAcquired = false;
    };
    // One outstanding attachment per timeline, even when two surfaces attach
    // the same framebuffer. The host may retire commits in either order.
    class CWaylandReleaseSlot final : public IWaitable
    {
    public:
        ~CWaylandReleaseSlot()
        {
            if ( m_uHandle )
                drmSyncobjDestroy( CTimeline::GetDrmRenderFD(), m_uHandle );
            if ( m_nEvent >= 0 )
                close( m_nEvent ); // also unregisters the fd from epoll
            if ( m_pHostTimeline )
                wp_linux_drm_syncobj_timeline_v1_destroy( m_pHostTimeline );
            DropBuffer();
        }

        bool Init( wp_linux_drm_syncobj_manager_v1 *pManager )
        {
            int drmFd = CTimeline::GetDrmRenderFD();
            int syncFd = -1;
            if ( drmSyncobjCreate( drmFd, 0, &m_uHandle ) != 0 ||
                 drmSyncobjTimelineSignal( drmFd, &m_uHandle, &m_ulPoint, 1 ) != 0 ||
                 drmSyncobjHandleToFD( drmFd, m_uHandle, &syncFd ) != 0 )
                return false;
            m_pHostTimeline = wp_linux_drm_syncobj_manager_v1_import_timeline( pManager, syncFd );
            close( syncFd );
            m_nEvent = eventfd( 0, EFD_CLOEXEC | EFD_NONBLOCK );
            return m_pHostTimeline && m_nEvent >= 0 && g_SteamCompMgrWaiter.AddWaitable( this );
        }

        bool Available() const { return !m_pFb; }
        int GetFD() override { return m_nEvent; }
        void OnPollIn() override
        {
            uint64_t value;
            if ( eventfd_read( m_nEvent, &value ) == 0 )
                DropBuffer();
        }

        bool Attach( wp_linux_drm_syncobj_surface_v1 *pSurface, CWaylandFb *pFb, const FrameInfo_t::Layer_t &layer,
                     wp_linux_drm_syncobj_manager_v1 *pManager, wp_linux_drm_syncobj_timeline_v1 *pCachedAcquire )
        {
            // The previous release (or initial point 1) is already signalled.
            // Only images with proven producer completion can use it as acquire.
            // A guest or local composite can still be rendering. Its timeline
            // must cover this frame. The local one is imported once per backend.
            auto *pAcquire = m_pHostTimeline;
            uint64_t acquire = m_ulPoint;
            if ( layer.acquirePoint )
            {
                pAcquire = pCachedAcquire ? pCachedAcquire :
                    wp_linux_drm_syncobj_manager_v1_import_timeline( pManager, layer.acquirePoint->GetTimeline()->GetSyncobjFd() );
                if ( !pAcquire )
                    return false;
                acquire = layer.acquirePoint->GetPoint();
            }
            defer( if ( pAcquire != m_pHostTimeline && pAcquire != pCachedAcquire ) wp_linux_drm_syncobj_timeline_v1_destroy( pAcquire ) );
            const uint64_t next = m_ulPoint + 1;
            if ( drmSyncobjEventfd( CTimeline::GetDrmRenderFD(), m_uHandle, next, m_nEvent, 0 ) != 0 )
                return false;
            m_pFb = pFb;
            m_pProducerRelease = layer.producerRelease;
            ++pFb->m_nExplicitUses;
            wp_linux_drm_syncobj_surface_v1_set_acquire_point( pSurface, pAcquire, acquire >> 32, uint32_t( acquire ) );
            wp_linux_drm_syncobj_surface_v1_set_release_point( pSurface, m_pHostTimeline, next >> 32, uint32_t( next ) );
            m_ulPoint = next;
            return true;
        }

    private:
        void DropBuffer()
        {
            if ( m_pFb )
                --m_pFb->m_nExplicitUses;
            m_pFb = nullptr;
            m_pProducerRelease.reset();
        }
        int m_nEvent = -1;
        uint64_t m_ulPoint = 1;
        uint32_t m_uHandle = 0;
        wp_linux_drm_syncobj_timeline_v1 *m_pHostTimeline = nullptr;
        Rc<CWaylandFb> m_pFb;
        std::shared_ptr<CReleaseTimelinePoint> m_pProducerRelease;
    };

    const wl_buffer_listener CWaylandFb::s_BufferListener =
    {
        .release = WAYLAND_USERDATA_TO_THIS( CWaylandFb, Wayland_Buffer_Release ),
    };

    class CWaylandInputThread
    {
    public:
        ~CWaylandInputThread();

        bool Init( CWaylandBackend *pBackend );

        void ThreadFunc();

        // This is only shared_ptr because it works nicely
        // with std::atomic, std::any and such and makes it very easy.
        //
        // It could be a std::unique_ptr if you added a mutex,
        // but I didn't seem it worth it.
        template <typename T>
        std::shared_ptr<T> QueueLaunder( T* pObject );

        void SetRelativePointer( bool bRelative );
        void PointerLockActivated() { m_oUnlockedPointerPosition.reset(); }
        // Final once Init returns, before other threads start.
        bool CanWarpPointer() const { return m_pPointerWarp != nullptr; }
        // The next sync sends the position even if the host was last sent the same one.
        void ResyncHostCursor();
        // The input thread holds this shared across every dispatch of its queue,
        // and connector teardown takes it exclusively, so a handler sees either a
        // live proxy or one libwayland has already nulled.
        std::shared_mutex m_mutCursorSurface;
        // The caller holds LockDispatch().
        void ForgetSurfaceLocked( wl_surface *pSurface );

        std::unique_lock<std::shared_mutex> LockDispatch()
        {
            return std::unique_lock{ m_mutCursorSurface };
        }

    private:

        void HandleKey( uint32_t uKey, bool bPressed, xtest_input::KeySource eSource );
        void RunHotkey( uint32_t uKey );
        void ReleaseHeldKeys();
        void ReleaseXTestKeys();
        void QueueKeyboardState( std::vector<uint32_t> released = {}, bool updateModifiers = true );
        void UpdateRelativePointer();
        bool UsesRelativePointerMotion( wl_surface *pSurface ) const;
        struct AbsoluteMotion
        {
            double x, y;
            uint32_t time;
            void Send() const
            {
                wlserver_touchmotion( x, y, 0, time );
                wlserver_touchframe();
            }
        };
        std::optional<AbsoluteMotion> MapAbsoluteMotion( wl_surface *pSurface, wl_fixed_t x, wl_fixed_t y );
        void SyncHostCursor();
        void WarpHostCursor();

        CWaylandBackend *m_pBackend = nullptr;

        CWaiter<4> m_Waiter;
        std::unique_ptr<HostXTestInput> m_pHostXTestInput;
        wl_surface *m_pXTestKeyboardSurface = nullptr;

        std::thread m_Thread;

        uint32_t m_uPointerEnterSerial = 0;
        bool m_bMouseEntered = false;
        bool m_bKeyboardEntered = false;

        wl_event_queue *m_pQueue = nullptr;
        std::shared_ptr<wl_display> m_pDisplayWrapper;

        wl_seat *m_pSeat = nullptr;
        wl_keyboard *m_pKeyboard = nullptr;
        wl_pointer *m_pPointer = nullptr;
        wl_touch *m_pTouch = nullptr;
        zwp_relative_pointer_manager_v1 *m_pRelativePointerManager = nullptr;
        std::atomic<bool> m_bRelativePointerRequested = { false };
        std::atomic<bool> m_bPendingRelativePointerUpdate = { false };
        wp_pointer_warp_v1 *m_pPointerWarp = nullptr;
        std::atomic<bool> m_bHostCursorRefreshRequested = { false };
        std::atomic<bool> m_bHostCursorPending = { false };
        std::mutex m_mutHostCursor;
        std::optional<std::pair<double, double>> m_oHostCursorPosition;
        bool m_bForceHostCursorWarp = false;
        std::optional<std::pair<wl_fixed_t, wl_fixed_t>> m_oLastHostCursorWarp;

        uint32_t m_uFakeTimestamp = 0;

        xkb_context *m_pXkbContext = nullptr;
        std::shared_ptr<const xkb_modifiers::KeymapNames> m_pKeymapNames;

        uint32_t m_uModMask[ GAMESCOPE_WAYLAND_MOD_COUNT ];

        double m_flScrollAccum[2] = { 0.0, 0.0 };
        uint32_t m_uAxisSource = WL_POINTER_AXIS_SOURCE_WHEEL;

		// Cleared by the main thread when the connector that owns the surface
		// goes away, ahead of the surface being destroyed.
		std::atomic<wl_surface *> m_pCurrentCursorSurface = nullptr;

        std::optional<std::pair<wl_fixed_t, wl_fixed_t>> m_oUnlockedPointerPosition;
        std::optional<wl_fixed_t> m_ofPendingCursorX;
        std::optional<wl_fixed_t> m_ofPendingCursorY;

        std::unique_ptr<zwp_relative_pointer_v1, decltype( &zwp_relative_pointer_v1_destroy )>
            m_pRelativePointer{ nullptr, zwp_relative_pointer_v1_destroy };
        xtest_input::KeyboardState m_KeyboardState;
        std::unordered_set<uint32_t> m_uScancodesConsumed;

        std::unordered_map<int32_t, WaylandPlaneState> m_TouchPlaneStates;

        void Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion );
        static const wl_registry_listener s_RegistryListener;

        void Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities );
        void Wayland_Seat_Name( wl_seat *pSeat, const char *pName );
        static const wl_seat_listener s_SeatListener;

        void Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface );
        void Wayland_Pointer_Motion( wl_pointer *pPointer, uint32_t uTime, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Button( wl_pointer *pPointer, uint32_t uSerial, uint32_t uTime, uint32_t uButton, uint32_t uState );
        void Wayland_Pointer_Axis( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis, wl_fixed_t fValue );
        void Wayland_Pointer_Axis_Source( wl_pointer *pPointer, uint32_t uAxisSource );
        void Wayland_Pointer_Axis_Stop( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis );
        void Wayland_Pointer_Axis_Discrete( wl_pointer *pPointer, uint32_t uAxis, int32_t nDiscrete );
        void Wayland_Pointer_Axis_Value120( wl_pointer *pPointer, uint32_t uAxis, int32_t nValue120 );
        void Wayland_Pointer_Frame( wl_pointer *pPointer );
        static const wl_pointer_listener s_PointerListener;

        void Wayland_Keyboard_Keymap( wl_keyboard *pKeyboard, uint32_t uFormat, int32_t nFd, uint32_t uSize );
        void Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys );
        void Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface );
        void Wayland_Keyboard_Key( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uTime, uint32_t uKey, uint32_t uState );
        void Wayland_Keyboard_Modifiers( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uModsDepressed, uint32_t uModsLatched, uint32_t uModsLocked, uint32_t uGroup );
        void Wayland_Keyboard_RepeatInfo( wl_keyboard *pKeyboard, int32_t nRate, int32_t nDelay );
        static const wl_keyboard_listener s_KeyboardListener;

	    void Wayland_RelativePointer_RelativeMotion( zwp_relative_pointer_v1 *pRelativePointer, uint32_t uTimeHi, uint32_t uTimeLo, wl_fixed_t fDx, wl_fixed_t fDy, wl_fixed_t fDxUnaccel, wl_fixed_t fDyUnaccel );
        static const zwp_relative_pointer_v1_listener s_RelativePointerListener;

        void Wayland_Touch_Down( wl_touch *pTouch, uint32_t uSerial, uint32_t uTime, wl_surface *pSurface, int32_t nId, wl_fixed_t fX, wl_fixed_t fY );
        void Wayland_Touch_Up( wl_touch *pTouch, uint32_t uSerial, uint32_t uTime, int32_t nId );
        void Wayland_Touch_Motion( wl_touch *pTouch, uint32_t uTime, int32_t nId, wl_fixed_t fX, wl_fixed_t fY );
        void Wayland_Touch_Frame( wl_touch *pTouch );
        void Wayland_Touch_Cancel( wl_touch *pTouch );
        static const wl_touch_listener s_TouchListener;
    };
    const wl_registry_listener CWaylandInputThread::s_RegistryListener =
    {
        .global        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Registry_Global ),
        .global_remove = WAYLAND_NULL(),
    };
    const wl_seat_listener CWaylandInputThread::s_SeatListener =
    {
        .capabilities = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Seat_Capabilities ),
        .name         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Seat_Name ),
    };
    const wl_pointer_listener CWaylandInputThread::s_PointerListener =
    {
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Leave ),
        .motion        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Motion ),
        .button        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Button ),
        .axis          = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis ),
        .frame         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Frame ),
        .axis_source   = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Source ),
        .axis_stop     = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Stop ),
        .axis_discrete = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Discrete ),
        .axis_value120 = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Pointer_Axis_Value120 ),
    };
    const wl_keyboard_listener CWaylandInputThread::s_KeyboardListener =
    {
        .keymap        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Keymap ),
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Leave ),
        .key           = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Key ),
        .modifiers     = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_Modifiers ),
        .repeat_info   = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Keyboard_RepeatInfo ),
    };
    const zwp_relative_pointer_v1_listener CWaylandInputThread::s_RelativePointerListener =
    {
        .relative_motion = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_RelativePointer_RelativeMotion ),
    };
    const wl_touch_listener CWaylandInputThread::s_TouchListener =
    {
        .down        = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Touch_Down ),
        .up          = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Touch_Up ),
        .motion      = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Touch_Motion ),
        .frame       = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Touch_Frame ),
        .cancel      = WAYLAND_USERDATA_TO_THIS( CWaylandInputThread, Wayland_Touch_Cancel ),
        .shape       = WAYLAND_NULL(),
        .orientation = WAYLAND_NULL(),
    };

    class CWaylandBackend : public CBaseBackend
    {
    public:
        CWaylandBackend();
        ~CWaylandBackend();

        /////////////
        // IBackend
        /////////////

        virtual bool Init() override;
        virtual bool PostInit() override;
        virtual std::span<const char *const> GetInstanceExtensions() const override;
        virtual std::span<const char *const> GetDeviceExtensions( VkPhysicalDevice pVkPhysicalDevice ) const override;
        virtual VkImageLayout GetPresentLayout() const override;
        virtual void GetPreferredOutputFormat( uint32_t *pPrimaryPlaneFormat, uint32_t *pOverlayPlaneFormat ) const override;
        virtual bool ValidPhysicalDevice( VkPhysicalDevice pVkPhysicalDevice ) const override;

        virtual void DirtyState( bool bForce = false, bool bForceModeset = false ) override;
        virtual bool PollState() override;

        void DispatchHostEvents();
        void WakeForFeedback()
        {
            if ( !m_bPacingPending )
                nudge_steamcompmgr();
        }

        virtual uint32_t GetOutputRingDepth() const override
        {
            return std::min( 1u + 3u * std::max( 1u, m_uConnectorCount.load() ), 31u );
        }

        virtual std::shared_ptr<BackendBlob> CreateBackendBlob( const std::type_info &type, std::span<const uint8_t> data ) override;

        virtual PrivateRc<IBackendFb> ImportDmabufToBackend( wlr_dmabuf_attributes *pDmaBuf ) override;
        virtual bool UsesModifiers() const override;
        virtual std::span<const uint64_t> GetSupportedModifiers( uint32_t uDrmFormat ) const override;

        std::optional<uint32_t> GetUntimedHostRefreshCycle( IBackendConnector *pConnector ) const override
        {
            return pConnector ? static_cast<CWaylandConnector *>( pConnector )->HostRefreshCycle() : 0;
        }

        virtual IBackendConnector *GetCurrentConnector() override;
        virtual IBackendConnector *GetConnector( GamescopeScreenType eScreenType ) override;

        virtual bool SupportsPlaneHardwareCursor() const override;

        virtual bool SupportsTearing() const override;
        virtual bool UsesVulkanSwapchain() const override;
        virtual bool SupportsIndependentRefresh() const override { return true; }
        bool SupportsIdleInhibit() const override { return m_pIdleManager != nullptr; }

        virtual bool IsSessionBased() const override;
        virtual bool SupportsExplicitSync() const override;

        virtual bool IsPaused() const override;
        virtual bool IsVisible() const override;

        virtual glm::uvec2 CursorSurfaceSize( glm::uvec2 uvecSize ) const override;
        virtual void HackUpdatePatchedEdid() override;
        virtual bool HostAcceptsHDR10() const override;

        virtual bool UsesVirtualConnectors() override;
        virtual std::shared_ptr<IBackendConnector> CreateVirtualConnector( uint64_t ulVirtualConnectorKey ) override;
    protected:
        virtual void OnBackendBlobDestroyed( BackendBlob *pBlob ) override;

        wl_buffer *CursorInfoToBuffer( const std::shared_ptr<INestedHints::CursorInfo> &info );
        wl_surface *CursorInfoToSurface( const std::shared_ptr<INestedHints::CursorInfo> &info );

        const bool m_bHostXTestInputRequested = []() {
            const char *xtest = getenv("GAMESCOPE_WAYLAND_XTEST_MOUSE");
            return xtest && strcmp(xtest, "1") == 0;
        }();

        std::atomic<bool> m_bHostXTestInputActive = { false };
        bool m_bHostXTestCursorComposited = false;
        std::optional<bool> m_oCursorOverride;
        void SetHostXTestInputActive(bool active)
        {
            m_bHostXTestInputActive = active;
            nudge_steamcompmgr();
        }
        bool CompositesHostXTestCursor() const { return m_bHostXTestInputActive.load() && m_pKeyboardFocusSurface.load(); }

        bool IsPointerLockedOn( wl_surface *pSurface ) const { return m_bPointerLocked && pSurface == m_pLockedSurface; }
        bool ShowsCursorWhileLocked( wl_surface *pSurface ) const { return IsPointerLockedOn( pSurface ) && m_InputThread.CanWarpPointer(); }
        // Whether the focused app's last cursor image has any visible pixel (the input thread reads it).
        bool NestedCursorShown() const { return m_bNestedCursorShown.load(); }
        bool ShouldCompositeCursor( wl_surface *pSurface, bool bForceRelative ) const
        {
            if ( auto forced = CursorCompositionOverride() )
                return *forced;

            // XTEST moves only the nested pointer. Forced grabs also need a
            // nested cursor when the host holds the lock but cannot warp.
            return CompositesHostXTestCursor() ||
                ( bForceRelative && IsPointerLockedOn( pSurface ) && !m_InputThread.CanWarpPointer() );
        }
        void OnPointerLockChanged();

        bool SupportsColorManagement() const;
        bool SupportsWindowsBT2100() const;
        wp_image_description_v1 *GetDefaultImageDescription( GamescopeAppTextureColorspace eColorspace ) const;
        bool SupportsColorspaceOnPlane( GamescopeAppTextureColorspace eColorspace ) const;

        void SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info );
        void CommitCursorSurface();
        void DestroyCursorSurface();
        void SetRelativeMouseMode( wl_surface *pSurface, bool bRelative );
        bool HasRelativeMouseRequest() const { return m_pRequestedRelativeSurface != nullptr; }
        void UpdateRelativeMouseMode();
        void DestroyRelativeMouseMode();
        void SetPointerConfined( wl_surface *pSurface, bool bConfined );
        void UpdateCursor();

        uint32_t GetGlobalFractionalScale() const { return m_uGlobalFractionalScale; }
        void SetGlobalFractionalScale( uint32_t uScale ) { m_uGlobalFractionalScale = uScale; }
        uint32_t GetCursorScale() const { return m_pCursorPlane ? m_pCursorPlane->GetScale() : 120; }

        friend CWaylandConnector;
        friend CWaylandPlane;
        friend CWaylandInputThread;
        friend CWaylandFb;

        wl_display *GetDisplay() const { return m_pDisplay; }
        wl_shm *GetShm() const { return m_pShm; }
        wl_compositor *GetCompositor() const { return m_pCompositor; }
        wp_single_pixel_buffer_manager_v1 *GetSinglePixelBufferManager() const { return m_pSinglePixelBufferManager; }
        wl_subcompositor *GetSubcompositor() const { return m_pSubcompositor; }
        zwp_linux_dmabuf_v1 *GetLinuxDmabuf() const { return m_pLinuxDmabuf; }
        bool SupportsDmabufFeedback() const { return m_pLinuxDmabuf && zwp_linux_dmabuf_v1_get_version( m_pLinuxDmabuf ) >= ZWP_LINUX_DMABUF_V1_GET_SURFACE_FEEDBACK_SINCE_VERSION; }
        xdg_wm_base *GetXDGWMBase() const { return m_pXdgWmBase; }
        wp_viewporter *GetViewporter() const { return m_pViewporter; }
        wp_presentation *GetPresentation() const { return m_pPresentation; }
        frog_color_management_factory_v1 *GetFrogColorManagementFactory() const { return m_pFrogColorMgmtFactory; }
        wp_color_manager_v1 *GetWPColorManager() const { return m_pWPColorManager; }
        // Image descriptions are created through these so that they are born
        // on their own queue, which WaitForImageDescription() dispatches.
        wp_color_manager_v1 *GetImageDescriptionFactory() const { return m_pImageDescriptionFactory; }
        wl_event_queue *GetImageDescriptionQueue() const { return m_pImageDescriptionQueue; }
        bool WaitForImageDescription( wp_image_description_v1 *pImageDescription );
        bool SupportsWPFeature( wp_color_manager_v1_feature eFeature ) const
            { return Algorithm::Contains( m_WPColorManagerFeatures.eFeatures, eFeature ); }
        wp_fractional_scale_manager_v1 *GetFractionalScaleManager() const { return m_pFractionalScaleManager; }
        wp_tearing_control_manager_v1 *GetTearingControlManager() const { return m_pTearingControlManager; }
        wp_content_type_manager_v1 *GetContentTypeManager() const { return m_pContentTypeManager; }
        xdg_toplevel_icon_manager_v1 *GetToplevelIconManager() const { return m_pToplevelIconManager; }
        libdecor *GetLibDecor() const { return m_pLibDecor; }
        xdg_toplevel_tag_manager_v1 *GetToplevelTagManager() const { return m_pToplevelTagManager; }

        void UpdateFullscreenState();

        WaylandOutputInfo *GetOutputInfo( wl_output *pOutput )
        {
            auto iter = m_pOutputs.find( pOutput );
            if ( iter == m_pOutputs.end() )
                return nullptr;

            return &iter->second;
        }

        // The fbs the host holds, so they can be released when it goes away
        // and its wl_buffer.release events never come. steamcompmgr thread only.
        void OnFbAcquired( CWaylandFb *pFb ) { m_HostHeldFbs.push_back( pFb ); }
        void OnFbReleased( CWaylandFb *pFb ) { std::erase( m_HostHeldFbs, pFb ); }
        void ReleaseHostHeldFbs();
        std::unique_ptr<CVulkanCmdBuffer> PrepareComposite();
        void FinishComposite()
        {
            if ( m_ulCompositeSequence )
                vulkan_wait( std::exchange( m_ulCompositeSequence, 0 ), true );
        }
        wl_buffer *ImportHostBuffer( wlr_dmabuf_attributes *pDmaBuf );
        bool SetSyncPoints( CWaylandFb *pFb, const FrameInfo_t::Layer_t &layer, wl_surface *pSurface, wp_linux_drm_syncobj_surface_v1 *&pSyncSurface );

		wl_region *GetEmptyRegion() const { return m_pEmptyRegion; }
        wl_region *GetFullRegion() const { return m_pFullRegion; }
        CWaylandFb *GetBlackFb() const { return m_BlackFb.get(); }

        void OnConnectorCreated( CWaylandConnector *pConnector )
        {
            m_Connectors.push_back( pConnector );
            m_uConnectorCount = m_Connectors.size();
        }

        // The caller holds LockInputDispatch().
        void OnConnectorDestroyed( CWaylandConnector *pConnector )
        {
            wl_surface *pSurface = pConnector->GetToplevelSurface();

            CWaylandConnector *pExpected = pConnector;
            m_pFocusConnector.compare_exchange_strong( pExpected, nullptr );
            std::erase( m_Connectors, pConnector );
            m_uConnectorCount = m_Connectors.size();

            if ( pSurface )
            {
                m_InputThread.ForgetSurfaceLocked( pSurface );
                // A leave queued for a destroyed proxy may arrive with a null
                // surface. Release cursor ownership before destroying it.
                wl_surface *pExpectedSurface = pSurface;
                if ( m_pKeyboardFocusSurface.compare_exchange_strong( pExpectedSurface, nullptr ) )
                    nudge_steamcompmgr();
            }

            if ( pSurface && ( pSurface == m_pRequestedRelativeSurface || pSurface == m_pLockedSurface ) )
            {
                m_pRequestedRelativeSurface = nullptr;
                DestroyRelativeMouseMode();
                m_InputThread.SetRelativePointer( false );
            }

            if ( pSurface && ( pSurface == m_pRequestedConfineSurface || pSurface == m_pConfinedSurface ) )
            {
                m_pRequestedConfineSurface = nullptr;
                DestroyPointerConfine();
            }
        }

        std::unique_lock<std::shared_mutex> LockInputDispatch() { return m_InputThread.LockDispatch(); }

    private:

        void Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion );
        void Wayland_Registry_GlobalRemove( wl_registry *pRegistry, uint32_t uName );
        static const wl_registry_listener s_RegistryListener;

        void Wayland_Modifier( zwp_linux_dmabuf_v1 *pDmabuf, uint32_t uFormat, uint32_t uModifierHi, uint32_t uModifierLo );
        void OnDefaultDmabufFeedback( std::vector<DmabufFeedbackTranche> tranches );

        void Wayland_Output_Geometry( wl_output *pOutput, int32_t nX, int32_t nY, int32_t nPhysicalWidth, int32_t nPhysicalHeight, int32_t nSubpixel, const char *pMake, const char *pModel, int32_t nTransform );
        void Wayland_Output_Mode( wl_output *pOutput, uint32_t uFlags, int32_t nWidth, int32_t nHeight, int32_t nRefresh );
        void Wayland_Output_Done( wl_output *pOutput );
        void Wayland_Output_Scale( wl_output *pOutput, int32_t nFactor );
        void Wayland_Output_Name( wl_output *pOutput, const char *pName );
        void Wayland_Output_Description( wl_output *pOutput, const char *pDescription );
        static const wl_output_listener s_OutputListener;

        void Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities );
        static const wl_seat_listener s_SeatListener;

        void Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY );
        void Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface );
        static const wl_pointer_listener s_PointerListener;

        void Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys );
        void Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface );
        static const wl_keyboard_listener s_KeyboardListener;

		void Wayland_LockedPointer_Locked( zwp_locked_pointer_v1 *pLockedPointer );
		void Wayland_LockedPointer_Unlocked( zwp_locked_pointer_v1 *pLockedPointer );
		static const zwp_locked_pointer_v1_listener s_LockedPointerListener;

        void UpdatePointerConfine();
        void DestroyPointerConfine();

        void Wayland_WPColorManager_SupportedIntent( wp_color_manager_v1 *pWPColorManager, uint32_t uRenderIntent );
        void Wayland_WPColorManager_SupportedFeature( wp_color_manager_v1 *pWPColorManager, uint32_t uFeature );
        void Wayland_WPColorManager_SupportedTFNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uTF );
        void Wayland_WPColorManager_SupportedPrimariesNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uPrimaries );
        void Wayland_WPColorManager_ColorManagerDone( wp_color_manager_v1 *pWPColorManager );
        static const wp_color_manager_v1_listener s_WPColorManagerListener;
        void Wayland_ImageDescription_Failed( wp_image_description_v1 *pImageDescription, uint32_t uCause, const char *pszMessage );
        void Wayland_ImageDescription_Ready( wp_image_description_v1 *pImageDescription, uint32_t uIdentity );
        void Wayland_ImageDescription_Ready2( wp_image_description_v1 *pImageDescription, uint32_t uIdentityHi, uint32_t uIdentityLo );
        static const wp_image_description_v1_listener s_ImageDescriptionListener;

        void Wayland_DataSource_Send( struct wl_data_source *pSource, const char *pMime, int nFd );
        void Wayland_DataSource_Cancelled( struct wl_data_source *pSource );
        static const wl_data_source_listener s_DataSourceListener;

        void Wayland_PrimarySelectionSource_Send( struct zwp_primary_selection_source_v1 *pSource, const char *pMime, int nFd );
        void Wayland_PrimarySelectionSource_Cancelled( struct zwp_primary_selection_source_v1 *pSource );
        static const zwp_primary_selection_source_v1_listener s_PrimarySelectionSourceListener;

        wl_display *m_pDisplay = nullptr;
        wl_registry *m_pRegistry = nullptr;
        bool m_bRegistryInitialized = false;
        bool m_bPacingPending = false;
        wl_shm *m_pShm = nullptr;
        wl_compositor *m_pCompositor = nullptr;
        wp_single_pixel_buffer_manager_v1 *m_pSinglePixelBufferManager = nullptr;
        wl_subcompositor *m_pSubcompositor = nullptr;
        zwp_linux_dmabuf_v1 *m_pLinuxDmabuf = nullptr;
        // Lives through the startup roundtrips only.
        std::unique_ptr<CWaylandDmabufFeedback> m_pDefaultDmabufFeedback;
        xdg_wm_base *m_pXdgWmBase = nullptr;
        wp_viewporter *m_pViewporter = nullptr;
		wl_region *m_pEmptyRegion = nullptr;
        wl_region *m_pFullRegion = nullptr;
        Rc<CWaylandFb> m_BlackFb;
        PrivateRc<CWaylandFb> m_pOwnedBlackFb;
        PrivateRc<CVulkanTexture> m_pBlackTexture;
        wp_linux_drm_syncobj_manager_v1 *m_pSyncManager = nullptr;
        bool m_bSyncFailed = false;
        bool m_bCompositeSyncFailed = false;
        std::shared_ptr<CAcquireTimelinePoint> m_pCompositeAcquire;
        wp_linux_drm_syncobj_timeline_v1 *m_pHostCompositeTimeline = nullptr;
        uint64_t m_ulCompositeSequence = 0;
        std::vector<std::unique_ptr<CWaylandReleaseSlot>> m_ReleaseSlots;
        std::vector<CWaylandFb *> m_HostHeldFbs;
        wp_presentation *m_pPresentation = nullptr;
        clockid_t m_nPresentationClock = -1;
        std::unique_ptr<FILE, decltype( []( FILE *file ){ fclose( file ); } )> m_pFrameLog;
        frog_color_management_factory_v1 *m_pFrogColorMgmtFactory = nullptr;
        wp_color_manager_v1 *m_pWPColorManager = nullptr;
        wl_event_queue *m_pImageDescriptionQueue = nullptr;
        wp_color_manager_v1 *m_pImageDescriptionFactory = nullptr;
        using ImageDescription = std::unique_ptr<wp_image_description_v1, decltype( &wp_image_description_v1_destroy )>;
        ImageDescription m_pDefaultHDR10{ nullptr, wp_image_description_v1_destroy };
        ImageDescription m_pWindowsScRGB{ nullptr, wp_image_description_v1_destroy };
        enum class ImageDescriptionStatus { Pending, Ready, Failed };
        wp_image_description_v1 *m_pAwaitedImageDescription = nullptr;
        ImageDescriptionStatus m_eAwaitedImageDescriptionStatus = ImageDescriptionStatus::Pending;
        zwp_pointer_constraints_v1 *m_pPointerConstraints = nullptr;
        zwp_relative_pointer_manager_v1 *m_pRelativePointerManager = nullptr;
        wp_fractional_scale_manager_v1 *m_pFractionalScaleManager = nullptr;
        wp_tearing_control_manager_v1 *m_pTearingControlManager = nullptr;
        wp_content_type_manager_v1 *m_pContentTypeManager = nullptr;
        zwp_idle_inhibit_manager_v1 *m_pIdleManager = nullptr;
        uint32_t m_uIdleManagerName = 0;
        xdg_toplevel_icon_manager_v1 *m_pToplevelIconManager = nullptr;
        xdg_toplevel_tag_manager_v1 *m_pToplevelTagManager = nullptr;

        // TODO: Restructure and remove the need for this.
        std::atomic<CWaylandConnector *> m_pFocusConnector;
        std::vector<CWaylandConnector *> m_Connectors;
        std::atomic<uint32_t> m_uConnectorCount = { 0 };

        wl_data_device_manager *m_pDataDeviceManager = nullptr;
        wl_data_device *m_pDataDevice = nullptr;
        std::shared_ptr<std::string> m_pClipboard = nullptr;

        zwp_primary_selection_device_manager_v1 *m_pPrimarySelectionDeviceManager = nullptr;
        zwp_primary_selection_device_v1 *m_pPrimarySelectionDevice = nullptr;
        std::shared_ptr<std::string> m_pPrimarySelection = nullptr;

        struct
        {
            std::vector<wp_color_manager_v1_primaries> ePrimaries;
            std::vector<wp_color_manager_v1_transfer_function> eTransferFunctions;
            std::vector<wp_color_manager_v1_render_intent> eRenderIntents;
            std::vector<wp_color_manager_v1_feature> eFeatures;

            bool bSupportsWindowsBT2100 = false;
        } m_WPColorManagerFeatures;

        std::unordered_map<wl_output *, WaylandOutputInfo> m_pOutputs;

        libdecor *m_pLibDecor = nullptr;

        wl_seat *m_pSeat = nullptr;
        wl_keyboard *m_pKeyboard = nullptr;
        wl_pointer *m_pPointer = nullptr;
        wl_touch *m_pTouch = nullptr;
        // The lock proxy is created and destroyed on the backend thread,
        // but its events are dispatched in order with pointer input.
        std::mutex m_mutLockedPointer;
        std::atomic<bool> m_bPointerLockChanged = { false };
        zwp_locked_pointer_v1 *m_pLockedPointer = nullptr;
		std::atomic<bool> m_bPointerLocked = { false };
        std::atomic<wl_surface *> m_pLockedSurface = { nullptr };
        wl_surface *m_pRequestedRelativeSurface = nullptr;
        zwp_relative_pointer_v1 *m_pRelativePointer = nullptr;
        wl_surface *m_pRequestedConfineSurface = nullptr;
        zwp_confined_pointer_v1 *m_pConfinedPointer = nullptr;
        wl_surface *m_pConfinedSurface = nullptr;

        bool m_bCanUseModifiers = false;
        std::unordered_map<uint32_t, std::vector<uint64_t>> m_FormatModifiers;
        std::unordered_map<uint32_t, wl_buffer *> m_ImportedFbs;

        uint32_t m_uPointerEnterSerial = 0;
        CWaylandPlane *m_pCursorPlane = nullptr;
        uint32_t m_uKeyboardEnterSerial = 0;
        CWaylandSelection m_Selection{ [this] { return m_pKeyboardFocusSurface.load() != nullptr; } };
        std::atomic<wl_surface *> m_pKeyboardFocusSurface = { nullptr };

        uint32_t m_uGlobalFractionalScale = 120;

        std::shared_ptr<INestedHints::CursorInfo> m_pCursorInfo;
        std::atomic<bool> m_bNestedCursorShown = { false };
        wl_surface *m_pCursorSurface = nullptr;
        wp_viewport *m_pCursorViewport = nullptr;
        std::shared_ptr<INestedHints::CursorInfo> m_pDefaultCursorInfo;
        wl_surface *m_pDefaultCursorSurface = nullptr;

        // Stop dispatch and drain queued input before its backend state goes away.
        CWaylandInputThread m_InputThread;
    };
    const wl_registry_listener CWaylandBackend::s_RegistryListener =
    {
        .global        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Registry_Global ),
        .global_remove = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Registry_GlobalRemove ),
    };
    const wl_output_listener CWaylandBackend::s_OutputListener =
    {
        .geometry    = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Geometry ),
        .mode        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Mode ),
        .done        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Done ),
        .scale       = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Scale ),
        .name        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Name ),
        .description = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Output_Description ),
    };
    const wl_seat_listener CWaylandBackend::s_SeatListener =
    {
        .capabilities = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Seat_Capabilities ),
        .name         = WAYLAND_NULL(),
    };
    const wl_pointer_listener CWaylandBackend::s_PointerListener =
    {
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Pointer_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Pointer_Leave ),
        .motion        = WAYLAND_NULL(),
        .button        = WAYLAND_NULL(),
        .axis          = WAYLAND_NULL(),
        .frame         = WAYLAND_NULL(),
        .axis_source   = WAYLAND_NULL(),
        .axis_stop     = WAYLAND_NULL(),
        .axis_discrete = WAYLAND_NULL(),
        .axis_value120 = WAYLAND_NULL(),
    };
    const wl_keyboard_listener CWaylandBackend::s_KeyboardListener =
    {
        .keymap        = WAYLAND_NULL(),
        .enter         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Keyboard_Enter ),
        .leave         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Keyboard_Leave ),
        .key           = WAYLAND_NULL(),
        .modifiers     = WAYLAND_NULL(),
        .repeat_info   = WAYLAND_NULL(),
    };
	const zwp_locked_pointer_v1_listener CWaylandBackend::s_LockedPointerListener =
	{
		.locked        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_LockedPointer_Locked ),
		.unlocked      = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_LockedPointer_Unlocked ),
	};

    const wp_color_manager_v1_listener CWaylandBackend::s_WPColorManagerListener
    {
        .supported_intent          = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedIntent ),
        .supported_feature         = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedFeature ),
        .supported_tf_named        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedTFNamed ),
        .supported_primaries_named = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_SupportedPrimariesNamed ),
        .done        = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_WPColorManager_ColorManagerDone ),
    };
    const wp_image_description_v1_listener CWaylandBackend::s_ImageDescriptionListener =
    {
        .failed = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_ImageDescription_Failed ),
        .ready  = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_ImageDescription_Ready ),
        .ready2 = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_ImageDescription_Ready2 ),
    };
    const wl_data_source_listener CWaylandBackend::s_DataSourceListener =
    {
        .target             = WAYLAND_NULL(),
        .send               = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataSource_Send ),
        .cancelled          = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_DataSource_Cancelled ),
        .dnd_drop_performed = WAYLAND_NULL(),
        .dnd_finished       = WAYLAND_NULL(),
        .action             = WAYLAND_NULL(),
    };
    const zwp_primary_selection_source_v1_listener CWaylandBackend::s_PrimarySelectionSourceListener =
    {
        .send      = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_PrimarySelectionSource_Send ),
        .cancelled = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_PrimarySelectionSource_Cancelled ),
    };

    //////////////////
    // CWaylandFb
    //////////////////

    CWaylandFb::CWaylandFb( CWaylandBackend *pBackend, wl_buffer *pHostBuffer )
        : CBaseBackendFb()
        , m_pBackend     { pBackend }
        , m_pHostBuffer  { pHostBuffer }
    {
        wl_buffer_add_listener( pHostBuffer, &s_BufferListener, this );
    }

    CWaylandFb::~CWaylandFb()
    {
        if ( m_pExplicitBuffer )
            wl_buffer_destroy( m_pExplicitBuffer );
        // I own the pHostBuffer.
        wl_buffer_destroy( m_pHostBuffer );
        m_pHostBuffer = nullptr;
    }

    void CWaylandFb::OnCompositorAcquire()
    {
        // If the compositor has acquired us, track that
        // and increment the ref count.
        if ( !m_bCompositorAcquired )
        {
            m_bCompositorAcquired = true;
            AddRef();
            m_pBackend->OnFbAcquired( this );
        }
    }

    void CWaylandFb::OnCompositorRelease()
    {
        // Compositor has released us, decrement rc.
        //assert( m_bCompositorAcquired );

        if ( m_bCompositorAcquired )
        {
            m_bCompositorAcquired = false;
            m_pBackend->OnFbReleased( this );
            Release();
        }
        else
        {
            xdg_log.debugf( "Compositor released us but we were not acquired. Oh no." );
        }
    }

    void CWaylandFb::Wayland_Buffer_Release( wl_buffer *pBuffer )
    {
        assert( m_pHostBuffer );
        assert( m_pHostBuffer == pBuffer );

        xdg_log.debugf( "buffer_release: %p", pBuffer );

        if ( this == m_pBackend->GetBlackFb() )
            return;

        OnCompositorRelease();
    }

    //////////////////
    // CWaylandConnector
    //////////////////

    CWaylandConnector::CWaylandConnector( CWaylandBackend *pBackend, uint64_t ulVirtualConnectorKey )
        : CBaseBackendConnector{ ulVirtualConnectorKey }
        , m_pBackend( pBackend )
        , m_Planes{ this, this, this, this, this, this, this, this, this }
    {
        m_HDRInfo.bAlwaysPatchEdid = true;
        m_HDRInfo.bContentDrivenHDR = true;
        m_pBackend->OnConnectorCreated( this );
    }

    CWaylandConnector::~CWaylandConnector()
    {
        std::unique_lock dispatchLock = m_pBackend->LockInputDispatch();
        m_bVisible = false;
        UpdateIdleInhibit();
        m_pBackend->OnConnectorDestroyed( this );
        // Destroying the proxy also drops any event libwayland has queued for
        // it, so no callback can reach this connector after here.
        while ( !m_PendingFeedbacks.empty() )
            FinishFeedback( m_PendingFeedbacks.back().proxy, "shutdown" );
        for ( CWaylandPlane &plane : m_Planes )
            plane.Shutdown();
    }

    bool CWaylandConnector::UpdateEdid()
    {
        m_FakeEdid = GenerateSimpleEdid( g_nNestedWidth, g_nNestedHeight );

        return true;
    }

    bool CWaylandConnector::Init()
    {
        for ( uint32_t i = 0; i < std::size( m_Planes ); i++ )
        {
            bool bSuccess = m_Planes[i].Init( i == 0 ? nullptr : &m_Planes[0], i == 0 ? nullptr : &m_Planes[ i - 1 ] );
            if ( !bSuccess )
                return false;
        }

        if ( g_bFullscreen )
        {
            m_bDesiredFullscreenState = true;
            g_bFullscreen = false;
            UpdateFullscreenState();
        }

        UpdateEdid();
        m_pBackend->HackUpdatePatchedEdid();

        // A newly created connector may never receive pointer focus.
        if ( g_bForceRelativeMouse && !m_pBackend->HasRelativeMouseRequest() )
            this->SetRelativeMouseMode( true );

        return true;
    }

    void CWaylandConnector::SetFullscreen( bool bFullscreen )
    {
        m_bDesiredFullscreenState = bFullscreen;
    }

    void CWaylandConnector::UpdateFullscreenState()
    {
        if ( m_bDesiredFullscreenState != g_bFullscreen )
        {
            if ( m_bDesiredFullscreenState )
                libdecor_frame_set_fullscreen( m_Planes[0].GetFrame(), nullptr );
            else
                libdecor_frame_unset_fullscreen( m_Planes[0].GetFrame() );

            g_bFullscreen = m_bDesiredFullscreenState;
        }
    }

    void CWaylandConnector::UpdateViewport( const FrameInfo_t *pFrameInfo )
    {
        std::optional<app_viewport::Rect> oApp;
        if ( g_bTrackAppSize && pFrameInfo && !( m_Planes[0].GetWindowState() & k_uHostDictatedWindowStates ) )
        {
            // During a fade layer 0 is the outgoing window's cached texture and
            // layer 1 the incoming window; size to the one that stays. With no
            // window to fade to, layer 1 is an overlay, which its zpos tells apart.
            const int nAppLayer = ( pFrameInfo->bFadingOut && pFrameInfo->layers.count() >= 2 &&
                                    pFrameInfo->layers.get( 1 ).zpos == g_zposBase ) ? 1 : 0;
            if ( pFrameInfo->layers.count() > nAppLayer && pFrameInfo->layers.get( nAppLayer ).tex != nullptr )
                oApp = pFrameInfo->layers.get( nAppLayer ).OutputRect();
        }

        const app_viewport::Rect output{ 0, 0, g_nOutputWidth, g_nOutputHeight };
        const app_viewport::Rect viewport = app_viewport::ComputeViewport( oApp, output.uWidth, output.uHeight );
        // A host-dictated resize moves the output without moving the viewport,
        // so this is settled before the unchanged-viewport early return.
        m_bCroppingOutput = oApp.has_value() && viewport != output;
        if ( viewport == m_Viewport )
            return;

        if ( cv_track_app_size_debug )
            xdg_log.infof( "track-app-size: viewport %d,%d %ux%u -> %d,%d %ux%u",
                m_Viewport.nX, m_Viewport.nY, m_Viewport.uWidth, m_Viewport.uHeight,
                viewport.nX, viewport.nY, viewport.uWidth, viewport.uHeight );

        const bool bSizeChanged = viewport.uWidth != m_Viewport.uWidth || viewport.uHeight != m_Viewport.uHeight;
        m_Viewport = viewport;
        if ( bSizeChanged )
            m_Planes[0].SetNeedsDecorCommit();
    }

    std::optional<app_viewport::Rect> CWaylandConnector::OnHostConfigure( bool bHostDictated, uint32_t uConfiguredWidth, uint32_t uConfiguredHeight )
    {
        const app_viewport::HostConfigureResult result = app_viewport::DecideHostConfigure(
            app_viewport::HostConfigureState{ m_bHostDictated, m_FloatingOutput, m_FloatingViewport, m_Viewport },
            app_viewport::HostConfigureInput{ bHostDictated, { 0, 0, uConfiguredWidth, uConfiguredHeight },
                { 0, 0, g_nOutputWidth, g_nOutputHeight }, g_bTrackAppSize } );

        m_bHostDictated = result.state.bHostDictated;
        m_FloatingOutput = result.state.floatingOutput;
        m_FloatingViewport = result.state.floatingViewport;
        m_Viewport = result.state.viewport;

        if ( result.eAction == app_viewport::HostConfigureAction::RestoreFloating )
            m_bCroppingOutput = result.bCroppingOutput;

        if ( result.eAction == app_viewport::HostConfigureAction::KeepOutput )
            return std::nullopt;
        return result.outputToAdopt;
    }

    int CWaylandConnector::Present( const FrameInfo_t *pFrameInfo, bool bAsync )
    {
        // Dispatch pending host events before the frame is sized, not during
        // it: a libdecor configure changes the output size and the viewport,
        // and everything below is laid out against one snapshot of both. A
        // configure that lands here has already missed the loop's size latch:
        // the composite would cover the latched size while the output images
        // it makes on first use take the new one, so drop the frame and let the
        // next iteration latch again.
        m_pBackend->DispatchHostEvents();

        if ( g_nOutputWidth != currentOutputWidth || g_nOutputHeight != currentOutputHeight )
            return -EAGAIN;

        UpdateFullscreenState();
        // A hidden window keeps the viewport it had: recomputing it with no app
        // layer sizes the host window back to the whole output, and to the app
        // again on the next visible frame.
        if ( m_bVisible )
            UpdateViewport( pFrameInfo );
        m_Planes[0].SetTearingHint( bAsync );
        const app_viewport::Rect frameViewport = GetViewport();

        bool bNeedsFullComposite = false;
        uint32_t firstGuestPlane = 0;
        if ( pFrameInfo->presentation )
            *pFrameInfo->presentation = {};

        if ( !m_bVisible )
        {
            for ( CWaylandPlane &plane : m_Planes )
                plane.Present( nullptr, frameViewport );
        }
        else
        {
            // TODO: Dedupe some of this composite check code between us and drm.cpp
            bool bLayer0ScreenSize = close_enough(pFrameInfo->layers.get( 0 ).scale.x, 1.0f) && close_enough(pFrameInfo->layers.get( 0 ).scale.y, 1.0f);

            GamescopeUpscaleFilter eLayer0Filter = pFrameInfo->layers.get( 0 ).filter;
            bool bNeedsCompositeFromFilter = ( eLayer0Filter == GamescopeUpscaleFilter::NEAREST ||
                                               eLayer0Filter == GamescopeUpscaleFilter::PIXEL ) && !bLayer0ScreenSize;

            bNeedsFullComposite |= cv_composite_force;
            bNeedsFullComposite |= pFrameInfo->useFSRLayer0;
            bNeedsFullComposite |= pFrameInfo->useNISLayer0;
            bNeedsFullComposite |= pFrameInfo->useSGSRLayer0;
            bNeedsFullComposite |= pFrameInfo->blurLayer0;
            bNeedsFullComposite |= bNeedsCompositeFromFilter;
            bNeedsFullComposite |= g_bColorSliderInUse;
            bNeedsFullComposite |= pFrameInfo->bFadingOut;
            bNeedsFullComposite |= !g_reshade_effect.empty();

            for ( int i = 0; i < pFrameInfo->layers.count(); i++ )
            {
                const auto &layer = pFrameInfo->layers.get( i );
                bNeedsFullComposite |= layer.viewport.Transformed();
                bNeedsFullComposite |= layer.tex && ( !layer.tex->GetBackendFb() || layer.opacity != 1.0f );
                if ( layer.acquirePoint && ( !cv_wayland_explicit_sync || !m_pBackend->m_pSyncManager || m_pBackend->m_bSyncFailed ) )
                    bNeedsFullComposite = true; // Vulkan consumes the pending acquire.
            }

            if ( g_bOutputHDREnabled )
                bNeedsFullComposite |= g_bHDRItmEnable;

            for ( int i = 0; i < pFrameInfo->layers.count(); i++ )
                bNeedsFullComposite |= !m_pBackend->SupportsColorspaceOnPlane( pFrameInfo->layers.get( i ).colorspace );

            bNeedsFullComposite |= !!(g_uCompositeDebug & CompositeDebugFlag::Heatmap);

            if ( !bNeedsFullComposite )
            {
                bool bNeedsBacking = true;
                if ( pFrameInfo->layers.count() >= 1 )
                {
                    const auto &layer = pFrameInfo->layers.get( 0 );
                    // The toplevel has no subsurface position. Its clipped buffer
                    // must start at the viewport origin and fill the whole window.
                    bNeedsBacking = layer.tex == nullptr || !layer.isOpaque() ||
                                    !layer.OutputRect().Contains( frameViewport );
                }

                uint32_t uCurrentPlane = 0;
                if ( bNeedsBacking )
                {
                    CWaylandPlane *pPlane = &m_Planes[uCurrentPlane++];
                    const auto backing = pPlane->Present(
                        WaylandPlaneState
                        {
                            .pBuffer     = m_pBackend->GetBlackFb()->GetHostBuffer(),
                            .nOutputX    = frameViewport.nX,
                            .nOutputY    = frameViewport.nY,
                            .flSrcWidth  = 1.0,
                            .flSrcHeight = 1.0,
                            .nDstWidth   = int32_t( frameViewport.uWidth ),
                            .nDstHeight  = int32_t( frameViewport.uHeight ),
                            .eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU,
                            .bOpaque     = true,
                            .uFractionalScale = pPlane->GetScale(),
                        } );
                    if ( backing != CWaylandPlane::Attachment::Retry )
                        m_IdlePlanes.SetPlane( 0, nullptr );
                }

                firstGuestPlane = uCurrentPlane;
                ScanoutTrancheForwarder::Plane scanoutPlanes[std::size( m_Planes )];
                for ( int i = 0; uCurrentPlane < std::size( m_Planes ); i++ )
                {
                    const auto *layer = i < pFrameInfo->layers.count() ? &pFrameInfo->layers.get( i ) : nullptr;
                    const auto attachment = m_Planes[uCurrentPlane++].Present( layer, frameViewport, &scanoutPlanes[i] );
                    // A retry keeps the previous buffer on this host plane.
                    if ( attachment == CWaylandPlane::Attachment::Attached && layer )
                        m_IdlePlanes.SetPlane( uCurrentPlane - 1, layer->surface );
                    else if ( attachment != CWaylandPlane::Attachment::Retry )
                        m_IdlePlanes.SetPlane( uCurrentPlane - 1, nullptr );
                    if ( pFrameInfo->presentation && layer && layer->WantsPresentation() && layer->opacity > 0.0f )
                    {
                        if ( attachment == CWaylandPlane::Attachment::Attached )
                            pFrameInfo->presentation->sampled |= 1u << i;
                        else if ( attachment == CWaylandPlane::Attachment::Retry )
                            pFrameInfo->presentation->retry |= 1u << i;
                    }
                }

                auto offers = m_ScanoutTranches.Forward( scanoutPlanes );
                if ( !offers.empty() )
                {
                    wlserver_emit( [offers = std::move( offers )]
                    {
                        for ( const auto &offer : offers )
                            wlserver_forward_scanout_feedback( offer.surface, offer.oTranche ? &*offer.oTranche : nullptr );
                    } );
                }
            }
            else
            {
                // The host keeps displaying the previous frame until a slot is released.
                if ( !vulkan_output_ring_rotate_to_free_slot() && cv_wayland_output_ring_backpressure )
                    return -EAGAIN;

                auto command = m_pBackend->PrepareComposite();
                const bool forwardAcquire = command != nullptr;
                std::optional oCompositeResult = vulkan_composite( (FrameInfo_t *)pFrameInfo, nullptr, false,
                                                                   nullptr, true, std::move( command ) );

                if ( !oCompositeResult )
                {
                    xdg_log.errorf( "vulkan_composite failed" );
                    return -EINVAL;
                }

                FrameInfo_t::Layer_t compositeLayer{};
                if ( forwardAcquire )
                {
                    m_pBackend->m_ulCompositeSequence = *oCompositeResult;
                    compositeLayer.acquirePoint = m_pBackend->m_pCompositeAcquire;
                }
                else
                {
                    vulkan_wait( *oCompositeResult, true );
                    compositeLayer.contentsReady = true;
                }
                compositeLayer.scale.x = 1.0;
                compositeLayer.scale.y = 1.0;
                compositeLayer.opacity = 1.0;
                compositeLayer.zpos = g_zposBase;
                compositeLayer.tex = vulkan_get_last_output_image( false, false );
                compositeLayer.applyColorMgmt = false;

                compositeLayer.filter = GamescopeUpscaleFilter::NEAREST;
                compositeLayer.ctm = nullptr;
                compositeLayer.colorspace = pFrameInfo->outputEncodingEOTF == EOTF_PQ ? GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ : GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

                const auto attachment = m_Planes[0].Present( &compositeLayer, frameViewport );
                uint32_t exposed = 0;
                const uint32_t visible = pFrameInfo->VisibleFeedbackLayers( frameViewport, &exposed );
                if ( attachment == CWaylandPlane::Attachment::Attached )
                    m_IdlePlanes.SetComposite( exposed, [&]( size_t i ) -> const auto & { return pFrameInfo->layers.get( i ).surface; } );
                else if ( attachment != CWaylandPlane::Attachment::Retry )
                    m_IdlePlanes.SetPlane( 0, nullptr );
                if ( pFrameInfo->presentation )
                {
                    if ( attachment == CWaylandPlane::Attachment::Attached )
                        pFrameInfo->presentation->sampled = visible;
                    else if ( attachment == CWaylandPlane::Attachment::Retry )
                        pFrameInfo->presentation->retry = visible;
                }

                for ( size_t i = 1; i < std::size( m_Planes ); i++ )
                {
                    m_Planes[i].Present( nullptr, frameViewport );
                    m_IdlePlanes.SetPlane( i, nullptr );
                }
            }
        }

        uint32_t exposedPlanes = 0;
        const bool directFeedback = pFrameInfo->presentation && !bNeedsFullComposite;
        const uint32_t previousContentPlane = m_uContentPlane;
        RequestPresentationFeedback( NestedContentPlane( m_Planes, &exposedPlanes ) );
        m_uExposed = exposedPlanes;
        UpdateIdleInhibit();
        if ( directFeedback )
            pFrameInfo->presentation->sampled &= exposedPlanes >> firstGuestPlane;

        m_PendingFeedbacks.back().composite = bNeedsFullComposite;
        // Only a single visible image has an unambiguous guest-to-host join.
        // Guest timestamps are monotonic. Other host clock domains cannot be subtracted.
        if ( pFrameInfo->baseFrame.id && m_pBackend->m_pFrameLog && m_pBackend->m_nPresentationClock == CLOCK_MONOTONIC &&
             m_bVisible && pFrameInfo->layers.count() == 1 )
        {
            const auto state = m_Planes[m_uContentPlane].GetCurrentState();
            if ( state && state->pBuffer != m_pBackend->GetBlackFb()->GetHostBuffer() )
                m_PendingFeedbacks.back().guest = pFrameInfo->baseFrame;
        }
        for ( int i = int( std::size( m_Planes ) ) - 1; i >= 0; i-- )
        {
            if ( i == 0 && m_pBackend->m_pFrameLog )
            {
                timespec now{};
                if ( clock_gettime( m_pBackend->m_nPresentationClock, &now ) == 0 )
                    m_PendingFeedbacks.back().commitNs = uint64_t( now.tv_sec ) * 1'000'000'000 + now.tv_nsec;
            }
            m_Planes[i].Commit();
        }

        wl_display_flush( m_pBackend->GetDisplay() );
        // Let the host queue the frame during the draw. Retire the same
        // submission before measuring draw time or reusing any resources.
        m_pBackend->FinishComposite();
        if ( previousContentPlane != m_uContentPlane )
            m_Planes[m_uContentPlane].ApplyPreferredColor();

        m_bWasCompositing = bNeedsFullComposite;
        if ( this == m_pBackend->GetCurrentConnector() )
        {
            GetVBlankTimer().UpdateWasCompositing( bNeedsFullComposite );
            const uint64_t wake = pFrameInfo->ulPaintWake;
            const uint64_t elapsed = get_time_in_nanos() - ( wake ? wake : g_SteamCompMgrVBlankTime.ulWakeupTime );
            GetVBlankTimer().UpdateLastDrawTime( elapsed, wake ? std::optional{ elapsed } : std::nullopt );
        }

        m_pBackend->DispatchHostEvents();

        return 0;
    }

    bool CWaylandConnector::IsVRRPresentPending( uint64_t now )
    {
        return now < m_ulFeedbackDeadline && m_bVisible && NestedFeedbackOnOutput( m_Planes, m_uContentPlane );
    }

    void CWaylandConnector::RequestPresentationFeedback( uint32_t uContentPlane )
    {
        if ( m_uContentPlane != uContentPlane )
            m_pSyncOutput = nullptr;
        m_uContentPlane = uContentPlane;
        struct wp_presentation_feedback *pFeedback = wp_presentation_feedback( m_pBackend->GetPresentation(), m_Planes[m_uContentPlane].GetSurface() );
        wp_presentation_feedback_add_listener( pFeedback, &s_PresentationFeedbackListener, this );
        m_PendingFeedbacks.push_back( { .proxy = pFeedback, .explicitSync = m_Planes[uContentPlane].UsesExplicitSync(), .contentPlane = uContentPlane } );
        ++m_PresentFeedback.m_uQueuedPresents;
        // An occluded surface may receive neither a leave nor feedback until replaced.
        // Allow a replacement after 100 ms even if the host still lists an output.
        m_ulFeedbackDeadline = get_time_in_nanos() + 100'000'000;

        if ( m_PendingFeedbacks.size() > k_uMaxPendingFeedbacks )
        {
            static bool s_bWarnedPendingFeedbacks = false;
            if ( !s_bWarnedPendingFeedbacks )
            {
                s_bWarnedPendingFeedbacks = true;
                xdg_log.errorf( "More than %zu presentation feedbacks are outstanding. Dropping the oldest.", k_uMaxPendingFeedbacks );
            }

            FinishFeedback( m_PendingFeedbacks.front().proxy, "overflow" );
        }
    }

    GamescopeScreenType CWaylandConnector::GetScreenType() const
    {
        return gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL;
    }
    GamescopePanelOrientation CWaylandConnector::GetCurrentOrientation() const
    {
        return GAMESCOPE_PANEL_ORIENTATION_0;
    }
    bool CWaylandConnector::SupportsHDR() const
    {
        return GetHDRInfo().IsHDR10();
    }
    bool CWaylandConnector::IsHDRActive() const
    {
        // XXX: blah
        return false;
    }
    const BackendConnectorHDRInfo &CWaylandConnector::GetHDRInfo() const
    {
        return m_HDRInfo;
    }
    bool CWaylandConnector::IsVRRActive() const
    {
        return cv_adaptive_sync && HostCompositorIsCurrentlyVRR();
    }
    std::span<const BackendMode> CWaylandConnector::GetModes() const
    {
        return std::span<const BackendMode>{};
    }

    bool CWaylandConnector::SupportsVRR() const
    {
        return CurrentDisplaySupportsVRR();
    }

    std::span<const uint8_t> CWaylandConnector::GetRawEDID() const
    {
        return std::span<const uint8_t>{ m_FakeEdid.begin(), m_FakeEdid.end() };
    }
    std::span<const uint32_t> CWaylandConnector::GetValidDynamicRefreshRates() const
    {
        return std::span<const uint32_t>{};
    }

    void CWaylandConnector::GetNativeColorimetry(
        bool bHDR10,
        displaycolorimetry_t *displayColorimetry, EOTF *displayEOTF,
        displaycolorimetry_t *outputEncodingColorimetry, EOTF *outputEncodingEOTF ) const
    {
        *displayColorimetry = m_DisplayColorimetry;
        *displayEOTF = EOTF_Gamma22;

        if ( bHDR10 && GetHDRInfo().IsHDR10() )
        {
            // For HDR10 output, expected content colorspace != native colorspace.
            *outputEncodingColorimetry = displaycolorimetry_2020;
            *outputEncodingEOTF = GetHDRInfo().eOutputEncodingEOTF;
        }
        else
        {
            // We always use default 'perceptual' intent, so
            // this should be correct for SDR content.
            *outputEncodingColorimetry = m_DisplayColorimetry;
            *outputEncodingEOTF = EOTF_Gamma22;
        }
    }


    void CWaylandConnector::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
    {
        m_pBackend->SetCursorImage( std::move( info ) );
    }
    bool CWaylandConnector::ShouldPaintCursor( bool bForceRelative )
    {
        return m_pBackend->ShouldCompositeCursor( GetToplevelSurface(), bForceRelative );
    }
    void CWaylandConnector::SetPointerConfined( bool bConfined )
    {
        m_pBackend->SetPointerConfined( GetToplevelSurface(), bConfined );
    }
    void CWaylandConnector::SetRelativeMouseMode( bool bRelative )
    {
        m_pBackend->SetRelativeMouseMode( GetToplevelSurface(), bRelative );
    }
    void CWaylandConnector::UpdateIdleInhibit()
    {
        const bool inhibit = m_bVisible && m_pBackend->SupportsIdleInhibit() && m_IdlePlanes.Active( m_uExposed );
        if ( inhibit && !m_pIdleInhibitor )
            m_pIdleInhibitor = zwp_idle_inhibit_manager_v1_create_inhibitor( m_pBackend->m_pIdleManager, GetToplevelSurface() );
        else if ( !inhibit && m_pIdleInhibitor )
            zwp_idle_inhibitor_v1_destroy( std::exchange( m_pIdleInhibitor, nullptr ) );
    }

    void CWaylandConnector::SetVisible( bool bVisible )
    {
        if ( m_bVisible == bVisible )
            return;

        m_bVisible = bVisible;
        if ( !m_bVisible )
        {
            m_IdlePlanes = {};
            m_uExposed = 0;
            UpdateIdleInhibit();
        }
        force_repaint();
    }
    void CWaylandConnector::SetTitle( std::shared_ptr<std::string> pAppTitle )
    {
        std::string szTitle = pAppTitle ? *pAppTitle : "gamescope";
        if ( g_bGrabbed )
            szTitle += " (grabbed)";
        libdecor_frame_set_title( m_Planes[0].GetFrame(), szTitle.c_str() );
    }
    void CWaylandConnector::SetIcon( std::shared_ptr<std::vector<uint32_t>> uIconPixels )
    {
        if ( !m_pBackend->GetToplevelIconManager() )
            return;

        std::optional<window_icon::WindowIcon> oIcon;
        if ( uIconPixels )
            oIcon = window_icon::ParseWindowIcon( *uIconPixels, true );

        if ( oIcon )
        {
            const uint32_t uWidth  = oIcon->uWidth;
            const uint32_t uHeight = oIcon->uHeight;

            const uint32_t uStride = uWidth * 4;
            const uint32_t uSize   = uStride * uHeight;
            int32_t nFd = CreateShmBuffer( uSize, oIcon->pixels.data() );
            if ( nFd < 0 )
            {
                xdg_log.errorf( "Failed to create/map shm buffer" );
                return;
            }
            defer( close( nFd ) );

            wl_shm_pool *pPool = wl_shm_create_pool( m_pBackend->GetShm(), nFd, uSize );
            defer( wl_shm_pool_destroy( pPool ) );

            wl_buffer *pBuffer = wl_shm_pool_create_buffer( pPool, 0, uWidth, uHeight, uStride, WL_SHM_FORMAT_ARGB8888 );
            defer( wl_buffer_destroy( pBuffer ) );

            xdg_toplevel_icon_v1 *pIcon = xdg_toplevel_icon_manager_v1_create_icon( m_pBackend->GetToplevelIconManager() );
            if ( !pIcon )
            {
                xdg_log.errorf( "Failed to create xdg_toplevel_icon_v1" );
                return;
            }
            defer( xdg_toplevel_icon_v1_destroy( pIcon ) );

            xdg_toplevel_icon_v1_add_buffer( pIcon, pBuffer, 1 );

            xdg_toplevel_icon_manager_v1_set_icon( m_pBackend->GetToplevelIconManager(), m_Planes[0].GetXdgToplevel(), pIcon );
        }
        else
        {
            xdg_toplevel_icon_manager_v1_set_icon( m_pBackend->GetToplevelIconManager(), m_Planes[0].GetXdgToplevel(), nullptr );
        }
    }

    void CWaylandConnector::SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection, uint64_t generation )
    {
        if ( m_pBackend->m_Selection.SetSelection( szContents, eSelection ) )
            return;

        if ( m_pBackend->m_pDataDeviceManager && !m_pBackend->m_pDataDevice )
            m_pBackend->m_pDataDevice = wl_data_device_manager_get_data_device( m_pBackend->m_pDataDeviceManager, m_pBackend->m_pSeat );

        if ( m_pBackend->m_pPrimarySelectionDeviceManager && !m_pBackend->m_pPrimarySelectionDevice )
            m_pBackend->m_pPrimarySelectionDevice = zwp_primary_selection_device_manager_v1_get_device( m_pBackend->m_pPrimarySelectionDeviceManager, m_pBackend->m_pSeat );

        if ( eSelection == GAMESCOPE_SELECTION_CLIPBOARD && m_pBackend->m_pDataDevice )
        {
            m_pBackend->m_pClipboard = szContents;
            wl_data_source *source = wl_data_device_manager_create_data_source( m_pBackend->m_pDataDeviceManager );
            wl_data_source_add_listener( source, &m_pBackend->s_DataSourceListener, m_pBackend );
            for ( const char *pMime : wayland_selection::OutboundMimeTypes( szContents ? std::string_view( *szContents ) : std::string_view{} ) )
                wl_data_source_offer( source, pMime );
            wl_data_device_set_selection( m_pBackend->m_pDataDevice, source, m_pBackend->m_uKeyboardEnterSerial );
        }
        else if ( eSelection == GAMESCOPE_SELECTION_PRIMARY && m_pBackend->m_pPrimarySelectionDevice )
        {
            m_pBackend->m_pPrimarySelection = szContents;
            zwp_primary_selection_source_v1 *source = zwp_primary_selection_device_manager_v1_create_source( m_pBackend->m_pPrimarySelectionDeviceManager );
            zwp_primary_selection_source_v1_add_listener( source, &m_pBackend->s_PrimarySelectionSourceListener, m_pBackend );
            for ( const char *pMime : wayland_selection::OutboundMimeTypes( szContents ? std::string_view( *szContents ) : std::string_view{} ) )
                zwp_primary_selection_source_v1_offer( source, pMime );
            zwp_primary_selection_device_v1_set_selection( m_pBackend->m_pPrimarySelectionDevice, source, m_pBackend->m_uPointerEnterSerial );
        }
    }

    bool CWaylandConnector::SyncsHostSelections() const
    {
        return m_pBackend->m_Selection.HasDataControl();
    }

    void CWaylandConnector::RevokeSelection( GamescopeSelection eSelection )
    {
        m_pBackend->m_Selection.RevokeSelection( eSelection );
        // Seat requests can be rejected without a cancellation event. An
        // older source may still be active; all of them read this payload.
        if ( eSelection == GAMESCOPE_SELECTION_CLIPBOARD )
            m_pBackend->m_pClipboard.reset();
        else
            m_pBackend->m_pPrimarySelection.reset();
    }

    //////////////////
    // CWaylandPlane
    //////////////////

    CWaylandPlane::CWaylandPlane( CWaylandConnector *pConnector )
        : m_pConnector{ pConnector }
        , m_pBackend{ pConnector->GetBackend() }
    {
    }

    CWaylandPlane::~CWaylandPlane()
    {
        Shutdown();
    }

    void CWaylandPlane::Shutdown()
    {
        std::scoped_lock lock{ m_PlaneStateLock };

        if ( m_pBackend->m_pCursorPlane == this )
            m_pBackend->m_pCursorPlane = nullptr;

        m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;
        m_pOutputs.clear();
        m_bNeedsDecorCommit = false;
        m_oCurrentPlaneState = std::nullopt;
        m_bCommitPending = false;

        if ( m_pFrame )
            libdecor_frame_unref( m_pFrame ); // Ew.
        m_pFrame = nullptr;

        if ( m_pCurrentImageDescription )
            wp_image_description_v1_destroy( m_pCurrentImageDescription );
        m_pCurrentImageDescription = nullptr;

        if ( m_pSyncSurface )
            wp_linux_drm_syncobj_surface_v1_destroy( std::exchange( m_pSyncSurface, nullptr ) );

        if ( m_pSubsurface )
            wl_subsurface_destroy( m_pSubsurface );
        m_pSubsurface = nullptr;

        if ( m_pTearingControl )
            wp_tearing_control_v1_destroy( m_pTearingControl );
        m_pTearingControl = nullptr;

        if ( m_pContentType )
            wp_content_type_v1_destroy( m_pContentType );
        m_pContentType = nullptr;

        if ( m_pFractionalScale )
            wp_fractional_scale_v1_destroy( m_pFractionalScale );
        m_pFractionalScale = nullptr;

        m_pDmabufFeedback = nullptr;

        if ( m_pWPColorManagedSurface )
            wp_color_management_surface_v1_destroy( m_pWPColorManagedSurface );
        m_pWPColorManagedSurface = nullptr;

        if ( m_pWPColorManagedSurfaceFeedback )
            wp_color_management_surface_feedback_v1_destroy( m_pWPColorManagedSurfaceFeedback );
        m_pWPColorManagedSurfaceFeedback = nullptr;

        if ( m_pFrogColorManagedSurface )
            frog_color_managed_surface_destroy( m_pFrogColorManagedSurface );
        m_pFrogColorManagedSurface = nullptr;

        if ( m_pViewport )
            wp_viewport_destroy( m_pViewport );
        m_pViewport = nullptr;

        if ( m_pSurface )
            wl_surface_destroy( m_pSurface );
        m_pSurface = nullptr;
    }

    bool CWaylandPlane::Init( CWaylandPlane *pParent, CWaylandPlane *pSiblingBelow )
    {
        m_pParent = pParent;
        m_pSurface = wl_compositor_create_surface( m_pBackend->GetCompositor() );
        wl_surface_set_user_data( m_pSurface, this );
        wl_surface_add_listener( m_pSurface, &s_SurfaceListener, this );

        m_pViewport = wp_viewporter_get_viewport( m_pBackend->GetViewporter(), m_pSurface );

        if ( m_pBackend->GetWPColorManager() )
        {
            m_pWPColorManagedSurface = wp_color_manager_v1_get_surface( m_pBackend->GetWPColorManager(), m_pSurface );
            m_pWPColorManagedSurfaceFeedback = wp_color_manager_v1_get_surface_feedback( m_pBackend->GetWPColorManager(), m_pSurface );
            wp_color_management_surface_feedback_v1_add_listener( m_pWPColorManagedSurfaceFeedback, &s_WPColorManagementSurfaceListener, this );
            if ( !pParent )
                ApplyPreferredColor();
        }
        else if ( m_pBackend->GetFrogColorManagementFactory() )
        {
            m_pFrogColorManagedSurface = frog_color_management_factory_v1_get_color_managed_surface( m_pBackend->GetFrogColorManagementFactory(), m_pSurface );

            // Only add the listener for the toplevel to avoid useless spam.
            if ( !pParent )
                frog_color_managed_surface_add_listener( m_pFrogColorManagedSurface, &s_FrogColorManagedSurfaceListener, this );
        }

        if ( !pParent && m_pBackend->GetFractionalScaleManager() )
        {
            m_pFractionalScale = wp_fractional_scale_manager_v1_get_fractional_scale( m_pBackend->GetFractionalScaleManager(), m_pSurface );
            wp_fractional_scale_v1_add_listener( m_pFractionalScale, &s_FractionalScaleListener, this );
        }

        if ( m_pBackend->SupportsDmabufFeedback() )
        {
            m_pDmabufFeedback = std::make_unique<CWaylandDmabufFeedback>(
                zwp_linux_dmabuf_v1_get_surface_feedback( m_pBackend->GetLinuxDmabuf(), m_pSurface ),
                [this]( std::vector<DmabufFeedbackTranche> tranches ) { m_oHostScanoutTranche = FindScanoutTranche( tranches ); } );
        }

        if ( !pParent && m_pBackend->GetTearingControlManager() )
            m_pTearingControl = wp_tearing_control_manager_v1_get_tearing_control( m_pBackend->GetTearingControlManager(), m_pSurface );

        if ( !pParent && m_pBackend->GetContentTypeManager() )
        {
            m_pContentType = wp_content_type_manager_v1_get_surface_content_type( m_pBackend->GetContentTypeManager(), m_pSurface );
            wp_content_type_v1_set_content_type( m_pContentType, WP_CONTENT_TYPE_V1_TYPE_GAME );
        }

        if ( !pParent )
        {
			wl_proxy_set_tag( (wl_proxy *)m_pSurface, &GAMESCOPE_toplevel_tag );
            // libdecor can defer creating the xdg_toplevel. Remember the launch
            // preference until its first configure, before any content is mapped.
            m_bAdaptiveSyncLaunchTagPending = cv_adaptive_sync && m_pBackend->GetToplevelTagManager();
            m_pFrame = libdecor_decorate( m_pBackend->GetLibDecor(), m_pSurface, &s_LibDecorFrameInterface, this );
            libdecor_frame_set_title( m_pFrame, "Gamescope" );
            libdecor_frame_set_app_id( m_pFrame, "gamescope" );
            libdecor_frame_map( m_pFrame );
        }
        else
        {
			wl_proxy_set_tag( (wl_proxy *)m_pSurface, &GAMESCOPE_plane_tag );
            m_pSubsurface = wl_subcompositor_get_subsurface( m_pBackend->GetSubcompositor(), m_pSurface, pParent->GetSurface() );
            wl_subsurface_place_above( m_pSubsurface, pSiblingBelow->GetSurface() );
            wl_subsurface_set_sync( m_pSubsurface );
			// Allow pParent to receive input while covered by subsurface planes
			wl_surface_set_input_region( m_pSurface, m_pBackend->GetEmptyRegion() );
        }

        wl_surface_commit( m_pSurface );
        wl_display_roundtrip( m_pBackend->GetDisplay() );

        if ( m_pFrame )
            libdecor_frame_set_visibility( m_pFrame, !g_bBorderlessOutputWindow );

        return true;
    }

    uint32_t CWaylandPlane::GetScale() const
    {
        if ( m_pParent )
            return m_pParent->GetScale();

        return m_uFractionalScale;
    }

    NestedPlaneGeometry CWaylandPlane::GetContentGeometry() const
    {
        // Present and the host event queue share the compositor thread.
        if ( !m_oCurrentPlaneState || m_oCurrentPlaneState->pBuffer == m_pBackend->GetBlackFb()->GetHostBuffer() )
            return {};
        const auto &state = *m_oCurrentPlaneState;
        const auto scale = state.uFractionalScale;
        return { { WaylandScalePositionToLogical( state.nDestX, scale ), WaylandScalePositionToLogical( state.nDestY, scale ),
                   WaylandScaleToLogical( state.nDstWidth, scale ), WaylandScaleToLogical( state.nDstHeight, scale ) },
                 state.bOpaque, IsOnOutput(), state.partialOpaque };
    }

    CWaylandPlane::Attachment CWaylandPlane::Present( std::optional<WaylandPlaneState> oState, CWaylandFb *pFb, const FrameInfo_t::Layer_t *pLayer )
    {
        // Unmapping the toplevel makes the host drop the window, and a tiling
        // host reflows its layout around the gap, so it shows black instead.
        if ( !oState && m_pFrame )
        {
            const app_viewport::Rect viewport = m_pConnector->GetViewport();
            oState = WaylandPlaneState
            {
                .pBuffer     = m_pBackend->GetBlackFb()->GetHostBuffer(),
                .nOutputX    = viewport.nX,
                .nOutputY    = viewport.nY,
                .flSrcWidth  = 1.0,
                .flSrcHeight = 1.0,
                .nDstWidth   = int32_t( viewport.uWidth ),
                .nDstHeight  = int32_t( viewport.uHeight ),
                .eColorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU,
                .bOpaque     = true,
                .uFractionalScale = GetScale(),
            };
        }

        // A retry still commits the previous image for presentation feedback.
        const auto update = PlanPlaneUpdate( m_pSubsurface != nullptr, m_oCurrentPlaneState, oState );
        m_bCommitPending = update != PlaneUpdate::Skip;
        if ( !m_bCommitPending )
            return Attachment::Skipped;

        if ( oState )
        {
            assert( oState->pBuffer );

            // A retry still commits the plane with its previous buffer. Resolve
            // synchronization before queuing color or viewport changes for it.
            if ( m_pFrame && m_bUnmappedAwaitingConfigure )
                return Attachment::Retry;

            wl_buffer *pBuffer = oState->pBuffer;
            if ( pLayer && ( pLayer->contentsReady || pLayer->acquirePoint ) && m_pBackend->SetSyncPoints( pFb, *pLayer, m_pSurface, m_pSyncSurface ) )
            {
                pBuffer = pFb->m_pExplicitBuffer;
            }
            else
            {
                // Includes the single-pixel black backing, which is not a DMA-BUF.
                if ( m_pSyncSurface )
                    wp_linux_drm_syncobj_surface_v1_destroy( std::exchange( m_pSyncSurface, nullptr ) );
                if ( pLayer && pLayer->acquirePoint && pLayer->acquirePoint == m_pBackend->m_pCompositeAcquire )
                {
                    // Finish drawing before falling back to an implicit attachment.
                    m_pBackend->FinishComposite();
                }
                else if ( pLayer && pLayer->acquirePoint )
                {
                    // Local setup failed mid-frame. Keep displaying the previous
                    // buffer until the next repaint composites with the real fence.
                    m_pBackend->m_bSyncFailed = true;
                    force_repaint();
                    return Attachment::Retry;
                }
                if ( pFb )
                    pFb->OnCompositorAcquire();
            }

            if ( m_pWPColorManagedSurface )
            {
                WaylandPlaneColorState colorState =
                {
                    .eColorspace  = oState->eColorspace,
                    .pHDRMetadata = oState->pHDRMetadata,
                };

                float flScale = cv_wayland_hdr10_saturation_scale;

                if ( !m_ColorState || *m_ColorState != colorState || m_flPreviousSaturationScale != flScale )
                {
                    m_ColorState = colorState;
                    m_flPreviousSaturationScale = flScale;

                    if ( m_pCurrentImageDescription )
                    {
                        wp_image_description_v1_destroy( m_pCurrentImageDescription );
                        m_pCurrentImageDescription = nullptr;
                    }

                    // A description with mastering data or custom primaries may be
                    // rejected even when the standard HDR10 description is ready.
                    // windows_bt2100 replaces the game's metadata on hosts that offer it.
                    if ( oState->eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ &&
                         m_pBackend->GetDefaultImageDescription( oState->eColorspace ) &&
                         !m_pBackend->SupportsWindowsBT2100() &&
                         ( colorState.pHDRMetadata || !close_enough( flScale, 1.0f ) ) )
                    {
                        wp_image_description_creator_params_v1 *pParams = wp_color_manager_v1_create_parametric_creator( m_pBackend->GetImageDescriptionFactory() );

                        // set_primaries with raw values is a fatal protocol error
                        // (unsupported_feature) unless the compositor advertised
                        // SET_PRIMARIES, which the relaxed color-management gate no
                        // longer requires. Fall back to the named BT2020 primaries
                        // (ignoring the saturation scale) rather than aborting.
                        bool bCanSetPrimaries = m_pBackend->SupportsWPFeature( WP_COLOR_MANAGER_V1_FEATURE_SET_PRIMARIES );
                        if ( !close_enough( flScale, 1.0f ) && !bCanSetPrimaries )
                        {
                            static bool s_bWarnedNoSetPrimaries = false;
                            if ( !s_bWarnedNoSetPrimaries )
                            {
                                s_bWarnedNoSetPrimaries = true;
                                xdg_log.warnf( "hdr10_saturation_scale %f requested but the host compositor does not support set_primaries; using named BT2020 primaries instead.", flScale );
                            }
                        }

                        if ( close_enough( flScale, 1.0f ) || !bCanSetPrimaries )
                        {
                            wp_image_description_creator_params_v1_set_primaries_named( pParams, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 );
                        }
                        else
                        {
                            wp_image_description_creator_params_v1_set_primaries( pParams,
                                (int32_t)(0.708 * flScale * 1'000'000.0),
                                (int32_t)(0.292 / flScale * 1'000'000.0),
                                (int32_t)(0.170 / flScale * 1'000'000.0),
                                (int32_t)(0.797 * flScale * 1'000'000.0),
                                (int32_t)(0.131 / flScale * 1'000'000.0),
                                (int32_t)(0.046 / flScale * 1'000'000.0),
                                (int32_t)(0.3127 * 1'000'000.0),
                                (int32_t)(0.3290 * 1'000'000.0) );
                        }
                        wp_image_description_creator_params_v1_set_tf_named( pParams, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ );
                        if ( m_ColorState->pHDRMetadata )
                        {
                            const hdr_metadata_infoframe *pInfoframe = &m_ColorState->pHDRMetadata->View<hdr_output_metadata>().hdmi_metadata_type1;

                            // set_mastering_luminance is defined only alongside
                            // set_mastering_display_primaries, so the one feature
                            // covers both; max_cll and max_fall are ungated.
                            const bool bCanSetMastering = m_pBackend->SupportsWPFeature( WP_COLOR_MANAGER_V1_FEATURE_SET_MASTERING_DISPLAY_PRIMARIES );

                            if ( bCanSetMastering )
                            {
                                wp_image_description_creator_params_v1_set_mastering_display_primaries( pParams,
                                    // Infoframe chromaticities are in 1/50000 units, the protocol wants 1/1000000.
                                    pInfoframe->display_primaries[0].x * 20,
                                    pInfoframe->display_primaries[0].y * 20,
                                    pInfoframe->display_primaries[1].x * 20,
                                    pInfoframe->display_primaries[1].y * 20,
                                    pInfoframe->display_primaries[2].x * 20,
                                    pInfoframe->display_primaries[2].y * 20,
                                    pInfoframe->white_point.x * 20,
                                    pInfoframe->white_point.y * 20);
                            }

                            const hdr_metadata::SanitizedHdrLuminance luminance = hdr_metadata::SanitizeHdrLuminance(
                                pInfoframe->min_display_mastering_luminance,
                                pInfoframe->max_display_mastering_luminance,
                                pInfoframe->max_cll,
                                pInfoframe->max_fall,
                                bCanSetMastering );

                            if ( bCanSetMastering && luminance.masteringLuminance )
                            {
                                wp_image_description_creator_params_v1_set_mastering_luminance( pParams,
                                    luminance.masteringLuminance->first,
                                    luminance.masteringLuminance->second );
                            }

                            if ( luminance.maxCll )
                                wp_image_description_creator_params_v1_set_max_cll( pParams, *luminance.maxCll );

                            if ( luminance.maxFall )
                                wp_image_description_creator_params_v1_set_max_fall( pParams, *luminance.maxFall );

                            static bool s_bWarnedDroppedLuminance = false;
                            const bool bDroppedValue =
                                ( !luminance.masteringLuminance && ( pInfoframe->min_display_mastering_luminance || pInfoframe->max_display_mastering_luminance ) ) ||
                                ( !luminance.maxCll && pInfoframe->max_cll ) ||
                                ( !luminance.maxFall && pInfoframe->max_fall );
                            if ( !s_bWarnedDroppedLuminance && bDroppedValue )
                            {
                                s_bWarnedDroppedLuminance = true;
                                xdg_log.warnf( "Dropped HDR static metadata outside color-management-v1 version 1 luminance limits: mastering luminance %u to %u, max_cll %u, max_fall %u.",
                                    uint32_t( pInfoframe->min_display_mastering_luminance ),
                                    uint32_t( pInfoframe->max_display_mastering_luminance ),
                                    uint32_t( pInfoframe->max_cll ),
                                    uint32_t( pInfoframe->max_fall ) );
                            }
                        }
                        m_pCurrentImageDescription = wp_image_description_creator_params_v1_create( pParams );
                    }

                    if ( m_pCurrentImageDescription && !m_pBackend->WaitForImageDescription( m_pCurrentImageDescription ) )
                    {
                        wp_image_description_v1_destroy( m_pCurrentImageDescription );
                        m_pCurrentImageDescription = nullptr;
                    }
                }

                wp_image_description_v1 *pDescription = m_pCurrentImageDescription
                    ? m_pCurrentImageDescription : m_pBackend->GetDefaultImageDescription( oState->eColorspace );
                if ( pDescription )
                {
                    wp_color_management_surface_v1_set_image_description( m_pWPColorManagedSurface, pDescription, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL );
                }
                else
                {
                    wp_color_management_surface_v1_unset_image_description( m_pWPColorManagedSurface );
                }
            }
            else if ( m_pFrogColorManagedSurface )
            {
                frog_color_managed_surface_set_render_intent( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_RENDER_INTENT_PERCEPTUAL );
                switch ( oState->eColorspace )
                {
                    default:
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_PASSTHRU:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_UNDEFINED );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_UNDEFINED );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR:
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC709 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_GAMMA_22 );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC2020 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ );
                        break;
                    case GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB:
                        frog_color_managed_surface_set_known_container_color_volume( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_PRIMARIES_REC709 );
                        frog_color_managed_surface_set_known_transfer_function( m_pFrogColorManagedSurface, FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_SCRGB_LINEAR );
                        break;
                }
            }

            if ( update == PlaneUpdate::SetLayout )
            {
                const uint32_t uScale = oState->uFractionalScale;

                // The extent is the difference of the rounded edges, not the rounded
                // difference: wl_fixed rounds halves away from zero, so rounding
                // origin and extent apart can put their sum a 256th of a pixel past
                // the buffer, which the host rejects as a protocol error.
                const wl_fixed_t nSrcX = wl_fixed_from_double( oState->flSrcX );
                const wl_fixed_t nSrcY = wl_fixed_from_double( oState->flSrcY );
                wp_viewport_set_source(
                    m_pViewport,
                    nSrcX,
                    nSrcY,
                    wl_fixed_from_double( oState->flSrcX + oState->flSrcWidth ) - nSrcX,
                    wl_fixed_from_double( oState->flSrcY + oState->flSrcHeight ) - nSrcY );
                wp_viewport_set_destination(
                    m_pViewport,
                    WaylandScaleToLogical( oState->nDstWidth, uScale ),
                    WaylandScaleToLogical( oState->nDstHeight, uScale ) );

                if ( m_pSubsurface )
                {
                    wl_subsurface_set_position(
                        m_pSubsurface,
                        WaylandScalePositionToLogical( oState->nDestX, uScale ),
                        WaylandScalePositionToLogical( oState->nDestY, uScale ) );
                }
                wl_surface_set_opaque_region( m_pSurface, oState->bOpaque ? m_pBackend->GetFullRegion() : nullptr );
                wl_surface_set_buffer_scale( m_pSurface, 1 );
            }

            wl_surface_attach( m_pSurface, pBuffer, 0, 0 );
            wl_surface_damage( m_pSurface, 0, 0, INT32_MAX, INT32_MAX );
        }
        else
        {
            // Attaching NULL only unmaps (and so requires a new configure) if a buffer was mapped.
            if ( m_pFrame && m_oCurrentPlaneState )
            {
                m_bUnmappedAwaitingConfigure = true;
                m_bToplevelStateReset = true;
            }

            wl_surface_attach( m_pSurface, nullptr, 0, 0 );
            wl_surface_damage( m_pSurface, 0, 0, INT32_MAX, INT32_MAX );
        }

        std::unique_lock lock( m_PlaneStateLock );
        m_oCurrentPlaneState = std::move( oState );
        return m_oCurrentPlaneState ? Attachment::Attached : Attachment::Skipped;
    }

    void CWaylandPlane::CommitLibDecor( libdecor_configuration *pConfiguration )
    {
        int32_t uScale = GetScale();
        const app_viewport::Rect viewport = m_pConnector->GetViewport();
        libdecor_state *pState = libdecor_state_new(
            WaylandScaleToLogical( viewport.uWidth, uScale ),
            WaylandScaleToLogical( viewport.uHeight, uScale ) );
        libdecor_frame_commit( m_pFrame, pState, pConfiguration );
        libdecor_state_free( pState );
    }

    void CWaylandPlane::Commit()
    {
        if ( !std::exchange( m_bCommitPending, false ) )
            return;

        if ( m_bNeedsDecorCommit )
        {
            CommitLibDecor( nullptr );
            m_bNeedsDecorCommit = false;
        }

        wl_surface_commit( m_pSurface );

        // Unmapping resets the toplevel, so restore it before the next initial commit.
        if ( m_bToplevelStateReset )
        {
            libdecor_frame_set_app_id( m_pFrame, "gamescope" );
            // libdecor skips a title it already sent.
            xdg_toplevel_set_title( GetXdgToplevel(), libdecor_frame_get_title( m_pFrame ) );
            m_bToplevelStateReset = false;
        }
    }

    xdg_toplevel *CWaylandPlane::GetXdgToplevel() const
    {
        if ( !m_pFrame )
            return nullptr;

        return libdecor_frame_get_xdg_toplevel( m_pFrame );
    }

    CWaylandPlane::Attachment CWaylandPlane::Present( const FrameInfo_t::Layer_t *pLayer, const app_viewport::Rect &viewport, ScanoutTrancheForwarder::Plane *pScanoutPlane )
    {
        IBackendFb *pBackendFb = pLayer && pLayer->tex != nullptr ? pLayer->tex->GetBackendFb() : nullptr;
        CWaylandFb *pWaylandFb = pBackendFb ? static_cast<CWaylandFb*>( pBackendFb->EnsureImported() ) : nullptr;

        // Decide before acquiring: an acquired wl_buffer that never reaches
        // wl_surface_attach is never released.
        std::optional<WaylandPlaneState> oState;

        if ( pWaylandFb )
        {
            const app_viewport::Rect layerRect = pLayer->OutputRect();

            oState = ClipPlane( WaylandPlaneState
                {
                    .pBuffer     = nullptr,
                    .nDestX      = layerRect.nX,
                    .nDestY      = layerRect.nY,
                    .flSrcX      = pLayer->viewport.x,
                    .flSrcY      = pLayer->viewport.y,
                    .flSrcWidth  = pLayer->viewport.Active() ? pLayer->viewport.width : double( pLayer->tex->width() ),
                    .flSrcHeight = pLayer->viewport.Active() ? pLayer->viewport.height : double( pLayer->tex->height() ),
                    .nDstWidth   = int32_t( layerRect.uWidth ),
                    .nDstHeight  = int32_t( layerRect.uHeight ),
                    .eColorspace = pLayer->colorspace,
                    .pHDRMetadata = pLayer->hdr_metadata_blob,
                    .bOpaque     = pLayer->isOpaque() || ( pLayer->zpos == g_zposBase && pLayer->opacity == 1.0f ),
                    .uFractionalScale = GetScale(),
                }, viewport );

            if ( oState )
            {
                oState->pBuffer = pWaylandFb->GetHostBuffer();
                if ( !oState->bOpaque && pLayer->opacity == 1.0f && !pLayer->coverage.boxes.empty() )
                    oState->partialOpaque = pLayer->coverage.Project( layerRect,
                        { oState->nOutputX, oState->nOutputY, uint32_t( oState->nDstWidth ), uint32_t( oState->nDstHeight ) },
                        WaylandScaleToLogical( oState->nDstWidth, oState->uFractionalScale ),
                        WaylandScaleToLogical( oState->nDstHeight, oState->uFractionalScale ) );
            }
        }

        if ( pScanoutPlane && oState && pLayer->surface )
            *pScanoutPlane = { pLayer->surface, m_oHostScanoutTranche ? &*m_oHostScanoutTranche : nullptr };

        if ( !oState )
            pWaylandFb = nullptr;
        const auto result = Present( std::move( oState ), pWaylandFb, pWaylandFb ? pLayer : nullptr );
        return pWaylandFb ? result : Attachment::Skipped;
    }

    void CWaylandConnector::UpdateOutputRefresh( wl_output *pChangedOutput )
    {
        const int64_t cycle = m_nHostRefreshCycle.load();
        if ( cycle < 0 )
            return;

        const auto &outputs = m_Planes[m_uContentPlane].GetOutputs();
        const int32_t rate = NestedContentRefresh( outputs, m_pSyncOutput, pChangedOutput, [&]( wl_output *pOutput ) {
            const WaylandOutputInfo *info = m_pBackend->GetOutputInfo( pOutput );
            return info ? info->nRefresh : 0;
        } );
        const int64_t newCycle = NestedHostCycleForMode( cycle, m_HostClock.refreshMilliHz, rate );
        if ( newCycle != cycle )
            m_nHostRefreshCycle = newCycle;
        SetHostRefresh( rate );
    }

    void CWaylandConnector::SetHostRefresh( int32_t rate )
    {
        if ( rate <= 0 )
            return;

        m_HostClock.refreshMilliHz = rate;
        if ( this == m_pBackend->GetCurrentConnector() && rate != g_nOutputRefresh )
        {
            xdg_log.infof( "Changed refresh to: %.3fhz", ConvertmHzToHz( (float) rate ) );
            g_nOutputRefresh = rate;
        }
    }

    void CWaylandConnector::ForgetOutput( wl_output *pOutput )
    {
        const auto &outputs = m_Planes[m_uContentPlane].GetOutputs();
        const bool affectsRate = m_pSyncOutput == pOutput || ( !m_pSyncOutput && std::ranges::find( outputs, pOutput ) != outputs.end() );
        for ( auto &plane : m_Planes )
            plane.ForgetOutput( pOutput );
        if ( m_pSyncOutput == pOutput )
            m_pSyncOutput = nullptr;
        for ( auto &frame : m_PendingFeedbacks )
            if ( frame.syncOutput == pOutput )
                frame.syncOutput = nullptr;
        if ( affectsRate )
            UpdateOutputRefresh();
    }

    void CWaylandPlane::Wayland_Surface_Enter( wl_surface *pSurface, wl_output *pOutput )
    {
        // The host also sends events for wl_output instances bound by libdecor.
        if ( !m_pBackend->GetOutputInfo( pOutput ) )
            return;
        m_pOutputs.emplace_back( pOutput );

        if ( this == &m_pConnector->m_Planes[m_pConnector->m_uContentPlane] )
            m_pConnector->UpdateOutputRefresh( pOutput );
    }
    void CWaylandPlane::Wayland_Surface_Leave( wl_surface *pSurface, wl_output *pOutput )
    {
        ForgetOutput( pOutput );

        if ( this == &m_pConnector->m_Planes[m_pConnector->m_uContentPlane] &&
             ( !m_pConnector->m_pSyncOutput || m_pConnector->m_pSyncOutput == pOutput ) )
        {
            m_pConnector->m_pSyncOutput = nullptr;
            m_pConnector->UpdateOutputRefresh();
        }
    }

    void CWaylandPlane::LibDecor_Frame_Configure( libdecor_frame *pFrame, libdecor_configuration *pConfiguration )
    {
        if ( m_bAdaptiveSyncLaunchTagPending )
        {
            xdg_toplevel_tag_manager_v1_set_toplevel_tag( m_pBackend->GetToplevelTagManager(),
                libdecor_frame_get_xdg_toplevel( pFrame ), "adaptive-sync" );
            m_bAdaptiveSyncLaunchTagPending = false;
        }

	    if ( !libdecor_configuration_get_window_state( pConfiguration, &m_eWindowState ) )
		    m_eWindowState = LIBDECOR_WINDOW_STATE_NONE;

        int32_t uScale = GetScale();

        int nWidth, nHeight;
        if ( !libdecor_configuration_get_content_size( pConfiguration, m_pFrame, &nWidth, &nHeight ) )
        {
            // XXX(virtual connector): Move g_nOutputWidth etc to connector.
            // Right now we are doubling this up when we should not be.
            //
            // Which is causing problems.
            nWidth  = WaylandScaleToLogical( g_nOutputWidth, uScale );
            nHeight = WaylandScaleToLogical( g_nOutputHeight, uScale );
        }
        const bool bHostDictated = !!( m_eWindowState & k_uHostDictatedWindowStates );
        if ( std::optional<app_viewport::Rect> oOutput = m_pConnector->OnHostConfigure( bHostDictated,
                WaylandScaleToPhysical( nWidth, uScale ), WaylandScaleToPhysical( nHeight, uScale ) ) )
        {
            g_nOutputWidth  = oOutput->uWidth;
            g_nOutputHeight = oOutput->uHeight;
        }

        m_bUnmappedAwaitingConfigure = false;

        CommitLibDecor( pConfiguration );

        force_repaint();
	}
    void CWaylandPlane::LibDecor_Frame_Close( libdecor_frame *pFrame )
    {
        if ( VirtualConnectorIsSingleOutput() )
            raise( SIGTERM );
        else
            close_virtual_connector_key( m_pConnector->GetVirtualConnectorKey() );
    }
    void CWaylandPlane::LibDecor_Frame_Commit( libdecor_frame *pFrame )
    {
        m_bNeedsDecorCommit = true;
        force_repaint();
    }
    void CWaylandPlane::LibDecor_Frame_DismissPopup( libdecor_frame *pFrame, const char *pSeatName )
    {
    }

    void CWaylandConnector::Wayland_PresentationFeedback_SyncOutput( struct wp_presentation_feedback *pFeedback, wl_output *pOutput )
    {
        if ( !m_pBackend->GetOutputInfo( pOutput ) )
            return;
        const auto it = std::ranges::find( m_PendingFeedbacks, pFeedback, &Feedback::proxy );
        if ( it != m_PendingFeedbacks.end() )
            it->syncOutput = pOutput;
    }
    void CWaylandConnector::Wayland_PresentationFeedback_Presented( struct wp_presentation_feedback *pFeedback, uint32_t uTVSecHi, uint32_t uTVSecLo, uint32_t uTVNSec, uint32_t uRefreshCycle, uint32_t uSeqHi, uint32_t uSeqLo, uint32_t uFlags )
    {
        uint64_t ulTime = ( ( ( uint64_t( uTVSecHi ) << 32ul ) | uTVSecLo ) * 1'000'000'000lu ) +
                          ( uint64_t( uTVNSec ) );

        const auto frame = FinishFeedback( pFeedback, "presented", ulTime, ( uint64_t( uSeqHi ) << 32 ) | uSeqLo, uRefreshCycle, uFlags );
        m_pBackend->WakeForFeedback();
        if ( !frame || frame->contentPlane != m_uContentPlane )
            return;
        m_pSyncOutput = frame->syncOutput;

        // If the current connector closed, the next live presenter owns the shared timer.
        if ( !m_pBackend->GetCurrentConnector() )
        {
            CWaylandConnector *noOwner = nullptr;
            m_pBackend->m_pFocusConnector.compare_exchange_strong( noOwner, this );
        }
        m_nHostRefreshCycle = uRefreshCycle;
        if ( uRefreshCycle )
            SetHostRefresh( RefreshCycleTomHz( uRefreshCycle ) );
        else
            UpdateOutputRefresh();

        m_HostClock.lastVBlank = MonotonicFeedbackTime( m_pBackend->m_nPresentationClock, ulTime, get_time_in_nanos() );
        if ( this == m_pBackend->GetCurrentConnector() )
            GetVBlankTimer().MarkVBlank( m_HostClock.lastVBlank, true );
    }
    void CWaylandConnector::Wayland_PresentationFeedback_Discarded( struct wp_presentation_feedback *pFeedback )
    {
        FinishFeedback( pFeedback, "discarded" );
        m_pBackend->WakeForFeedback();
    }

    std::optional<CWaylandConnector::Feedback> CWaylandConnector::FinishFeedback( struct wp_presentation_feedback *proxy, const char *result,
        uint64_t presented, uint64_t sequence, uint32_t refresh, uint32_t flags )
    {
        auto it = std::ranges::find( m_PendingFeedbacks, proxy, &Feedback::proxy );
        std::optional<Feedback> frame;
        if ( it != m_PendingFeedbacks.end() )
        {
            frame = *it;
            if ( it == m_PendingFeedbacks.end() - 1 )
                m_ulFeedbackDeadline = 0;
            ++m_PresentFeedback.m_uCompletedPresents;
            if ( m_pBackend->m_pFrameLog )
                fprintf( m_pBackend->m_pFrameLog.get(), "%" PRIu64 ",%" PRIu64 ",%s,%" PRIu64 ",%" PRIu64 ",%u,%u,%d,%d,%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                    GetVirtualConnectorKey(), it->commitNs, result, presented, sequence, refresh, flags, it->composite, it->explicitSync,
                    it->guest.id, it->guest.ready, it->guest.latch );
            m_PendingFeedbacks.erase( it );
        }
        wp_presentation_feedback_destroy( proxy );
        return frame;
    }

    void CWaylandPlane::Wayland_FrogColorManagedSurface_PreferredMetadata(
        frog_color_managed_surface *pFrogSurface,
        uint32_t uTransferFunction,
        uint32_t uOutputDisplayPrimaryRedX,
        uint32_t uOutputDisplayPrimaryRedY,
        uint32_t uOutputDisplayPrimaryGreenX,
        uint32_t uOutputDisplayPrimaryGreenY,
        uint32_t uOutputDisplayPrimaryBlueX,
        uint32_t uOutputDisplayPrimaryBlueY,
        uint32_t uOutputWhitePointX,
        uint32_t uOutputWhitePointY,
        uint32_t uMaxLuminance,
        uint32_t uMinLuminance,
        uint32_t uMaxFullFrameLuminance )
    {
        auto *pHDRInfo = &m_pConnector->m_HDRInfo;
        pHDRInfo->bExposeHDRSupport         = ( cv_hdr_enabled && uTransferFunction == FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ );
        pHDRInfo->eOutputEncodingEOTF       = ( cv_hdr_enabled && uTransferFunction == FROG_COLOR_MANAGED_SURFACE_TRANSFER_FUNCTION_ST2084_PQ ) ? EOTF_PQ : EOTF_Gamma22;
        pHDRInfo->uMaxContentLightLevel     = uMaxLuminance;
        pHDRInfo->uMaxFrameAverageLuminance = uMaxFullFrameLuminance;
        pHDRInfo->uMinContentLightLevel     = uMinLuminance;

        auto *pDisplayColorimetry = &m_pConnector->m_DisplayColorimetry;
        pDisplayColorimetry->primaries.r = glm::vec2{ uOutputDisplayPrimaryRedX * 0.00002f, uOutputDisplayPrimaryRedY * 0.00002f };
        pDisplayColorimetry->primaries.g = glm::vec2{ uOutputDisplayPrimaryGreenX * 0.00002f, uOutputDisplayPrimaryGreenY * 0.00002f };
        pDisplayColorimetry->primaries.b = glm::vec2{ uOutputDisplayPrimaryBlueX * 0.00002f, uOutputDisplayPrimaryBlueY * 0.00002f };
        pDisplayColorimetry->white = glm::vec2{ uOutputWhitePointX * 0.00002f, uOutputWhitePointY * 0.00002f };

        xdg_log.infof( "PreferredMetadata: Red: %g %g, Green: %g %g, Blue: %g %g, White: %g %g, Max Luminance: %u nits, Min Luminance: %g nits, Max Full Frame Luminance: %u nits",
            uOutputDisplayPrimaryRedX * 0.00002, uOutputDisplayPrimaryRedY * 0.00002,
            uOutputDisplayPrimaryGreenX * 0.00002, uOutputDisplayPrimaryGreenY * 0.00002,
            uOutputDisplayPrimaryBlueX * 0.00002, uOutputDisplayPrimaryBlueY * 0.00002,
            uOutputWhitePointX * 0.00002, uOutputWhitePointY * 0.00002,
            uint32_t( uMaxLuminance ),
            uMinLuminance * 0.0001,
            uint32_t( uMaxFullFrameLuminance ) );
    }

    //

    void CWaylandPlane::Wayland_WPColorManagementSurfaceFeedback_PreferredChanged( wp_color_management_surface_feedback_v1 *pColorManagementSurface, unsigned int data)
    {
        m_PreferredColor = {};
        if ( this == &m_pConnector->m_Planes[m_pConnector->m_uContentPlane] )
            ApplyPreferredColor();
    }

    void CWaylandPlane::Wayland_WPColorManagementSurfaceFeedback_PreferredChanged2( wp_color_management_surface_feedback_v1 *pColorManagementSurface, uint32_t identity_hi, uint32_t identity_lo )
    {
        m_PreferredColor = {};
        if ( this == &m_pConnector->m_Planes[m_pConnector->m_uContentPlane] )
            ApplyPreferredColor();
    }

    void CWaylandPlane::ApplyPreferredColor()
    {
        if ( !m_pWPColorManagedSurfaceFeedback )
            return;
        if ( !m_PreferredColor.ready )
            UpdateWPPreferredColorManagement();
        if ( !m_PreferredColor.ready || !m_pBackend->SupportsColorManagement() )
            return;

        auto &hdr = m_pConnector->m_HDRInfo;
        hdr.bExposeHDRSupport = cv_hdr_enabled && m_PreferredColor.maximum > m_PreferredColor.reference;
        hdr.eOutputEncodingEOTF = hdr.bExposeHDRSupport ? EOTF_PQ : EOTF_Gamma22;
        hdr.uMaxContentLightLevel = m_PreferredColor.maxCLL;
        hdr.uMaxFrameAverageLuminance = m_PreferredColor.maxFALL;
    }

    void CWaylandPlane::UpdateWPPreferredColorManagement()
    {
        wp_color_management_surface_feedback_v1 *pFeedbackWrapper = (wp_color_management_surface_feedback_v1 *)wl_proxy_create_wrapper( m_pWPColorManagedSurfaceFeedback );
        wl_proxy_set_queue( (wl_proxy *)pFeedbackWrapper, m_pBackend->GetImageDescriptionQueue() );
        wp_image_description_v1 *pImageDescription = wp_color_management_surface_feedback_v1_get_preferred( pFeedbackWrapper );
        wl_proxy_wrapper_destroy( pFeedbackWrapper );

        if ( !m_pBackend->WaitForImageDescription( pImageDescription ) )
        {
            wp_image_description_v1_destroy( pImageDescription );
            return;
        }

        wp_image_description_info_v1 *pImageDescInfo = wp_image_description_v1_get_information( pImageDescription );
        wp_image_description_info_v1_add_listener( pImageDescInfo, &s_ImageDescriptionInfoListener, this );
        wl_display_roundtrip_queue( m_pBackend->GetDisplay(), m_pBackend->GetImageDescriptionQueue() );

        wp_image_description_info_v1_destroy( pImageDescInfo );
        wp_image_description_v1_destroy( pImageDescription );
    }

    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Done( wp_image_description_info_v1 *pImageDescInfo )
    {
        m_PreferredColor.ready = true;
        xdg_log.debugf( "Preferred luminance max %u, reference %u", m_PreferredColor.maximum, m_PreferredColor.reference );
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_ICCFile( wp_image_description_info_v1 *pImageDescInfo, int32_t nICCFd, uint32_t uICCSize )
    {
        if ( nICCFd >= 0 )
            close( nICCFd );
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Primaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY )
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_PrimariesNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uPrimaries )
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TFPower( wp_image_description_info_v1 *pImageDescInfo, uint32_t uExp)
    {

    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TFNamed( wp_image_description_info_v1 *pImageDescInfo, uint32_t uTF)
    {
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Luminances( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum, uint32_t uRefLum )
    {
        m_PreferredColor.reference = uRefLum;
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TargetPrimaries( wp_image_description_info_v1 *pImageDescInfo, int32_t nRedX, int32_t nRedY, int32_t nGreenX, int32_t nGreenY, int32_t nBlueX, int32_t nBlueY, int32_t nWhiteX, int32_t nWhiteY )
    {
        auto *pDisplayColorimetry = &m_pConnector->m_DisplayColorimetry;
        pDisplayColorimetry->primaries.r = glm::vec2{ nRedX / 1000000.0f, nRedY / 1000000.0f };
        pDisplayColorimetry->primaries.g = glm::vec2{ nGreenX / 1000000.0f, nGreenY / 1000000.0f };
        pDisplayColorimetry->primaries.b = glm::vec2{ nBlueX / 1000000.0f, nBlueY / 1000000.0f };
        pDisplayColorimetry->white = glm::vec2{ nWhiteX / 1000000.0f, nWhiteY / 1000000.0f };
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_TargetLuminance( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMinLum, uint32_t uMaxLum )
    {
        m_PreferredColor.maximum = uMaxLum;
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Target_MaxCLL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxCLL )
    {
        m_PreferredColor.maxCLL = uMaxCLL;
    }
    void CWaylandPlane::Wayland_WPImageDescriptionInfo_Target_MaxFALL( wp_image_description_info_v1 *pImageDescInfo, uint32_t uMaxFALL )
    {
        m_PreferredColor.maxFALL = uMaxFALL;
    }

    //

    void CWaylandPlane::Wayland_FractionalScale_PreferredScale( wp_fractional_scale_v1 *pFractionalScale, uint32_t uScale )
    {
        // Every use of the scale divides by it.
        if ( !uScale )
            return;

        bool bDirty = false;

        if ( m_pBackend->GetGlobalFractionalScale() != uScale )
        {
            if ( m_bHasRecievedScale )
            {
                g_nOutputWidth  = ( g_nOutputWidth  * uScale ) / m_uFractionalScale;
                g_nOutputHeight = ( g_nOutputHeight * uScale ) / m_uFractionalScale;
            }

            m_pBackend->SetGlobalFractionalScale( uScale );
            bDirty = true;
        }

        if ( m_uFractionalScale != uScale )
        {
            m_uFractionalScale = uScale;
            if ( m_pBackend->m_pCursorPlane == this && m_pBackend->m_pCursorSurface )
            {
                m_pBackend->CommitCursorSurface();
                m_pBackend->UpdateCursor();
            }
            bDirty = true;
        }

        m_bHasRecievedScale = true;

        if ( bDirty )
            force_repaint();
    }

    ////////////////
    // CWaylandBackend
    ////////////////

    // Not const... weird.
    static libdecor_interface s_LibDecorInterface =
    {
        .error = []( libdecor *pContext, libdecor_error eError, const char *pMessage )
        {
            xdg_log.errorf( "libdecor: %s", pMessage );
        },
    };

    CWaylandBackend::CWaylandBackend()
    {
    }

    static void ReleaseOutput( wl_output *pOutput )
    {
        if ( wl_output_get_version( pOutput ) >= WL_OUTPUT_RELEASE_SINCE_VERSION )
            wl_output_release( pOutput );
        else
            wl_output_destroy( pOutput );
    }

    CWaylandBackend::~CWaylandBackend()
    {
        DestroyPointerConfine();
        m_ReleaseSlots.clear();
        for ( const auto &[output, info] : m_pOutputs )
            ReleaseOutput( output );
        if ( m_pRegistry )
            wl_registry_destroy( m_pRegistry );
        if ( m_pHostCompositeTimeline )
            wp_linux_drm_syncobj_timeline_v1_destroy( m_pHostCompositeTimeline );
        if ( m_pSyncManager )
            wp_linux_drm_syncobj_manager_v1_destroy( m_pSyncManager );
        m_Selection.Shutdown();
        if ( m_pToplevelTagManager )
            xdg_toplevel_tag_manager_v1_destroy( m_pToplevelTagManager );
        if ( m_pIdleManager )
            zwp_idle_inhibit_manager_v1_destroy( m_pIdleManager );
    }

    bool CWaylandBackend::Init()
    {
        g_nOutputWidth = g_nPreferredOutputWidth;
        g_nOutputHeight = g_nPreferredOutputHeight;
        g_nOutputRefresh = g_nNestedRefresh;

        // TODO: Dedupe the init of this stuff,
        // maybe move it away from globals for multi-display...
        if ( g_nOutputHeight == 0 )
        {
            if ( g_nOutputWidth != 0 )
            {
                fprintf( stderr, "Cannot specify -W without -H\n" );
                return false;
            }
            g_nOutputHeight = 720;
        }
        if ( g_nOutputWidth == 0 )
            g_nOutputWidth = g_nOutputHeight * 16 / 9;
        if ( g_nOutputRefresh == 0 )
            g_nOutputRefresh = ConvertHztomHz( 60 );

        if ( !( m_pDisplay = wl_display_connect( nullptr ) ) )
        {
            xdg_log.errorf( "Couldn't connect to Wayland display." );
            return false;
        }

        if ( !( m_pRegistry = wl_display_get_registry( m_pDisplay ) ) )
        {
            xdg_log.errorf( "Couldn't create Wayland registry." );
            return false;
        }

        wl_registry_add_listener( m_pRegistry, &s_RegistryListener, this );
        wl_display_roundtrip( m_pDisplay );

        if ( !m_pCompositor || !m_pSubcompositor || !m_pXdgWmBase || !m_pLinuxDmabuf || !m_pViewporter || !m_pPresentation || !m_pRelativePointerManager || !m_pPointerConstraints || !m_pShm )
        {
            xdg_log.errorf( "Couldn't create Wayland objects." );
            return false;
        }

		m_pEmptyRegion = wl_compositor_create_region( m_pCompositor );
		m_pFullRegion = wl_compositor_create_region( m_pCompositor );
		wl_region_add( m_pFullRegion, 0, 0, INT32_MAX, INT32_MAX );

        // Grab stuff from any extra bindings/listeners we set up, eg. format/modifiers.
        wl_display_roundtrip( m_pDisplay );
        m_pDefaultDmabufFeedback = nullptr;

        m_bRegistryInitialized = true;

        if ( m_pWPColorManager )
        {
            // Advertised features allow these requests. Only a ready description
            // guarantees we can label a frame, including a composited HDR frame.
            if ( SupportsWPFeature( WP_COLOR_MANAGER_V1_FEATURE_WINDOWS_BT2100 ) )
            {
                m_pDefaultHDR10.reset( wp_color_manager_v1_create_windows_bt2100( m_pImageDescriptionFactory ) );
                if ( m_pDefaultHDR10 && !WaitForImageDescription( m_pDefaultHDR10.get() ) )
                    m_pDefaultHDR10.reset();
                m_WPColorManagerFeatures.bSupportsWindowsBT2100 = m_pDefaultHDR10 != nullptr;
            }
            if ( !m_pDefaultHDR10 &&
                 SupportsWPFeature( WP_COLOR_MANAGER_V1_FEATURE_PARAMETRIC ) &&
                 Algorithm::Contains( m_WPColorManagerFeatures.eTransferFunctions, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ ) &&
                 Algorithm::Contains( m_WPColorManagerFeatures.ePrimaries, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 ) )
            {
                auto *pParams = wp_color_manager_v1_create_parametric_creator( m_pImageDescriptionFactory );
                wp_image_description_creator_params_v1_set_primaries_named( pParams, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020 );
                wp_image_description_creator_params_v1_set_tf_named( pParams, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ );
                m_pDefaultHDR10.reset( wp_image_description_creator_params_v1_create( pParams ) );
                if ( m_pDefaultHDR10 && !WaitForImageDescription( m_pDefaultHDR10.get() ) )
                    m_pDefaultHDR10.reset();
            }
            if ( SupportsWPFeature( WP_COLOR_MANAGER_V1_FEATURE_WINDOWS_SCRGB ) )
            {
                m_pWindowsScRGB.reset( wp_color_manager_v1_create_windows_scrgb( m_pImageDescriptionFactory ) );
                if ( m_pWindowsScRGB && !WaitForImageDescription( m_pWindowsScRGB.get() ) )
                    m_pWindowsScRGB.reset();
            }
        }

        m_pLibDecor = libdecor_new( m_pDisplay, &s_LibDecorInterface );
        if ( !m_pLibDecor )
        {
            xdg_log.errorf( "Failed to init libdecor." );
            return false;
        }

        if ( !vulkan_init( vulkan_get_instance(), VK_NULL_HANDLE ) )
        {
            return false;
        }
        
        if ( !wlsession_init() )
        {
            xdg_log.errorf( "Failed to initialize Wayland session" );
            return false;
        }

        if ( !m_InputThread.Init( this ) )
        {
            xdg_log.errorf( "Failed to initialize input thread" );
            return false;
        }

        m_Selection.Init( m_pDisplay, m_pSeat );

        xdg_log.infof( "Initted Wayland backend" );

        return true;
    }

    bool CWaylandBackend::PostInit()
    {
        if ( const char *path = getenv( "GAMESCOPE_HOST_FRAME_LOG" ); path && path[0] )
        {
            m_pFrameLog.reset( fopen( path, "wex" ) );
            if ( m_pFrameLog )
            {
                setvbuf( m_pFrameLog.get(), nullptr, _IOLBF, 0 );
                fputs( "connector,commit_ns,result,presented_ns,sequence,refresh_ns,flags,composited,explicit_sync,guest_frame_id,ready_ns,latch_ns\n", m_pFrameLog.get() );
            }
            else
                xdg_log.errorf_errno( "Failed to create host frame log at %s", path );
        }

        if ( m_pSinglePixelBufferManager )
        {
            wl_buffer *pBlackBuffer = wp_single_pixel_buffer_manager_v1_create_u32_rgba_buffer( m_pSinglePixelBufferManager, 0, 0, 0, ~0u );
            m_pOwnedBlackFb = new CWaylandFb( this, pBlackBuffer );
            m_BlackFb = m_pOwnedBlackFb.get();
        }
        else
        {
            m_pBlackTexture = vulkan_create_flat_texture( 1, 1, 0, 0, 0, 255 );
            if ( !m_pBlackTexture )
            {
                xdg_log.errorf( "Failed to create dummy black texture." );
                return false;
            }
            m_BlackFb = static_cast<CWaylandFb *>( m_pBlackTexture->GetBackendFb() );
        }

        if ( m_BlackFb == nullptr )
        {
            xdg_log.errorf( "Failed to create 1x1 black buffer." );
            return false;
        }

        m_pDefaultCursorInfo = GetX11HostCursor();
        m_pDefaultCursorSurface = CursorInfoToSurface( m_pDefaultCursorInfo );

        xdg_log.infof( "Post-Initted Wayland backend" );

        return true;
    }

    std::span<const char *const> CWaylandBackend::GetInstanceExtensions() const
    {
        return std::span<const char *const>{};
    }

    std::span<const char *const> CWaylandBackend::GetDeviceExtensions( VkPhysicalDevice pVkPhysicalDevice ) const
    {
        return std::span<const char *const>{};
    }

    VkImageLayout CWaylandBackend::GetPresentLayout() const
    {
        return VK_IMAGE_LAYOUT_GENERAL;
    }

    void CWaylandBackend::GetPreferredOutputFormat( uint32_t *pPrimaryPlaneFormat, uint32_t *pOverlayPlaneFormat ) const
    {
        // Prefer opaque for composition on the Wayland backend.

        uint32_t u8BitFormat = DRM_FORMAT_INVALID;
        if ( SupportsFormat( DRM_FORMAT_XRGB8888 ) )
            u8BitFormat = DRM_FORMAT_XRGB8888;
        else if ( SupportsFormat( DRM_FORMAT_XBGR8888 ) )
            u8BitFormat = DRM_FORMAT_XBGR8888;
        else if ( SupportsFormat( DRM_FORMAT_ARGB8888 ) )
            u8BitFormat = DRM_FORMAT_ARGB8888;
        else if ( SupportsFormat( DRM_FORMAT_ABGR8888 ) )
            u8BitFormat = DRM_FORMAT_ABGR8888;

        uint32_t u10BitFormat = DRM_FORMAT_INVALID;
        if ( SupportsFormat( DRM_FORMAT_XBGR2101010 ) )
            u10BitFormat = DRM_FORMAT_XBGR2101010;
        else if ( SupportsFormat( DRM_FORMAT_XRGB2101010 ) )
            u10BitFormat = DRM_FORMAT_XRGB2101010;
        else if ( SupportsFormat( DRM_FORMAT_ABGR2101010 ) )
            u10BitFormat = DRM_FORMAT_ABGR2101010;
        else if ( SupportsFormat( DRM_FORMAT_ARGB2101010 ) )
            u10BitFormat = DRM_FORMAT_ARGB2101010;

        assert( u8BitFormat != DRM_FORMAT_INVALID );

        *pPrimaryPlaneFormat = u10BitFormat != DRM_FORMAT_INVALID ? u10BitFormat : u8BitFormat;
        *pOverlayPlaneFormat = u8BitFormat;
    }

    bool CWaylandBackend::ValidPhysicalDevice( VkPhysicalDevice pVkPhysicalDevice ) const
    {
        return true;
    }

    void CWaylandBackend::DirtyState( bool bForce, bool bForceModeset )
    {
    }
    void CWaylandBackend::ReleaseHostHeldFbs()
    {
        // OnCompositorRelease() takes the fb off the list.
        while ( !m_HostHeldFbs.empty() )
            m_HostHeldFbs.back()->OnCompositorRelease();
    }

    bool CWaylandBackend::PollState()
    {
        // A static surface can start or stop inhibiting without a repaint.
        if ( wlserver.idle_dirty.exchange( false ) )
            for ( auto *connector : m_Connectors )
                connector->UpdateIdleInhibit();

        // The main loop checks pacing and commit queues after PollState.
        // Dispatch inside Present or a roundtrip can still need another pass.
        m_bPacingPending = true;
        DispatchHostEvents();
        m_bPacingPending = false;
        return false;
    }

    void CWaylandBackend::DispatchHostEvents()
    {
        wl_display_flush( m_pDisplay );

        if ( wl_display_prepare_read( m_pDisplay ) == 0 )
        {
            int nRet = 0;
            pollfd pollfd =
            {
                .fd     = wl_display_get_fd( m_pDisplay ),
                .events = POLLIN,
            };

            do
            {
                nRet = poll( &pollfd, 1, 0 );
            } while ( nRet < 0 && ( errno == EINTR || errno == EAGAIN ) );

            if ( nRet > 0 )
                wl_display_read_events( m_pDisplay );
            else
                wl_display_cancel_read( m_pDisplay );
        }

        wl_display_dispatch_pending( m_pDisplay );

        // A dead connection delivers no more wl_buffer.release events. Hand
        // back what the host held, so clients have their buffers during the
        // shutdown grace period.
        if ( wl_display_get_error( m_pDisplay ) )
        {
            m_bSyncFailed = true;
            // A protocol error can precede scanout retirement. Explicit holds
            // still listen for the host signal during the shutdown grace period.
            ReleaseHostHeldFbs();
        }

        if ( m_bPointerLockChanged.exchange( false ) )
        {
            UpdateCursor();
            OnPointerLockChanged();
        }

        const auto cursorOverride = CursorCompositionOverride();
        const bool hostCursorComposited = CompositesHostXTestCursor();
        if ( cursorOverride != m_oCursorOverride || hostCursorComposited != m_bHostXTestCursorComposited )
        {
            m_oCursorOverride = cursorOverride;
            m_bHostXTestCursorComposited = hostCursorComposited;
            if ( m_bPointerLocked )
                m_InputThread.ResyncHostCursor();
            UpdateCursor(); // backend thread owns cursor objects and Wayland requests
            force_repaint(); // add or remove the composited cursor
        }
    }

    std::shared_ptr<BackendBlob> CWaylandBackend::CreateBackendBlob( const std::type_info &type, std::span<const uint8_t> data )
    {
        return std::make_shared<BackendBlob>( data );
    }

    std::unique_ptr<CVulkanCmdBuffer> CWaylandBackend::PrepareComposite()
    {
        // All connectors present on the compositor thread. The previous
        // point was marshalled by value and retired before Present returned.
        assert( !m_ulCompositeSequence );
        if ( !cv_wayland_explicit_sync || !m_pSyncManager || m_bSyncFailed || m_bCompositeSyncFailed )
            return nullptr;

        if ( !m_pCompositeAcquire )
        {
            auto timeline = g_device.supportsTimelineExport() ? CTimeline::Create() : nullptr;
            if ( timeline && timeline->IsValid() )
                m_pHostCompositeTimeline = wp_linux_drm_syncobj_manager_v1_import_timeline( m_pSyncManager, timeline->GetSyncobjFd() );
            if ( !m_pHostCompositeTimeline )
            {
                m_bCompositeSyncFailed = true;
                return nullptr;
            }
            m_pCompositeAcquire = std::make_shared<CAcquireTimelinePoint>( std::move( timeline ), 0 );
        }

        auto command = g_device.commandBuffer();
        if ( command )
        {
            m_pCompositeAcquire->SetPoint( m_pCompositeAcquire->GetPoint() + 1 );
            command->AddSignal( m_pCompositeAcquire->GetTimeline()->ToVkSemaphore(), m_pCompositeAcquire->GetPoint() );
        }
        return command;
    }

    bool CWaylandBackend::SetSyncPoints( CWaylandFb *pFb, const FrameInfo_t::Layer_t &layer, wl_surface *pSurface, wp_linux_drm_syncobj_surface_v1 *&pSyncSurface )
    {
        if ( !cv_wayland_explicit_sync || !pFb->m_pExplicitBuffer || m_bSyncFailed )
            return false;
        auto it = std::find_if( m_ReleaseSlots.begin(), m_ReleaseSlots.end(), []( const auto &slot ){ return slot->Available(); } );
        if ( it == m_ReleaseSlots.end() )
        {
            auto slot = std::make_unique<CWaylandReleaseSlot>();
            if ( slot->Init( m_pSyncManager ) )
                it = m_ReleaseSlots.insert( it, std::move( slot ) );
        }
        if ( it != m_ReleaseSlots.end() )
        {
            if ( !pSyncSurface )
                pSyncSurface = wp_linux_drm_syncobj_manager_v1_get_surface( m_pSyncManager, pSurface );
            auto *cached = layer.acquirePoint == m_pCompositeAcquire ? m_pHostCompositeTimeline : nullptr;
            if ( pSyncSurface && (*it)->Attach( pSyncSurface, pFb, layer, m_pSyncManager, cached ) )
                return true;
        }
        xdg_log.errorf( "Host syncobj setup failed, using implicit sync for subsequent attachments" );
        m_bSyncFailed = true;
        return false;
    }

    PrivateRc<IBackendFb> CWaylandBackend::ImportDmabufToBackend( wlr_dmabuf_attributes *pDmaBuf )
    {
        wl_buffer *pBuffer = ImportHostBuffer( pDmaBuf );
        if ( !pBuffer )
            return nullptr;
        auto *pFb = new CWaylandFb{ this, pBuffer };
        if ( m_pSyncManager )
            pFb->m_pExplicitBuffer = ImportHostBuffer( pDmaBuf );
        return pFb;
    }

    wl_buffer *CWaylandBackend::ImportHostBuffer( wlr_dmabuf_attributes *pDmaBuf )
    {
        zwp_linux_buffer_params_v1 *pBufferParams = zwp_linux_dmabuf_v1_create_params( m_pLinuxDmabuf );
        if ( !pBufferParams )
        {
            xdg_log.errorf( "Failed to create imported dmabuf params" );
            return nullptr;
        }

        for ( int i = 0; i < pDmaBuf->n_planes; i++ )
        {
            zwp_linux_buffer_params_v1_add(
                pBufferParams,
                pDmaBuf->fd[i],
                i,
                pDmaBuf->offset[i],
                pDmaBuf->stride[i],
                pDmaBuf->modifier >> 32,
                pDmaBuf->modifier & 0xffffffff);
        }

        wl_buffer *pImportedBuffer = zwp_linux_buffer_params_v1_create_immed(
            pBufferParams,
            pDmaBuf->width,
            pDmaBuf->height,
            pDmaBuf->format,
            0u );

        if ( !pImportedBuffer )
        {
            xdg_log.errorf( "Failed to import dmabuf" );
            zwp_linux_buffer_params_v1_destroy( pBufferParams );
            return nullptr;
        }

        zwp_linux_buffer_params_v1_destroy( pBufferParams );

        return pImportedBuffer;
    }

    bool CWaylandBackend::UsesModifiers() const
    {
        if ( !cv_wayland_use_modifiers )
            return false;

        return m_bCanUseModifiers;
    }
    std::span<const uint64_t> CWaylandBackend::GetSupportedModifiers( uint32_t uDrmFormat ) const
    {
        auto iter = m_FormatModifiers.find( uDrmFormat );
        if ( iter == m_FormatModifiers.end() )
            return std::span<const uint64_t>{};

        return std::span<const uint64_t>{ iter->second.begin(), iter->second.end() };
    }

    IBackendConnector *CWaylandBackend::GetCurrentConnector()
    {
        return m_pFocusConnector;
    }
    IBackendConnector *CWaylandBackend::GetConnector( GamescopeScreenType eScreenType )
    {
        if ( eScreenType == GAMESCOPE_SCREEN_TYPE_INTERNAL )
            return GetCurrentConnector();

        return nullptr;
    }

    bool CWaylandBackend::SupportsPlaneHardwareCursor() const
    {
        // We use the nested hints cursor stuff.
        // Not our own plane.
        return false;
    }

    // A host may advertise tearing control and still refuse to tear: sway only
    // does it for a fullscreen view on an output with allow_tearing yes. The
    // protocol has no feedback event, so answer for the case that can work,
    // since a true answer also makes steamcompmgr paint on repaint rather than
    // on vblank.
    bool CWaylandConnector::SupportsTearing() const
    {
        return m_pBackend->GetTearingControlManager() && IsFullscreen();
    }
    bool CWaylandBackend::SupportsTearing() const
    {
        CWaylandConnector *pFocusConnector = m_pFocusConnector;
        return pFocusConnector && pFocusConnector->SupportsTearing();
    }
    bool CWaylandBackend::UsesVulkanSwapchain() const
    {
        return false;
    }

    bool CWaylandBackend::IsSessionBased() const
    {
        return false;
    }

    bool CWaylandBackend::SupportsExplicitSync() const
    {
        return true;
    }

    bool CWaylandBackend::IsPaused() const
    {
        return false;
    }

    bool CWaylandBackend::IsVisible() const
    {
        return true;
    }

    glm::uvec2 CWaylandBackend::CursorSurfaceSize( glm::uvec2 uvecSize ) const
    {
        return uvecSize;
    }

    void CWaylandBackend::HackUpdatePatchedEdid()
    {
        if ( !GetCurrentConnector() )
            return;

        // XXX: We should do this a better way that handles per-window and appid stuff
        // down the line
        setenv( "DXVK_HDR", hdr_offer::CurrentOffer( *this ) ? "1" : "0", true );

        WritePatchedEdid( GetCurrentConnector()->GetRawEDID(), GetCurrentConnector()->GetHDRInfo(), false );
    }

    bool CWaylandBackend::HostAcceptsHDR10() const
    {
        return SupportsColorManagement();
    }

    bool CWaylandBackend::UsesVirtualConnectors()
    {
        return true;
    }
    std::shared_ptr<IBackendConnector> CWaylandBackend::CreateVirtualConnector( uint64_t ulVirtualConnectorKey )
    {
        std::shared_ptr<CWaylandConnector> pConnector = std::make_shared<CWaylandConnector>( this, ulVirtualConnectorKey );
        m_pFocusConnector = pConnector.get();

        if ( !pConnector->Init() )
        {
            return nullptr;
        }

        return pConnector;
    }

    ///////////////////
    // INestedHints
    ///////////////////

    void CWaylandBackend::OnBackendBlobDestroyed( BackendBlob *pBlob )
    {
        // Do nothing.
    }

    static const wl_buffer_listener s_CursorBufferListener =
    {
        .release = []( void *pData, wl_buffer *pBuffer )
        {
            wl_buffer_destroy( pBuffer );
        },
    };

    wl_buffer *CWaylandBackend::CursorInfoToBuffer( const std::shared_ptr<INestedHints::CursorInfo> &info )
    {
        if ( !info || !info->uWidth || !info->uHeight )
            return nullptr;

        uint32_t uStride = info->uWidth * 4;
        uint32_t uSize = uStride * info->uHeight;

        int32_t nFd = CreateShmBuffer( uSize, info->pPixels.data() );
        if ( nFd < 0 )
            return nullptr;
        defer( close( nFd ) );

        wl_shm_pool *pPool = wl_shm_create_pool( m_pShm, nFd, uSize );
        if ( !pPool )
            return nullptr;
        defer( wl_shm_pool_destroy( pPool ) );

        wl_buffer *pBuffer = wl_shm_pool_create_buffer( pPool, 0, info->uWidth, info->uHeight, uStride, WL_SHM_FORMAT_ARGB8888 );
        if ( pBuffer )
            wl_buffer_add_listener( pBuffer, &s_CursorBufferListener, nullptr );

        return pBuffer;
    }

    wl_surface *CWaylandBackend::CursorInfoToSurface( const std::shared_ptr<INestedHints::CursorInfo> &info )
    {
        wl_buffer *pBuffer = CursorInfoToBuffer( info );
        if ( !pBuffer )
            return nullptr;

        wl_surface *pCursorSurface = wl_compositor_create_surface( m_pCompositor );
        wl_surface_attach( pCursorSurface, pBuffer, 0, 0 );
        wl_surface_damage( pCursorSurface, 0, 0, INT32_MAX, INT32_MAX );
        wl_surface_commit( pCursorSurface );

        return pCursorSurface;
    }

    bool CWaylandBackend::SupportsColorManagement() const
    {
        return m_pWPColorManager ? m_pDefaultHDR10 != nullptr : m_pFrogColorMgmtFactory != nullptr;
    }

    bool CWaylandBackend::SupportsColorspaceOnPlane( GamescopeAppTextureColorspace eColorspace ) const
    {
        if ( !ColorspaceIsHDR( eColorspace ) )
            return true;

        // CWaylandPlane::Init binds the wp_color_manager surface whenever the
        // host offers one, so frog is only ever consulted in its absence.
        return m_pWPColorManager ? GetDefaultImageDescription( eColorspace ) != nullptr : m_pFrogColorMgmtFactory != nullptr;
    }

    wp_image_description_v1 *CWaylandBackend::GetDefaultImageDescription( GamescopeAppTextureColorspace eColorspace ) const
    {
        if ( eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ )
            return m_pDefaultHDR10.get();
        if ( eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB )
            return m_pWindowsScRGB.get();
        return nullptr;
    }

    bool CWaylandBackend::SupportsWindowsBT2100() const
    {
        return m_WPColorManagerFeatures.bSupportsWindowsBT2100;
    }

    void CWaylandBackend::SetCursorImage( std::shared_ptr<INestedHints::CursorInfo> info )
    {
        m_pCursorInfo = info;
        // steamcompmgr passes no image when every pixel of the app's cursor is transparent.
        m_bNestedCursorShown = info && info->uWidth && info->uHeight;

        wl_buffer *pBuffer = CursorInfoToBuffer( info );
        if ( !pBuffer )
        {
            DestroyCursorSurface();
            UpdateCursor();
            return;
        }

        if ( !m_pCursorSurface )
        {
            m_pCursorSurface = wl_compositor_create_surface( m_pCompositor );
            m_pCursorViewport = wp_viewporter_get_viewport( m_pViewporter, m_pCursorSurface );
        }

        wl_surface_attach( m_pCursorSurface, pBuffer, 0, 0 );
        wl_surface_damage( m_pCursorSurface, 0, 0, INT32_MAX, INT32_MAX );
        CommitCursorSurface();

        UpdateCursor();
    }
    void CWaylandBackend::CommitCursorSurface()
    {
        // The image is in output pixels, so present it at its logical size
        // rather than letting the host upscale it.
        wp_viewport_set_destination( m_pCursorViewport,
            WaylandScaleToLogical( m_pCursorInfo->uWidth, GetCursorScale() ),
            WaylandScaleToLogical( m_pCursorInfo->uHeight, GetCursorScale() ) );
        wl_surface_commit( m_pCursorSurface );
    }
    void CWaylandBackend::DestroyCursorSurface()
    {
        if ( m_pCursorViewport )
            wp_viewport_destroy( m_pCursorViewport );
        m_pCursorViewport = nullptr;

        if ( m_pCursorSurface )
            wl_surface_destroy( m_pCursorSurface );
        m_pCursorSurface = nullptr;
    }
    void CWaylandBackend::SetRelativeMouseMode( wl_surface *pSurface, bool bRelative )
    {
        m_pRequestedRelativeSurface = bRelative ? pSurface : nullptr;
        UpdateRelativeMouseMode();
        m_InputThread.SetRelativePointer( bRelative );
    }

    void CWaylandBackend::DestroyRelativeMouseMode()
    {
        std::lock_guard lock{ m_mutLockedPointer };
        const bool bHadRelativeMode = m_pLockedPointer || m_pRelativePointer;
        if ( !bHadRelativeMode )
            return;

        if ( m_pLockedPointer )
        {
            zwp_locked_pointer_v1_destroy( m_pLockedPointer );
            m_pLockedPointer = nullptr;
        }

        if ( m_bPointerLocked.exchange( false ) )
            OnPointerLockChanged();

        if ( m_pRelativePointer )
        {
            zwp_relative_pointer_v1_destroy( m_pRelativePointer );
            m_pRelativePointer = nullptr;
        }

        m_pLockedSurface = nullptr;
    }

    void CWaylandBackend::UpdateRelativeMouseMode()
    {
        const bool bRelative = m_pRequestedRelativeSurface && m_pPointer;

        if ( !!bRelative != !!m_pLockedPointer || ( m_pRequestedRelativeSurface != m_pLockedSurface && bRelative ) )
        {
            DestroyRelativeMouseMode();

			if ( bRelative )
			{
				// The host allows one constraint per surface and seat.
				DestroyPointerConfine();

				std::lock_guard lock{ m_mutLockedPointer };
				auto pConstraints = m_InputThread.QueueLaunder( m_pPointerConstraints );
				m_pLockedPointer = zwp_pointer_constraints_v1_lock_pointer( pConstraints.get(), m_pRequestedRelativeSurface, m_pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT );
				zwp_locked_pointer_v1_add_listener( m_pLockedPointer, &s_LockedPointerListener, this );

				m_pRelativePointer = zwp_relative_pointer_manager_v1_get_relative_pointer( m_pRelativePointerManager, m_pPointer );

				m_pLockedSurface = m_pRequestedRelativeSurface;
			}

            UpdateCursor();
        }

        UpdatePointerConfine();
    }

    void CWaylandBackend::SetPointerConfined( wl_surface *pSurface, bool bConfined )
    {
        m_pRequestedConfineSurface = bConfined ? pSurface : nullptr;
        UpdatePointerConfine();
    }

    void CWaylandBackend::UpdatePointerConfine()
    {
        // A requested lock takes the surface's one host constraint.
        wl_surface *pSurface = m_pPointer && !m_pRequestedRelativeSurface ? m_pRequestedConfineSurface : nullptr;
        if ( pSurface == m_pConfinedSurface )
            return;

        DestroyPointerConfine();

        if ( pSurface )
        {
            auto pConstraints = m_InputThread.QueueLaunder( m_pPointerConstraints );
            m_pConfinedPointer = zwp_pointer_constraints_v1_confine_pointer( pConstraints.get(), pSurface, m_pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT );
            m_pConfinedSurface = pSurface;
        }
    }

    void CWaylandBackend::DestroyPointerConfine()
    {
        if ( m_pConfinedPointer )
        {
            zwp_confined_pointer_v1_destroy( m_pConfinedPointer );
            m_pConfinedPointer = nullptr;
        }

        m_pConfinedSurface = nullptr;
    }

    void CWaylandBackend::UpdateCursor()
    {
        // Skip if we don't have a pointer or if the pointer isn't over a gamescope plane (libdecor frame)
        if ( !m_pPointer || !m_pCursorPlane )
            return;

        wl_surface *pSurface = m_pCursorPlane->GetSurface();
        const bool bLocked = IsPointerLockedOn( pSurface );
        const bool bCompositeCursor = ShouldCompositeCursor( pSurface, g_bForceRelativeMouse );
        const bool bUseHostCursor = !m_pKeyboardFocusSurface.load() &&
            ( !cv_wayland_mouse_warp_without_keyboard_focus || bLocked );
        const bool bShowCursor = !bLocked || m_InputThread.CanWarpPointer();

        if ( !bCompositeCursor && bUseHostCursor && m_pDefaultCursorSurface )
            wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, m_pDefaultCursorSurface, m_pDefaultCursorInfo->nXHotspot, m_pDefaultCursorInfo->nYHotspot );
        else if ( !bCompositeCursor && bShowCursor && m_pCursorSurface )
            wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, m_pCursorSurface,
                WaylandScalePositionToLogical( m_pCursorInfo->nXHotspot, GetCursorScale() ),
                WaylandScalePositionToLogical( m_pCursorInfo->nYHotspot, GetCursorScale() ) );
        else
            wl_pointer_set_cursor( m_pPointer, m_uPointerEnterSerial, nullptr, 0, 0 );
    }

    /////////////////////
    // Wayland Callbacks
    /////////////////////

    void CWaylandBackend::Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion )
    {
        if ( !strcmp( pInterface, wl_output_interface.name ) )
        {
            auto *pOutput = static_cast<wl_output *>( wl_registry_bind( pRegistry, uName, &wl_output_interface, std::min( 4u, uVersion ) ) );
            m_pOutputs.emplace( pOutput, WaylandOutputInfo{ .uGlobalName = uName } );
            wl_output_add_listener( pOutput, &s_OutputListener, this );
            return;
        }
        // Only monitor hotplug needs the registry after binding the startup globals.
        if ( m_bRegistryInitialized )
            return;
        m_Selection.BindGlobal( pRegistry, uName, pInterface, uVersion );

        if ( !strcmp( pInterface, wl_compositor_interface.name ) && uVersion >= 4u )
        {
            m_pCompositor = (wl_compositor *)wl_registry_bind( pRegistry, uName, &wl_compositor_interface, 4u );
        }
        if ( !strcmp( pInterface, wp_single_pixel_buffer_manager_v1_interface.name ) )
        {
            m_pSinglePixelBufferManager = (wp_single_pixel_buffer_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_single_pixel_buffer_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_subcompositor_interface.name ) )
        {
            m_pSubcompositor = (wl_subcompositor *)wl_registry_bind( pRegistry, uName, &wl_subcompositor_interface, 1u );
        }
        else if ( !strcmp( pInterface, xdg_wm_base_interface.name ) && uVersion >= 1u )
        {
            static constexpr xdg_wm_base_listener s_Listener =
            {
                .ping = []( void *pData, xdg_wm_base *pXdgWmBase, uint32_t uSerial )
                {
                    xdg_wm_base_pong( pXdgWmBase, uSerial );
                }
            };
            m_pXdgWmBase = (xdg_wm_base *)wl_registry_bind( pRegistry, uName, &xdg_wm_base_interface, 1u );
            xdg_wm_base_add_listener( m_pXdgWmBase, &s_Listener, this );
        }
        else if ( !strcmp( pInterface, zwp_linux_dmabuf_v1_interface.name ) && uVersion >= 3 )
        {
            m_pLinuxDmabuf = (zwp_linux_dmabuf_v1 *)wl_registry_bind( pRegistry, uName, &zwp_linux_dmabuf_v1_interface, std::min( uVersion, 4u ) );
            static constexpr zwp_linux_dmabuf_v1_listener s_Listener =
            {
                .format   = WAYLAND_NULL(), // Formats are also advertised by the modifier event, ignore them here.
                .modifier = WAYLAND_USERDATA_TO_THIS( CWaylandBackend, Wayland_Modifier ),
            };
            zwp_linux_dmabuf_v1_add_listener( m_pLinuxDmabuf, &s_Listener, this );

            // From version 4 the host sends no modifier events, only feedback.
            if ( SupportsDmabufFeedback() )
            {
                m_pDefaultDmabufFeedback = std::make_unique<CWaylandDmabufFeedback>(
                    zwp_linux_dmabuf_v1_get_default_feedback( m_pLinuxDmabuf ),
                    [this]( std::vector<DmabufFeedbackTranche> tranches ) { OnDefaultDmabufFeedback( std::move( tranches ) ); } );
            }
        }
        else if ( !strcmp( pInterface, wp_viewporter_interface.name ) )
        {
            m_pViewporter = (wp_viewporter *)wl_registry_bind( pRegistry, uName, &wp_viewporter_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_seat_interface.name ) && uVersion >= 8u )
        {
            m_pSeat = (wl_seat *)wl_registry_bind( pRegistry, uName, &wl_seat_interface, 8u );
            wl_seat_add_listener( m_pSeat, &s_SeatListener, this );
        }
        else if ( !strcmp( pInterface, wp_linux_drm_syncobj_manager_v1_interface.name ) )
        {
            m_pSyncManager = (wp_linux_drm_syncobj_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_linux_drm_syncobj_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_presentation_interface.name ) )
        {
            // v1 requires zero refresh on variable-rate outputs. v2 may
            // report a nonzero interval there, breaking our VRR heuristic.
            m_pPresentation = (wp_presentation *)wl_registry_bind( pRegistry, uName, &wp_presentation_interface, 1u );
            static const wp_presentation_listener listener = {
                .clock_id = []( void *data, wp_presentation *, uint32_t id ){
                    static_cast<CWaylandBackend *>( data )->m_nPresentationClock = clockid_t( id );
                },
            };
            wp_presentation_add_listener( m_pPresentation, &listener, this );
        }
        else if ( !strcmp( pInterface, frog_color_management_factory_v1_interface.name ) )
        {
            m_pFrogColorMgmtFactory = (frog_color_management_factory_v1 *)wl_registry_bind( pRegistry, uName, &frog_color_management_factory_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_color_manager_v1_interface.name ) )
        {
            m_pWPColorManager = (wp_color_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_color_manager_v1_interface, std::min(3u, uVersion) );
            wp_color_manager_v1_add_listener( m_pWPColorManager, &s_WPColorManagerListener, this );
            m_pImageDescriptionQueue = wl_display_create_queue( m_pDisplay );
            m_pImageDescriptionFactory = (wp_color_manager_v1 *)wl_proxy_create_wrapper( m_pWPColorManager );
            wl_proxy_set_queue( (wl_proxy *)m_pImageDescriptionFactory, m_pImageDescriptionQueue );
        }
        else if ( !strcmp( pInterface, zwp_pointer_constraints_v1_interface.name ) )
        {
            m_pPointerConstraints = (zwp_pointer_constraints_v1 *)wl_registry_bind( pRegistry, uName, &zwp_pointer_constraints_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwp_relative_pointer_manager_v1_interface.name ) )
        {
            m_pRelativePointerManager = (zwp_relative_pointer_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_relative_pointer_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_fractional_scale_manager_v1_interface.name ) )
        {
            m_pFractionalScaleManager = (wp_fractional_scale_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_fractional_scale_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_tearing_control_manager_v1_interface.name ) )
        {
            m_pTearingControlManager = (wp_tearing_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_tearing_control_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwp_idle_inhibit_manager_v1_interface.name ) && !m_pIdleManager )
        {
            m_pIdleManager = (zwp_idle_inhibit_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_idle_inhibit_manager_v1_interface, 1u );
            m_uIdleManagerName = uName;
            for ( auto *connector : m_Connectors )
                connector->UpdateIdleInhibit();
        }
        else if ( !strcmp( pInterface, wp_content_type_manager_v1_interface.name ) )
        {
            m_pContentTypeManager = (wp_content_type_manager_v1 *)wl_registry_bind( pRegistry, uName, &wp_content_type_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, xdg_toplevel_tag_manager_v1_interface.name ) )
        {
            m_pToplevelTagManager = (xdg_toplevel_tag_manager_v1 *)wl_registry_bind( pRegistry, uName, &xdg_toplevel_tag_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_shm_interface.name ) )
        {
            m_pShm = (wl_shm *)wl_registry_bind( pRegistry, uName, &wl_shm_interface, 1u );
        }
        else if ( !strcmp( pInterface, xdg_toplevel_icon_manager_v1_interface.name ) )
        {
            m_pToplevelIconManager = (xdg_toplevel_icon_manager_v1 *)wl_registry_bind( pRegistry, uName, &xdg_toplevel_icon_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wl_data_device_manager_interface.name ) )
        {
            m_pDataDeviceManager = (wl_data_device_manager *)wl_registry_bind( pRegistry, uName, &wl_data_device_manager_interface, 3u );
        }
        else if ( !strcmp( pInterface, zwp_primary_selection_device_manager_v1_interface.name ) )
        {
            m_pPrimarySelectionDeviceManager = (zwp_primary_selection_device_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_primary_selection_device_manager_v1_interface, 1u );
        }
    }

    void CWaylandBackend::Wayland_Modifier( zwp_linux_dmabuf_v1 *pDmabuf, uint32_t uFormat, uint32_t uModifierHi, uint32_t uModifierLo )
    {
        uint64_t ulModifier = ( uint64_t( uModifierHi ) << 32 ) | uModifierLo;

#if 0
        const char *pszExtraModifierName = "";
        if ( ulModifier == DRM_FORMAT_MOD_INVALID )
            pszExtraModifierName = " (Invalid)";
        if ( ulModifier == DRM_FORMAT_MOD_LINEAR )
            pszExtraModifierName = " (Invalid)";

        xdg_log.infof( "Modifier: %s (0x%" PRIX32 ") %lx%s", drmGetFormatName( uFormat ), uFormat, ulModifier, pszExtraModifierName );
#endif

        if ( ulModifier != DRM_FORMAT_MOD_INVALID )
            m_bCanUseModifiers = true;

        m_FormatModifiers[uFormat].emplace_back( ulModifier );
    }

    // The formats are read once at startup, as the modifier events of version 3
    // were; the object is gone before any later batch could arrive.
    void CWaylandBackend::OnDefaultDmabufFeedback( std::vector<DmabufFeedbackTranche> tranches )
    {
        for ( const DmabufFeedbackTranche &tranche : tranches )
        {
            for ( const DmabufFormatModifier &format : tranche.formats )
            {
                const std::vector<uint64_t> &modifiers = m_FormatModifiers[ format.uFormat ];
                if ( std::ranges::find( modifiers, format.ulModifier ) != modifiers.end() )
                    continue;

                Wayland_Modifier( m_pLinuxDmabuf, format.uFormat, uint32_t( format.ulModifier >> 32 ), uint32_t( format.ulModifier ) );
            }
        }
    }

    // Output

    void CWaylandBackend::Wayland_Registry_GlobalRemove( wl_registry *pRegistry, uint32_t uName )
    {
        if ( m_pIdleManager && uName == m_uIdleManagerName )
        {
            auto *manager = std::exchange( m_pIdleManager, nullptr );
            for ( auto *connector : m_Connectors )
                connector->UpdateIdleInhibit();
            zwp_idle_inhibit_manager_v1_destroy( manager );
            return;
        }
        auto it = std::ranges::find_if( m_pOutputs, [uName]( const auto &entry ) { return entry.second.uGlobalName == uName; } );
        if ( it == m_pOutputs.end() )
            return;
        wl_output *pOutput = it->first;
        m_pOutputs.erase( it );
        for ( CWaylandConnector *pConnector : m_Connectors )
            pConnector->ForgetOutput( pOutput );
        ReleaseOutput( pOutput );
    }

    void CWaylandBackend::Wayland_Output_Geometry( wl_output *pOutput, int32_t nX, int32_t nY, int32_t nPhysicalWidth, int32_t nPhysicalHeight, int32_t nSubpixel, const char *pMake, const char *pModel, int32_t nTransform )
    {
    }
    void CWaylandBackend::Wayland_Output_Mode( wl_output *pOutput, uint32_t uFlags, int32_t nWidth, int32_t nHeight, int32_t nRefresh )
    {
        if ( uFlags & WL_OUTPUT_MODE_CURRENT )
        {
            m_pOutputs[ pOutput ].nPendingRefresh = nRefresh;
            if ( wl_output_get_version( pOutput ) < WL_OUTPUT_DONE_SINCE_VERSION )
                Wayland_Output_Done( pOutput );
        }
    }
    void CWaylandBackend::Wayland_Output_Done( wl_output *pOutput )
    {
        auto &info = m_pOutputs[ pOutput ];
        if ( info.nRefresh == info.nPendingRefresh )
            return;
        info.nRefresh = info.nPendingRefresh;
        for ( CWaylandConnector *pConnector : m_Connectors )
            pConnector->UpdateOutputRefresh( pOutput );
    }
    void CWaylandBackend::Wayland_Output_Scale( wl_output *pOutput, int32_t nFactor )
    {
        m_pOutputs[ pOutput ].nScale = nFactor;
    }
    void CWaylandBackend::Wayland_Output_Name( wl_output *pOutput, const char *pName )
    {
    }
    void CWaylandBackend::Wayland_Output_Description( wl_output *pOutput, const char *pDescription )
    {
    }

    // Seat

    void CWaylandBackend::Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities )
    {
        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_POINTER ) != !!m_pPointer )
        {
            if ( m_pPointer )
            {
                m_pCursorPlane = nullptr;
                DestroyRelativeMouseMode();
                DestroyPointerConfine();
                wl_pointer_release( m_pPointer );
                m_pPointer = nullptr;
                m_uPointerEnterSerial = 0;
            }
            else
            {
                m_pPointer = wl_seat_get_pointer( m_pSeat );
                wl_pointer_add_listener( m_pPointer, &s_PointerListener, this );
                UpdateRelativeMouseMode();
            }
        }

        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_KEYBOARD ) != !!m_pKeyboard )
        {
            if ( m_pKeyboard )
            {
                wl_keyboard_release( m_pKeyboard );
                m_pKeyboard = nullptr;

                m_pKeyboardFocusSurface = nullptr;
                UpdateCursor();
            }
            else
            {
                m_pKeyboard = wl_seat_get_keyboard( m_pSeat );
                wl_keyboard_add_listener( m_pKeyboard, &s_KeyboardListener, this );
            }
        }
    }

    // Pointer

    void CWaylandBackend::Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_uPointerEnterSerial = uSerial;
        m_pCursorPlane = static_cast<CWaylandPlane *>( wl_surface_get_user_data( pSurface ) );
        if ( g_bForceRelativeMouse && m_pRequestedRelativeSurface != pSurface )
            SetRelativeMouseMode( pSurface, true );
        if ( m_pCursorSurface )
            CommitCursorSurface();

        UpdateCursor();
    }
    void CWaylandBackend::Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_pCursorPlane = nullptr;
    }

    // Keyboard

    void CWaylandBackend::Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        m_uKeyboardEnterSerial = uSerial;
        m_pKeyboardFocusSurface = pSurface;

        m_Selection.ApplyPendingSelections();

        UpdateCursor();
    }
    void CWaylandBackend::Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface )
    {
        // Leave still ends focus when libwayland has nulled a destroyed surface.
        m_pKeyboardFocusSurface = nullptr;

        UpdateCursor();
    }

	void CWaylandBackend::Wayland_LockedPointer_Locked( zwp_locked_pointer_v1 *pLockedPointer )
	{
		std::lock_guard lock{ m_mutLockedPointer };
		if ( pLockedPointer != m_pLockedPointer )
			return;
		m_InputThread.PointerLockActivated();
		m_bPointerLocked = true;
		m_bPointerLockChanged = true;
		nudge_steamcompmgr();
	}
	void CWaylandBackend::Wayland_LockedPointer_Unlocked( zwp_locked_pointer_v1 *pLockedPointer )
	{
		std::lock_guard lock{ m_mutLockedPointer };
		if ( pLockedPointer != m_pLockedPointer )
			return;
		m_bPointerLocked = false;
		m_bPointerLockChanged = true;
		nudge_steamcompmgr();
	}
    void CWaylandBackend::OnPointerLockChanged()
    {
        if ( m_bPointerLocked && m_InputThread.CanWarpPointer() )
            m_InputThread.ResyncHostCursor();

        // The forced-grab fallback adds or removes the nested cursor when the
        // lock changes on hosts without pointer warp.
        if ( g_bForceRelativeMouse )
            force_repaint();
    }

    // WP Color Manager

    void CWaylandBackend::Wayland_WPColorManager_SupportedIntent( wp_color_manager_v1 *pWPColorManager, uint32_t uRenderIntent )
    {
        m_WPColorManagerFeatures.eRenderIntents.push_back( static_cast<wp_color_manager_v1_render_intent>( uRenderIntent ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedFeature( wp_color_manager_v1 *pWPColorManager, uint32_t uFeature )
    {
        m_WPColorManagerFeatures.eFeatures.push_back( static_cast<wp_color_manager_v1_feature>( uFeature ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedTFNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uTF )
    {
        m_WPColorManagerFeatures.eTransferFunctions.push_back( static_cast<wp_color_manager_v1_transfer_function>( uTF ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_SupportedPrimariesNamed( wp_color_manager_v1 *pWPColorManager, uint32_t uPrimaries )
    {
        m_WPColorManagerFeatures.ePrimaries.push_back( static_cast<wp_color_manager_v1_primaries>( uPrimaries ) );
    }
    void CWaylandBackend::Wayland_WPColorManager_ColorManagerDone( wp_color_manager_v1 *pWPColorManager )
    {

    }

    // An image description may be used only once its ready event has arrived,
    // and never after failed. Returns whether it is ready; the caller
    // destroys one that is not.
    bool CWaylandBackend::WaitForImageDescription( wp_image_description_v1 *pImageDescription )
    {
        m_pAwaitedImageDescription = pImageDescription;
        m_eAwaitedImageDescriptionStatus = ImageDescriptionStatus::Pending;
        wp_image_description_v1_add_listener( pImageDescription, &s_ImageDescriptionListener, this );

        // Hosts answer at once. The bound keeps one that never does from
        // holding the compositor thread.
        const uint64_t ulDeadlineNanos = get_time_in_nanos() + 1'000'000'000ul;
        while ( m_eAwaitedImageDescriptionStatus == ImageDescriptionStatus::Pending )
        {
            const uint64_t ulNowNanos = get_time_in_nanos();
            if ( ulNowNanos >= ulDeadlineNanos )
                break;

            if ( wl_display_prepare_read_queue( m_pDisplay, m_pImageDescriptionQueue ) != 0 )
            {
                if ( wl_display_dispatch_queue_pending( m_pDisplay, m_pImageDescriptionQueue ) < 0 )
                    break;
                continue;
            }

            pollfd pollfd =
            {
                .fd     = wl_display_get_fd( m_pDisplay ),
                .events = POLLIN,
            };
            if ( wl_display_flush( m_pDisplay ) < 0 )
            {
                if ( errno != EAGAIN )
                {
                    wl_display_cancel_read( m_pDisplay );
                    break;
                }
                pollfd.events |= POLLOUT;
            }

            const int nTimeoutMs = int( ( ulDeadlineNanos - ulNowNanos + 999'999ul ) / 1'000'000ul );
            const int nRet = poll( &pollfd, 1, nTimeoutMs );
            if ( nRet <= 0 || !( pollfd.revents & POLLIN ) )
            {
                const bool bRetry = nRet < 0 ? errno == EINTR || errno == EAGAIN
                    : nRet > 0 && ( pollfd.revents & POLLOUT ) && !( pollfd.revents & ( POLLERR | POLLHUP | POLLNVAL ) );
                wl_display_cancel_read( m_pDisplay );
                if ( bRetry )
                    continue;
                break;
            }

            if ( wl_display_read_events( m_pDisplay ) < 0 )
                break;
            if ( wl_display_dispatch_queue_pending( m_pDisplay, m_pImageDescriptionQueue ) < 0 )
                break;
        }

        m_pAwaitedImageDescription = nullptr;
        if ( m_eAwaitedImageDescriptionStatus == ImageDescriptionStatus::Pending )
            xdg_log.warnf( "The host did not make an image description ready." );
        return m_eAwaitedImageDescriptionStatus == ImageDescriptionStatus::Ready;
    }

    void CWaylandBackend::Wayland_ImageDescription_Failed( wp_image_description_v1 *pImageDescription, uint32_t uCause, const char *pszMessage )
    {
        xdg_log.warnf( "The host failed an image description: %s (cause %u)", pszMessage, uCause );
        if ( pImageDescription == m_pAwaitedImageDescription )
            m_eAwaitedImageDescriptionStatus = ImageDescriptionStatus::Failed;
    }
    void CWaylandBackend::Wayland_ImageDescription_Ready( wp_image_description_v1 *pImageDescription, uint32_t uIdentity )
    {
        if ( pImageDescription == m_pAwaitedImageDescription )
            m_eAwaitedImageDescriptionStatus = ImageDescriptionStatus::Ready;
    }
    void CWaylandBackend::Wayland_ImageDescription_Ready2( wp_image_description_v1 *pImageDescription, uint32_t uIdentityHi, uint32_t uIdentityLo )
    {
        Wayland_ImageDescription_Ready( pImageDescription, uIdentityLo );
    }

    // Data Source

    void CWaylandBackend::Wayland_DataSource_Send( struct wl_data_source *pSource, const char *pMime, int nFd )
    {
        m_Selection.SendContents( m_pClipboard, pMime, nFd );
    }
    void CWaylandBackend::Wayland_DataSource_Cancelled( struct wl_data_source *pSource )
    {
        wl_data_source_destroy( pSource );
    }

    // Primary Selection Source

    void CWaylandBackend::Wayland_PrimarySelectionSource_Send( struct zwp_primary_selection_source_v1 *pSource, const char *pMime, int nFd )
    {
        m_Selection.SendContents( m_pPrimarySelection, pMime, nFd );
    }
    void CWaylandBackend::Wayland_PrimarySelectionSource_Cancelled( struct zwp_primary_selection_source_v1 *pSource)
    {
        zwp_primary_selection_source_v1_destroy( pSource );
    }

    ///////////////////////
    // CWaylandInputThread
    ///////////////////////

    CWaylandInputThread::~CWaylandInputThread()
    {
        if ( m_Thread.joinable() )
        {
            m_Waiter.Shutdown();
            m_Thread.join();
            // Drain pending input and disarm the command thread's wakeup
            // before destroying the waiter or the backend it belongs to.
            wlserver_emit_and_wait( [] { wlserver.sync_host_cursor = {}; } );
        }
    }

    bool CWaylandInputThread::Init( CWaylandBackend *pBackend )
    {
        m_pBackend = pBackend;

        if ( !( m_pXkbContext = xkb_context_new( XKB_CONTEXT_NO_FLAGS ) ) )
        {
            xdg_log.errorf( "Couldn't create xkb context." );
            return false;
        }

        if ( !( m_pQueue = wl_display_create_queue( m_pBackend->GetDisplay() ) ) )
        {
            xdg_log.errorf( "Couldn't create input thread queue." );
            return false;
        }

        if ( !( m_pDisplayWrapper = QueueLaunder( m_pBackend->GetDisplay() ) ) )
        {
            xdg_log.errorf( "Couldn't create display proxy for input thread" );
            return false;
        }

        wl_registry *pRegistry;
        if ( !( pRegistry = wl_display_get_registry( m_pDisplayWrapper.get() ) ) )
        {
            xdg_log.errorf( "Couldn't create registry for input thread" );
            return false;
        }
        wl_registry_add_listener( pRegistry, &s_RegistryListener, this );

        wl_display_roundtrip_queue( pBackend->GetDisplay(), m_pQueue );
        wl_display_roundtrip_queue( pBackend->GetDisplay(), m_pQueue );

        wl_registry_destroy( pRegistry );
        pRegistry = nullptr;

        if ( !m_pSeat || !m_pRelativePointerManager )
        {
            xdg_log.errorf( "Couldn't create Wayland input objects." );
            return false;
        }

        if (m_pBackend->m_bHostXTestInputRequested)
        {
            m_pHostXTestInput = std::make_unique<HostXTestInput>();
            // Init runs before main replaces DISPLAY with the nested server.
            if (!m_pHostXTestInput->Init(getenv("DISPLAY")))
            {
                xdg_log.errorf("Host XTEST input bridge unavailable; using normal Wayland input.");
                m_pHostXTestInput.reset();
            }
            else
                xdg_log.infof("Host XTEST mouse and keyboard bridge enabled (experimental).");
        }

        // Pointer enter can request a fresh sample as soon as dispatch starts.
        if ( CanWarpPointer() )
        {
            wlserver_emit_and_wait( [this]
            {
                wlserver.sync_host_cursor = [this] { SyncHostCursor(); };
            } );
        }
        m_Thread = std::thread{ [this] { ThreadFunc(); } };
        return true;
    }

    // The display connection is dead by the time we get here, so say why before we shut down.
    static void LogDisplayError( const char *pszWhat, wl_display *pDisplay )
    {
        int nError = wl_display_get_error( pDisplay );

        if ( nError == EPROTO )
        {
            const wl_interface *pInterface = nullptr;
            uint32_t uId = 0;
            uint32_t uCode = wl_display_get_protocol_error( pDisplay, &pInterface, &uId );

            xdg_log.errorf( "%s: protocol error %u on %s@%u", pszWhat, uCode, pInterface ? pInterface->name : "<unknown>", uId );
        }
        else
        {
            xdg_log.errorf( "%s: %s", pszWhat, strerror( nError ) );
        }
    }

    void CWaylandInputThread::ThreadFunc()
    {
        if ( !m_Waiter.IsRunning() )
            return;

        int nFD = wl_display_get_fd( m_pBackend->GetDisplay() );
        if ( nFD < 0 )
        {
            xdg_log.errorf( "Couldn't get Wayland display fd for input thread." );
            abort();
        }

        // The host closing the connection arrives as EPOLLHUP, which the
        // default hang-up handler would turn into an abort.
        bool bHungUp = false;
        CFunctionWaitable waitable( nFD, nullptr, [&bHungUp]() { bHungUp = true; } );
        m_Waiter.AddWaitable( &waitable );
        if (m_pHostXTestInput)
        {
            if (!m_Waiter.AddWaitable(m_pHostXTestInput.get()) ||
                !m_Waiter.AddWaitable(m_pHostXTestInput->CaptureWaitable()))
            {
                m_Waiter.RemoveWaitable(m_pHostXTestInput.get());
                m_pHostXTestInput.reset();
            }
            else
                m_pBackend->SetHostXTestInputActive(true);
        }
        defer(
            if (m_pHostXTestInput)
            {
                std::shared_lock dispatchLock{ m_mutCursorSurface };
                ReleaseXTestKeys();
                m_Waiter.RemoveWaitable(m_pHostXTestInput.get());
                m_Waiter.RemoveWaitable(m_pHostXTestInput->CaptureWaitable());
                m_pHostXTestInput.reset();
            }
        );

        int nRet = 0;
        while ( m_Waiter.IsRunning() )
        {
            int nPollTimeoutMs = -1;
            {
                std::shared_lock dispatchLock{ m_mutCursorSurface };

                if ( ( nRet = wl_display_dispatch_queue_pending( m_pBackend->GetDisplay(), m_pQueue ) ) < 0 )
                {
                    LogDisplayError( "Failed to dispatch input thread queue", m_pBackend->GetDisplay() );
                    raise( SIGTERM );
                    return;
                }

                if ( m_bPendingRelativePointerUpdate.exchange( false ) )
                    UpdateRelativePointer();

                if (m_pHostXTestInput)
                {
                    // Wayland focus events above take precedence over queued X input.
                    const bool bFocused = m_bKeyboardEntered && m_pXTestKeyboardSurface;
                    const bool bMore = m_pHostXTestInput->Dispatch(bFocused, [&](uint32_t key, bool pressed) {
                        HandleKey(key, pressed, xtest_input::KeySource::XTest);
                    }, [&](double dx, double dy) {
                        wlserver_emit( [dx, dy, time = ++m_uFakeTimestamp] { wlserver_mousemotion( dx, dy, time ); } );
                    });
                    if (m_pHostXTestInput->Failed())
                    {
                        xdg_log.errorf("Host XTEST capture or recording failed; disabling it until restart.");
                        ReleaseXTestKeys();
                        m_Waiter.RemoveWaitable(m_pHostXTestInput.get());
                        m_Waiter.RemoveWaitable(m_pHostXTestInput->CaptureWaitable());
                        m_pHostXTestInput.reset();
                        m_pBackend->SetHostXTestInputActive(false);
                    }
                    // A zero timeout revisits buffered XCB data after polling
                    // and dispatching Wayland focus events and shutdown nudges.
                    if (m_pHostXTestInput)
                        nPollTimeoutMs = bMore ? 0 : m_pHostXTestInput->CaptureRetryDelayMs();
                }
            }

            if ( m_bHostCursorPending )
                WarpHostCursor();

            if ( ( nRet = wl_display_prepare_read_queue( m_pBackend->GetDisplay(), m_pQueue ) ) < 0 )
            {
                if ( errno == EAGAIN || errno == EINTR )
                    continue;

                LogDisplayError( "Failed to prepare read of input thread queue", m_pBackend->GetDisplay() );
                raise( SIGTERM );
                return;
            }

            if ( ( nRet = m_Waiter.PollEvents( nPollTimeoutMs ) ) <= 0 )
            {
                wl_display_cancel_read( m_pBackend->GetDisplay() );
                if ( nRet < 0 )
                {
                    xdg_log.errorf_errno( "Input thread poll failed" );
                    raise( SIGTERM );
                    return;
                }

                assert( nRet == 0 );
                continue;
            }

            if ( bHungUp )
            {
                wl_display_cancel_read( m_pBackend->GetDisplay() );
                xdg_log.errorf( "Host Wayland display hung up" );
                raise( SIGTERM );
                return;
            }

            // XTEST and nudge readiness do not imply Wayland socket readiness.
            // Errors still reach wl_display_read_events and fail; a hangup the
            // waiter saw is handled above.
            pollfd waylandPoll = { .fd = nFD, .events = POLLIN };
            if (poll(&waylandPoll, 1, 0) == 0)
            {
                wl_display_cancel_read(m_pBackend->GetDisplay());
                continue;
            }
            if ( ( nRet = wl_display_read_events( m_pBackend->GetDisplay() ) ) < 0 )
            {
                LogDisplayError( "Failed to read events on input thread", m_pBackend->GetDisplay() );
                raise( SIGTERM );
                return;
            }

            // Reading also queues releases and presentation feedback for steamcompmgr.
            nudge_steamcompmgr();
        }
    }

    template <typename T>
    std::shared_ptr<T> CWaylandInputThread::QueueLaunder( T* pObject )
    {
        if ( !pObject )
            return nullptr;

        T *pObjectWrapper = (T*)wl_proxy_create_wrapper( (void *)pObject );
        if ( !pObjectWrapper )
            return nullptr;
        wl_proxy_set_queue( (wl_proxy *)pObjectWrapper, m_pQueue );

        return std::shared_ptr<T>{ pObjectWrapper, []( T *pThing ){ wl_proxy_wrapper_destroy( (void *)pThing ); } };
    }

    void CWaylandInputThread::ForgetSurfaceLocked( wl_surface *pSurface )
    {
        wl_surface *pExpected = pSurface;
        m_pCurrentCursorSurface.compare_exchange_strong( pExpected, nullptr );
        if (m_pXTestKeyboardSurface == pSurface)
        {
            if (m_pHostXTestInput) m_pHostXTestInput->SetFocused(false);
            ReleaseXTestKeys();
            m_pXTestKeyboardSurface = nullptr;
        }
    }

    void CWaylandInputThread::SetRelativePointer( bool bRelative )
    {
        if ( m_bRelativePointerRequested.exchange( bRelative ) == bRelative )
            return;
        m_bPendingRelativePointerUpdate = true;
        m_Waiter.Nudge();
    }

    void CWaylandInputThread::UpdateRelativePointer()
    {
        const bool bRelative = m_bRelativePointerRequested.load() && m_pPointer && m_pRelativePointerManager;
        if ( bRelative == bool( m_pRelativePointer ) )
            return;

        if ( !bRelative )
        {
            m_pRelativePointer = nullptr;
        }
        else
        {
            m_pRelativePointer.reset( zwp_relative_pointer_manager_v1_get_relative_pointer( m_pRelativePointerManager, m_pPointer ) );
            if ( m_pRelativePointer )
                zwp_relative_pointer_v1_add_listener( m_pRelativePointer.get(), &s_RelativePointerListener, this );
        }
    }

    void CWaylandInputThread::SyncHostCursor()
    {
        assert( wlserver_is_command_thread() );
        const bool bResync = m_bHostCursorRefreshRequested.exchange( false );
        if ( !m_pBackend->IsPointerLockedOn( m_pCurrentCursorSurface.load() ) )
            return;

        // Sample the position with the transform that triggered the wake.
        // A later motion can replace the position, but must keep a forced warp.
        auto oPosition = wlserver_cursor_output_position();
        bool bWake;
        {
            std::lock_guard lock{ m_mutHostCursor };
            m_oHostCursorPosition = oPosition;
            m_bForceHostCursorWarp |= bResync;
            bWake = !m_bHostCursorPending.exchange( true );
        }
        if ( bWake )
            m_Waiter.Nudge();
    }

    void CWaylandInputThread::ResyncHostCursor()
    {
        if ( !CanWarpPointer() || m_bHostCursorRefreshRequested.exchange( true ) )
            return;

        // A host move or lock change need not move the guest pointer.
        // Request a fresh sample through the hook disarmed at shutdown.
        wlserver_emit( []
        {
            if ( wlserver.sync_host_cursor )
                wlserver.sync_host_cursor();
        } );
    }

    void CWaylandInputThread::WarpHostCursor()
    {
        std::optional<std::pair<double, double>> oPosition;
        {
            std::lock_guard lock{ m_mutHostCursor };
            m_bHostCursorPending = false;
            oPosition = m_oHostCursorPosition;
            if ( std::exchange( m_bForceHostCursorWarp, false ) )
                m_oLastHostCursorWarp.reset();
        }
        if ( !oPosition )
            return;

        std::shared_lock dispatchLock{ m_mutCursorSurface };
        wl_surface *pSurface = m_pCurrentCursorSurface.load();
        if ( !m_pPointer || !m_bMouseEntered || !pSurface || !m_pBackend->ShowsCursorWhileLocked( pSurface ) ||
             m_pBackend->ShouldCompositeCursor( pSurface, g_bForceRelativeMouse ) )
            return;

        CWaylandPlane *pPlane = (CWaylandPlane *)wl_surface_get_user_data( pSurface );
        if ( !pPlane )
            return;

        auto oState = pPlane->GetCurrentState();
        if ( !oState )
            return;

        const std::pair<wl_fixed_t, wl_fixed_t> warp
        {
            wl_fixed_from_double( app_viewport::OutputCoordinateToSurface( oPosition->first, oState->uFractionalScale, oState->nOutputX ) ),
            wl_fixed_from_double( app_viewport::OutputCoordinateToSurface( oPosition->second, oState->uFractionalScale, oState->nOutputY ) ),
        };
        if ( warp == m_oLastHostCursorWarp )
            return;

        wp_pointer_warp_v1_warp_pointer( m_pPointerWarp, pSurface, m_pPointer, warp.first, warp.second, m_uPointerEnterSerial );
        m_oLastHostCursorWarp = warp;
        wl_display_flush( m_pBackend->GetDisplay() );
    }

    static bool IsHotkey( uint32_t uKey )
    {
        switch ( uKey )
        {
            case KEY_F:
            case KEY_N:
            case KEY_B:
            case KEY_U:
            case KEY_Y:
            case KEY_T:
            case KEY_I:
            case KEY_O:
            case KEY_S:
                return true;
            default:
                return false;
        }
    }

    void CWaylandInputThread::HandleKey( uint32_t uKey, bool bPressed, xtest_input::KeySource eSource )
    {
        // Consumed native shortcuts never own a forwarded key. In particular,
        // a physical Meta+F must not consume or delay an emulated F hold.
        if ( eSource == xtest_input::KeySource::Wayland )
        {
            if ( bPressed && m_uScancodesConsumed.contains( uKey ) )
                return;
            if ( !bPressed && m_uScancodesConsumed.erase( uKey ) )
            {
                RunHotkey( uKey );
                return;
            }
            if ( bPressed && !m_KeyboardState.Held( eSource, uKey ) &&
                 ( m_KeyboardState.WaylandModifiers() & m_uModMask[ GAMESCOPE_WAYLAND_MOD_META ] ) && IsHotkey( uKey ) )
            {
                m_uScancodesConsumed.insert( uKey );
                return;
            }
        }
        const auto before = m_KeyboardState.CombinedModifiers();
        if ( m_KeyboardState.Set( eSource, uKey, bPressed ) )
            wlserver_emit( [uKey, bPressed, time = ++m_uFakeTimestamp] { wlserver_key( uKey, bPressed, time ); } );
        if ( before != m_KeyboardState.CombinedModifiers() )
            QueueKeyboardState();
    }

    void CWaylandInputThread::RunHotkey( uint32_t uKey )
    {
        switch ( uKey )
        {
            case KEY_F:
                if ( CWaylandConnector *pConnector = static_cast< CWaylandConnector * >( m_pBackend->GetCurrentConnector() ) )
                    pConnector->SetFullscreen( !g_bFullscreen );
                break;

            case KEY_N:
                g_wantedUpscaleFilter = GamescopeUpscaleFilter::PIXEL;
                break;

            case KEY_B:
                g_wantedUpscaleFilter = GamescopeUpscaleFilter::LINEAR;
                break;

            case KEY_U:
                g_wantedUpscaleFilter = ( g_wantedUpscaleFilter == GamescopeUpscaleFilter::FSR ) ?
                    GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::FSR;
                break;

            case KEY_Y:
                g_wantedUpscaleFilter = ( g_wantedUpscaleFilter == GamescopeUpscaleFilter::NIS ) ?
                    GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::NIS;
                break;

            case KEY_T:
                g_wantedUpscaleFilter = ( g_wantedUpscaleFilter == GamescopeUpscaleFilter::SGSR ) ?
                    GamescopeUpscaleFilter::LINEAR : GamescopeUpscaleFilter::SGSR;
                break;

            case KEY_I:
                g_upscaleFilterSharpness = std::min( 20, g_upscaleFilterSharpness + 1 );
                break;

            case KEY_O:
                g_upscaleFilterSharpness = std::max( 0, g_upscaleFilterSharpness - 1 );
                break;

            case KEY_S:
                gamescope::CScreenshotManager::Get().TakeScreenshot( true );
                break;

            default:
                break;
        }
    }

    void CWaylandInputThread::ReleaseHeldKeys()
    {
        QueueKeyboardState( m_KeyboardState.ReleaseAll() );
        m_uScancodesConsumed.clear();
        m_pXTestKeyboardSurface = nullptr;
        if ( m_pHostXTestInput )
            m_pHostXTestInput->SetFocused( false );
    }

    void CWaylandInputThread::ReleaseXTestKeys()
    {
        const auto before = m_KeyboardState.CombinedModifiers();
        auto released = m_KeyboardState.ReleaseXTest();
        QueueKeyboardState( std::move( released ), before != m_KeyboardState.CombinedModifiers() );
    }

    void CWaylandInputThread::QueueKeyboardState( std::vector<uint32_t> released, bool updateModifiers )
    {
        if ( released.empty() && !updateModifiers )
            return;

        // Reserve the release timestamps here. The input thread may already be
        // using a different keymap or focus by the time the command runs.
        const uint32_t firstTime = m_uFakeTimestamp + 1;
        m_uFakeTimestamp += released.size();
        wlserver_emit( [released = std::move( released ), firstTime, updateModifiers,
                        names = m_pKeymapNames, mods = m_KeyboardState.CombinedModifiers()]
        {
            uint32_t time = firstTime;
            for ( uint32_t key : released )
                wlserver_key( key, false, time++ );
            if ( updateModifiers )
                wlserver_modifiers( names.get(), mods.depressed, mods.latched, mods.locked, mods.group );
        } );
    }

    // Registry

    void CWaylandInputThread::Wayland_Registry_Global( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion )
    {
        if ( !strcmp( pInterface, wl_seat_interface.name ) && uVersion >= 8u )
        {
            m_pSeat = (wl_seat *)wl_registry_bind( pRegistry, uName, &wl_seat_interface, 8u );
            wl_seat_add_listener( m_pSeat, &s_SeatListener, this );
        }
        else if ( !strcmp( pInterface, zwp_relative_pointer_manager_v1_interface.name ) )
        {
            m_pRelativePointerManager = (zwp_relative_pointer_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwp_relative_pointer_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, wp_pointer_warp_v1_interface.name ) )
        {
            m_pPointerWarp = (wp_pointer_warp_v1 *)wl_registry_bind( pRegistry, uName, &wp_pointer_warp_v1_interface, 1u );
        }
    }

    // Seat

    void CWaylandInputThread::Wayland_Seat_Capabilities( wl_seat *pSeat, uint32_t uCapabilities )
    {
        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_POINTER ) != !!m_pPointer )
        {
            if ( m_pPointer )
            {
                wlserver_emit( wlserver_pointer_left );

                wl_pointer *pPointer = m_pPointer;
                m_pPointer = nullptr;
                UpdateRelativePointer();
                wl_pointer_release( pPointer );

                m_ofPendingCursorX.reset();
                m_ofPendingCursorY.reset();
                m_oUnlockedPointerPosition.reset();
                m_pCurrentCursorSurface = nullptr;
                m_bMouseEntered = false;
                m_uPointerEnterSerial = 0;
                m_flScrollAccum[0] = 0.0;
                m_flScrollAccum[1] = 0.0;
                m_uAxisSource = WL_POINTER_AXIS_SOURCE_WHEEL;
            }
            else
            {
                wl_pointer *pPointer = wl_seat_get_pointer( m_pSeat );
                wl_pointer_add_listener( pPointer, &s_PointerListener, this );
                m_pPointer = pPointer;
                UpdateRelativePointer();
            }
        }

        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_KEYBOARD ) != !!m_pKeyboard )
        {
            if ( m_pKeyboard )
            {
                wl_keyboard_release( m_pKeyboard );
                m_pKeyboard = nullptr;

                if ( m_bKeyboardEntered )
                {
                    m_bKeyboardEntered = false;
                    ReleaseHeldKeys();
                }
            }
            else
            {
                m_pKeyboard = wl_seat_get_keyboard( m_pSeat );
                wl_keyboard_add_listener( m_pKeyboard, &s_KeyboardListener, this );
            }
        }

        if ( !!( uCapabilities & WL_SEAT_CAPABILITY_TOUCH ) != !!m_pTouch )
        {
            if ( m_pTouch )
            {
                Wayland_Touch_Cancel( m_pTouch );
                wl_touch_release( m_pTouch );
                m_pTouch = nullptr;
            }
            else
            {
                m_pTouch = wl_seat_get_touch( m_pSeat );
                wl_touch_add_listener( m_pTouch, &s_TouchListener, this );
            }
        }
    }

    void CWaylandInputThread::Wayland_Seat_Name( wl_seat *pSeat, const char *pName )
    {
        xdg_log.infof( "Seat name: %s", pName );
    }

    // Pointer

	void CWaylandInputThread::Wayland_Pointer_Enter( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
	{
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

		m_pCurrentCursorSurface = pSurface;
		m_oUnlockedPointerPosition.reset();
		m_bMouseEntered = true;
		m_uPointerEnterSerial = uSerial;
		m_oLastHostCursorWarp.reset();
		ResyncHostCursor();

		Wayland_Pointer_Motion( pPointer, 0, fSurfaceX, fSurfaceY );
	}
	void CWaylandInputThread::Wayland_Pointer_Leave( wl_pointer *pPointer, uint32_t uSerial, wl_surface *pSurface )
	{
		// wlroots forgets held buttons when its pointer focus changes surface, and the leave precedes that.
		wlserver_emit( wlserver_pointer_left );

		if ( !IsGamescopeToplevel( pSurface ) )
			return;

		m_pCurrentCursorSurface = nullptr;
		m_oUnlockedPointerPosition.reset();
		m_bMouseEntered = false;
	}
    bool CWaylandInputThread::UsesRelativePointerMotion( wl_surface *pSurface ) const
    {
        // A forced relative pointer survives escape so the next lock can
        // resume immediately. Only integrate its deltas while locked or when
        // XTEST drives the guest pointer independently of the host.
        return m_pRelativePointer && ( !g_bForceRelativeMouse ||
            m_pBackend->IsPointerLockedOn( pSurface ) ||
            ( m_pHostXTestInput && m_pXTestKeyboardSurface ) );
    }

	void CWaylandInputThread::Wayland_Pointer_Motion( wl_pointer *pPointer, uint32_t uTime, wl_fixed_t fSurfaceX, wl_fixed_t fSurfaceY )
	{
		// Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
		if ( !m_bMouseEntered )
			return;

		wl_surface *pCursorSurface = m_pCurrentCursorSurface.load();
		if ( !pCursorSurface )
			return;

        if ( UsesRelativePointerMotion( pCursorSurface ) )
        {
            // The host moved the surface under its locked pointer.
            if ( m_pBackend->ShowsCursorWhileLocked( pCursorSurface ) )
                ResyncHostCursor();
            return;
        }

        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
        {
            // Don't do any motion/movement stuff if we don't have kb focus
            m_ofPendingCursorX = fSurfaceX;
            m_ofPendingCursorY = fSurfaceY;
            return;
        }

        if ( g_bForceRelativeMouse )
        {
            // Escaped from the forced lock: the host draws its own pointer. Keep
            // the nested pointer on it only while the app shows a cursor. An app
            // with its cursor hidden reads pointer movement as mouse look, so the
            // host position would turn its camera; leave its pointer still.
            if ( !m_pBackend->NestedCursorShown() )
            {
                m_oUnlockedPointerPosition.reset();
                return;
            }
            m_oUnlockedPointerPosition = std::pair{ fSurfaceX, fSurfaceY };
        }

        if ( auto motion = MapAbsoluteMotion( pCursorSurface, fSurfaceX, fSurfaceY ) )
            wlserver_emit( [event = *motion] { event.Send(); } );
    }

    static glm::dvec2 SurfaceToOutput( const WaylandPlaneState &state, wl_fixed_t fX, wl_fixed_t fY )
    {
        double flX = app_viewport::SurfaceCoordinateToOutput( wl_fixed_to_double( fX ), state.uFractionalScale, state.nOutputX, g_nOutputWidth );
        double flY = app_viewport::SurfaceCoordinateToOutput( wl_fixed_to_double( fY ), state.uFractionalScale, state.nOutputY, g_nOutputHeight );
        return { flX, flY };
    }

    // Read the host plane under the dispatch lock. No proxy or plane pointer
    // crosses into the nested server's command queue.
    std::optional<CWaylandInputThread::AbsoluteMotion> CWaylandInputThread::MapAbsoluteMotion( wl_surface *pSurface, wl_fixed_t x, wl_fixed_t y )
    {
        auto *pPlane = static_cast<CWaylandPlane *>( wl_surface_get_user_data( pSurface ) );
        if ( !pPlane )
            return std::nullopt;

        auto state = pPlane->GetCurrentState();
        if ( !state )
            return std::nullopt;

        const auto position = SurfaceToOutput( *state, x, y );
        return AbsoluteMotion{ position.x, position.y, ++m_uFakeTimestamp };
    }

    void CWaylandInputThread::Wayland_Pointer_Button( wl_pointer *pPointer, uint32_t uSerial, uint32_t uTime, uint32_t uButton, uint32_t uState )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;
        const bool bPressed = uState == WL_POINTER_BUTTON_STATE_PRESSED;
        // Don't do any motion/movement stuff if we don't have kb focus
        if ( bPressed && !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        // The guest may have warped since the last host motion. Reposition
        // and press in one command so another warp cannot split the pair.
        std::optional<AbsoluteMotion> motion;
        wl_surface *pCursorSurface = m_pCurrentCursorSurface.load();
        if ( bPressed && pCursorSurface && m_oUnlockedPointerPosition && !UsesRelativePointerMotion( pCursorSurface ) )
        {
            auto [ x, y ] = *m_oUnlockedPointerPosition;
            motion = MapAbsoluteMotion( pCursorSurface, x, y );
        }
        wlserver_emit( [motion, uButton, bPressed, time = ++m_uFakeTimestamp]
        {
            if ( motion )
                motion->Send();
            wlserver_mousebutton( uButton, bPressed, time );
        } );
    }
    void CWaylandInputThread::Wayland_Pointer_Axis( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis, wl_fixed_t fValue )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Source( wl_pointer *pPointer, uint32_t uAxisSource )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;

        m_uAxisSource = uAxisSource;
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Stop( wl_pointer *pPointer, uint32_t uTime, uint32_t uAxis )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Discrete( wl_pointer *pPointer, uint32_t uAxis, int32_t nDiscrete )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;
    }
    void CWaylandInputThread::Wayland_Pointer_Axis_Value120( wl_pointer *pPointer, uint32_t uAxis, int32_t nValue120 )
    {
        // Ignore any pointer events for which the `enter` event surface didn't pass `IsGamescopeToplevel` (libdecor frame)
        if ( !m_bMouseEntered )
            return;
        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        assert( uAxis == WL_POINTER_AXIS_VERTICAL_SCROLL || uAxis == WL_POINTER_AXIS_HORIZONTAL_SCROLL );

        // Vertical is first in the wl_pointer_axis enum, flip y,x -> x,y
        m_flScrollAccum[ !uAxis ] += nValue120 / 120.0;
    }
    void CWaylandInputThread::Wayland_Pointer_Frame( wl_pointer *pPointer )
    {
        defer( m_uAxisSource = WL_POINTER_AXIS_SOURCE_WHEEL );
        double flX = m_flScrollAccum[0];
        double flY = m_flScrollAccum[1];
        m_flScrollAccum[0] = 0.0;
        m_flScrollAccum[1] = 0.0;

        if ( !cv_wayland_mouse_warp_without_keyboard_focus && !m_bKeyboardEntered )
            return;

        if ( m_uAxisSource != WL_POINTER_AXIS_SOURCE_WHEEL )
            return;

        if ( flX == 0.0 && flY == 0.0 )
            return;

        wlserver_emit( [flX, flY, uFakeTime = ++m_uFakeTimestamp] { wlserver_mousewheel( flX, flY, uFakeTime ); } );
    }

    // Keyboard

    void CWaylandInputThread::Wayland_Keyboard_Keymap( wl_keyboard *pKeyboard, uint32_t uFormat, int32_t nFd, uint32_t uSize )
    {
        // We are not doing much with the keymap, we pass keycodes thru.
        // Ideally we'd use this to influence our keymap to clients, eg. x server.

        defer( close( nFd ) );
        if ( uFormat != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 )
		return;

        char *pMap = (char *)mmap( nullptr, uSize, PROT_READ, MAP_PRIVATE, nFd, 0 );
        if ( !pMap || pMap == MAP_FAILED )
        {
            xdg_log.errorf( "Failed to map keymap fd." );
            return;
        }
        defer( munmap( pMap, uSize ) );

        xkb_keymap *pKeymap = xkb_keymap_new_from_string( m_pXkbContext, pMap, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS );
        if ( !pKeymap )
        {
            xdg_log.errorf( "Failed to create xkb_keymap" );
            return;
        }

        defer( xkb_keymap_unref( pKeymap ) );
        ReleaseXTestKeys();
        m_pKeymapNames = std::make_shared<const xkb_modifiers::KeymapNames>( pKeymap );
        if ( !m_KeyboardState.SetKeymap( pKeymap ) )
            xdg_log.errorf( "Couldn't create XTEST keyboard state; emulated keys will be ignored." );

        for ( uint32_t i = 0; i < GAMESCOPE_WAYLAND_MOD_COUNT; i++ )
        {
            const xkb_mod_index_t uIndex = xkb_keymap_mod_get_index( pKeymap, WaylandModifierToXkbModifierName( ( WaylandModifierIndex ) i ) );
            m_uModMask[ i ] = uIndex < 32 ? ( 1u << uIndex ) : 0u;
        }
    }
    void CWaylandInputThread::Wayland_Keyboard_Enter( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface, wl_array *pKeys )
    {
		if ( !IsGamescopeToplevel( pSurface ) )
			return;

        // Invalidate the old capture boundary before accepting this focus.
        if (m_pHostXTestInput)
            m_pHostXTestInput->Dispatch(false);
        if ( !m_KeyboardState.Empty() || !m_uScancodesConsumed.empty() )
            ReleaseHeldKeys();
        m_pXTestKeyboardSurface = pSurface;
        m_bKeyboardEntered = true;

        if ( m_ofPendingCursorX )
        {
            assert( m_ofPendingCursorY.has_value() );

            Wayland_Pointer_Motion( m_pPointer, 0, *m_ofPendingCursorX, *m_ofPendingCursorY );
            m_ofPendingCursorX = std::nullopt;
            m_ofPendingCursorY = std::nullopt;
        }
    }
    void CWaylandInputThread::Wayland_Keyboard_Leave( wl_keyboard *pKeyboard, uint32_t uSerial, wl_surface *pSurface )
    {
        m_bKeyboardEntered = false;
        ReleaseHeldKeys();
    }
    void CWaylandInputThread::Wayland_Keyboard_Key( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uTime, uint32_t uKey, uint32_t uState )
    {
        if ( !m_bKeyboardEntered )
            return;

        const bool bPressed = uState == WL_KEYBOARD_KEY_STATE_PRESSED;
        HandleKey( uKey, bPressed, xtest_input::KeySource::Wayland );
    }
    void CWaylandInputThread::Wayland_Keyboard_Modifiers( wl_keyboard *pKeyboard, uint32_t uSerial, uint32_t uModsDepressed, uint32_t uModsLatched, uint32_t uModsLocked, uint32_t uGroup )
    {
        m_KeyboardState.SetWaylandModifiers( { uModsDepressed, uModsLatched, uModsLocked, uGroup } );

        if ( !m_bKeyboardEntered )
            return;

        QueueKeyboardState();
    }
    void CWaylandInputThread::Wayland_Keyboard_RepeatInfo( wl_keyboard *pKeyboard, int32_t nRate, int32_t nDelay )
    {
    }

    // Relative Pointer

    void CWaylandInputThread::Wayland_RelativePointer_RelativeMotion( zwp_relative_pointer_v1 *pRelativePointer, uint32_t uTimeHi, uint32_t uTimeLo, wl_fixed_t fDx, wl_fixed_t fDy, wl_fixed_t fDxUnaccel, wl_fixed_t fDyUnaccel )
    {
        if ( !UsesRelativePointerMotion( m_pCurrentCursorSurface.load() ) )
            return;

		// Don't do any motion/movement stuff if we don't have kb focus
		if ( !cv_wayland_mouse_relmotion_without_keyboard_focus && !m_bKeyboardEntered )
			return;

        auto motion = RelativeMotion::FromWayland( uTimeHi, uTimeLo,
            wl_fixed_to_double( fDx ), wl_fixed_to_double( fDy ),
            wl_fixed_to_double( fDxUnaccel ), wl_fixed_to_double( fDyUnaccel ) );
        wlserver_emit( [motion, uFakeTime = ++m_uFakeTimestamp]
        {
            wlserver_mousemotion( motion.rawDx, motion.rawDy, uFakeTime, motion );
        } );
    }

    // Touch

    void CWaylandInputThread::Wayland_Touch_Down( wl_touch *pTouch, uint32_t uSerial, uint32_t uTime, wl_surface *pSurface, int32_t nId, wl_fixed_t fX, wl_fixed_t fY )
    {
        if ( !IsGamescopeToplevel( pSurface ) )
            return;

        CWaylandPlane *pPlane = (CWaylandPlane *)wl_surface_get_user_data( pSurface );
        if ( !pPlane )
            return;

        auto oState = pPlane->GetCurrentState();
        if ( !oState )
            return;

        m_TouchPlaneStates[ nId ] = *oState;
        glm::dvec2 vecPos = SurfaceToOutput( *oState, fX, fY );

        wlserver_emit( [vecPos, nId, uFakeTime = ++m_uFakeTimestamp] { wlserver_touchdown( vecPos.x, vecPos.y, nId, uFakeTime ); } );
    }
    void CWaylandInputThread::Wayland_Touch_Up( wl_touch *pTouch, uint32_t uSerial, uint32_t uTime, int32_t nId )
    {
        // wlserver_touchup releases every emulated button, so only lift touches we put down.
        if ( !m_TouchPlaneStates.erase( nId ) )
            return;

        wlserver_emit( [nId, uFakeTime = ++m_uFakeTimestamp] { wlserver_touchup( nId, uFakeTime ); } );
    }
    void CWaylandInputThread::Wayland_Touch_Motion( wl_touch *pTouch, uint32_t uTime, int32_t nId, wl_fixed_t fX, wl_fixed_t fY )
    {
        auto iter = m_TouchPlaneStates.find( nId );
        if ( iter == m_TouchPlaneStates.end() )
            return;

        glm::dvec2 vecPos = SurfaceToOutput( iter->second, fX, fY );

        wlserver_emit( [vecPos, nId, uFakeTime = ++m_uFakeTimestamp] { wlserver_touchmotion( vecPos.x, vecPos.y, nId, uFakeTime ); } );
    }
    void CWaylandInputThread::Wayland_Touch_Frame( wl_touch *pTouch )
    {
        wlserver_emit( [] { wlserver_touchframe(); } );
    }
    void CWaylandInputThread::Wayland_Touch_Cancel( wl_touch *pTouch )
    {
        std::vector<int32_t> nIds;
        for ( auto &[ nId, state ] : m_TouchPlaneStates )
            nIds.push_back( nId );
        uint32_t uFakeTime = m_uFakeTimestamp + 1;
        m_uFakeTimestamp += nIds.size();

        wlserver_emit( [nIds = std::move( nIds ), uFakeTime]() mutable
        {
            for ( int32_t nId : nIds )
                wlserver_touchup( nId, uFakeTime++ );
            wlserver_touchframe();
        } );

        m_TouchPlaneStates.clear();
    }

    /////////////////////////
    // Backend Instantiator
    /////////////////////////

    template <>
    bool IBackend::Set<CWaylandBackend>()
    {
        return Set( new CWaylandBackend{} );
    }
}
