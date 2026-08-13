#pragma once

#include "gamescope_shared.h"
#include "wayland_selection_helpers.hpp"
#include "wayland_selection_pipes.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <wayland-client.h>
#include <ext-data-control-v1-client-protocol.h>
#include <wlr-data-control-unstable-v1-client-protocol.h>

namespace gamescope
{
    // The compositor owns the host proxies and pending offers. Only the
    // command thread touches pipe watches, including during cancellation.
    // FD handoffs wait to bound queued descriptors. Shutdown drains commands.
    class CWaylandSelection
    {
    public:
        explicit CWaylandSelection( std::function<bool()> hasKeyboardFocus ) : m_HasKeyboardFocus( std::move( hasKeyboardFocus ) ) {}
        void BindGlobal( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion );
        void Init( wl_display *pDisplay, wl_seat *pSeat );
        void Shutdown();
        bool HasDataControl() const { return m_eSelectionTransport != SelectionTransport::Unavailable; }
        void ApplyPendingSelections();
        void RevokeSelection( GamescopeSelection eSelection );
        // Takes ownership of the host reader's fd for either selection protocol.
        void SendContents( std::shared_ptr<const std::string> pContents, const char *pMime, int nFd );
        // Returns false when no data control device carries selections, which
        // leaves the copy to the caller.
        bool SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection );

    private:
        wl_display *m_pDisplay = nullptr;
        const std::function<bool()> m_HasKeyboardFocus;

        // Which data control protocol carries selections. A data control
        // device takes no serial, is not gated on keyboard focus and sends the
        // current selection at bind, so it carries both directions whenever
        // either side changes. X11's None is a macro here, hence Unavailable.
        enum class SelectionTransport
        {
            Unavailable,
            ExtDataControl,
            WlrDataControl,
        };
        SelectionTransport m_eSelectionTransport = SelectionTransport::Unavailable;

        // Selections over ext-data-control-v1: one device carries both
        // selections in both directions.
        void Wayland_ExtDataControlDevice_DataOffer( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer );
        void Wayland_ExtDataControlDevice_Selection( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer );
        void Wayland_ExtDataControlDevice_Finished( ext_data_control_device_v1 *pDevice );
        void Wayland_ExtDataControlDevice_PrimarySelection( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer );
        static const ext_data_control_device_v1_listener s_ExtDataControlDeviceListener;

        static void Wayland_ExtDataControlOffer_Offer( void *pData, ext_data_control_offer_v1 *pOffer, const char *pMime );
        static const ext_data_control_offer_v1_listener s_ExtDataControlOfferListener;

        void Wayland_ExtDataControlSource_Send( ext_data_control_source_v1 *pSource, const char *pMime, int nFd );
        void Wayland_ExtDataControlSource_Cancelled( ext_data_control_source_v1 *pSource );
        static const ext_data_control_source_v1_listener s_ExtDataControlSourceListener;

        // The same again over wlr-data-control-v1, for a host that has only that one.
        void Wayland_WlrDataControlDevice_DataOffer( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer );
        void Wayland_WlrDataControlDevice_Selection( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer );
        void Wayland_WlrDataControlDevice_Finished( zwlr_data_control_device_v1 *pDevice );
        void Wayland_WlrDataControlDevice_PrimarySelection( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer );
        static const zwlr_data_control_device_v1_listener s_WlrDataControlDeviceListener;

        static void Wayland_WlrDataControlOffer_Offer( void *pData, zwlr_data_control_offer_v1 *pOffer, const char *pMime );
        static const zwlr_data_control_offer_v1_listener s_WlrDataControlOfferListener;

        void Wayland_WlrDataControlSource_Send( zwlr_data_control_source_v1 *pSource, const char *pMime, int nFd );
        void Wayland_WlrDataControlSource_Cancelled( zwlr_data_control_source_v1 *pSource );
        static const zwlr_data_control_source_v1_listener s_WlrDataControlSourceListener;

        // Takes the offer. Replacing an offer withdraws old host text at once;
        // requesting the new contents waits for keyboard focus.
        template <typename Protocol>
        void OnHostSelection( GamescopeSelection eSelection, typename Protocol::OfferProxy *pOffer );
        void ApplyPendingSelection( GamescopeSelection eSelection );
        // The host withdrew data control: drops both sources, empties the
        // session's selections and stops carrying them.
        template <typename Protocol>
        void OnDataControlFinished();

        struct SelectionOffer;
        int ReceiveOffer( SelectionOffer &offer, const char *pszMimeType );
        void WatchSelectionRead( GamescopeSelection eSelection, int nFd, const char *pszMimeType );

        // Offers the contents of eSelection to the host over whichever
        // protocol carries selections.
        void PublishSelection( GamescopeSelection eSelection );
        template <typename Protocol>
        void PublishSelectionFor( GamescopeSelection eSelection );

        // Serves a send event for whichever selection pSource owns. Both
        // selections share a source type, so the owner is found by identity
        // rather than by the callback that delivered it.
        void SendSelectionSource( void *pSource, const char *pMime, int nFd );
        void DisownSelectionSource( void *pSource );
        template <typename Protocol>
        void DestroySelectionSource( void *pSource );

        ext_data_control_manager_v1 *m_pExtDataControlManager = nullptr;
        ext_data_control_device_v1 *m_pExtDataControlDevice = nullptr;

        zwlr_data_control_manager_v1 *m_pWlrDataControlManager = nullptr;
        zwlr_data_control_device_v1 *m_pWlrDataControlDevice = nullptr;

        // The proxy supplies the MIME events. Its selection event hands
        // ownership to the pending slot until focus, replacement or shutdown.
        struct SelectionOffer
        {
            std::vector<std::string> mimeTypes;
            virtual void Receive( const char *pMime, int nFd ) = 0;
            virtual ~SelectionOffer() = default;
        };

        template <typename Protocol>
        struct HostOffer final : SelectionOffer
        {
            explicit HostOffer( typename Protocol::OfferProxy *pOffer ) : proxy( pOffer ) {}
            ~HostOffer() override { Protocol::DestroyOffer( proxy ); }
            void Receive( const char *pMime, int nFd ) override { Protocol::ReceiveOffer( proxy, pMime, nFd ); }
            typename Protocol::OfferProxy *proxy;
        };

        // One host protocol's selection objects. Publish() hands the host a
        // source as eSelection.
        struct ExtDataControlProtocol
        {
            using Source = ext_data_control_source_v1;
            using OfferProxy = ext_data_control_offer_v1;
            static bool Available( CWaylandSelection *pBackend ) { return pBackend->m_pExtDataControlDevice != nullptr; }
            static Source *CreateSource( CWaylandSelection *pBackend ) { return ext_data_control_manager_v1_create_data_source( pBackend->m_pExtDataControlManager ); }
            static void AddListener( Source *pSource, CWaylandSelection *pBackend ) { ext_data_control_source_v1_add_listener( pSource, &pBackend->s_ExtDataControlSourceListener, pBackend ); }
            static void Offer( Source *pSource, const char *pMime ) { ext_data_control_source_v1_offer( pSource, pMime ); }
            static void Publish( CWaylandSelection *pBackend, Source *pSource, GamescopeSelection eSelection )
            {
                if ( eSelection == GAMESCOPE_SELECTION_PRIMARY )
                    ext_data_control_device_v1_set_primary_selection( pBackend->m_pExtDataControlDevice, pSource );
                else
                    ext_data_control_device_v1_set_selection( pBackend->m_pExtDataControlDevice, pSource );
            }
            static void DestroySource( Source *pSource ) { ext_data_control_source_v1_destroy( pSource ); }
            static SelectionOffer *OfferData( OfferProxy *pOffer ) { return (SelectionOffer *)ext_data_control_offer_v1_get_user_data( pOffer ); }
            static void ReceiveOffer( OfferProxy *pOffer, const char *pMime, int nFd ) { ext_data_control_offer_v1_receive( pOffer, pMime, nFd ); }
            static void DestroyOffer( OfferProxy *pOffer ) { ext_data_control_offer_v1_destroy( pOffer ); }
        };

        struct WlrDataControlProtocol
        {
            using Source = zwlr_data_control_source_v1;
            using OfferProxy = zwlr_data_control_offer_v1;
            static bool Available( CWaylandSelection *pBackend ) { return pBackend->m_pWlrDataControlDevice != nullptr; }
            static Source *CreateSource( CWaylandSelection *pBackend ) { return zwlr_data_control_manager_v1_create_data_source( pBackend->m_pWlrDataControlManager ); }
            static void AddListener( Source *pSource, CWaylandSelection *pBackend ) { zwlr_data_control_source_v1_add_listener( pSource, &pBackend->s_WlrDataControlSourceListener, pBackend ); }
            static void Offer( Source *pSource, const char *pMime ) { zwlr_data_control_source_v1_offer( pSource, pMime ); }
            static void Publish( CWaylandSelection *pBackend, Source *pSource, GamescopeSelection eSelection )
            {
                if ( eSelection == GAMESCOPE_SELECTION_PRIMARY )
                    zwlr_data_control_device_v1_set_primary_selection( pBackend->m_pWlrDataControlDevice, pSource );
                else
                    zwlr_data_control_device_v1_set_selection( pBackend->m_pWlrDataControlDevice, pSource );
            }
            static void DestroySource( Source *pSource ) { zwlr_data_control_source_v1_destroy( pSource ); }
            static SelectionOffer *OfferData( OfferProxy *pOffer ) { return (SelectionOffer *)zwlr_data_control_offer_v1_get_user_data( pOffer ); }
            static void ReceiveOffer( OfferProxy *pOffer, const char *pMime, int nFd ) { zwlr_data_control_offer_v1_receive( pOffer, pMime, nFd ); }
            static void DestroyOffer( OfferProxy *pOffer ) { zwlr_data_control_offer_v1_destroy( pOffer ); }
        };

        // Per-selection state, indexed by GamescopeSelection. The source handle
        // is stored as void *; m_eSelectionTransport says which protocol it is.
        struct SelectionState
        {
            wayland_selection::PendingSelection<SelectionOffer> pending;
            std::shared_ptr<std::string> pContents;
            // The source the host holds, if ours. The request cannot be
            // refused and cancelled reports every loss, so this is the whole
            // of our ownership state.
            void *pOwnedSource = nullptr;
            bool awaitingSourceClear = false;
        };
        SelectionState m_Selections[ GAMESCOPE_SELECTION_COUNT ];

        std::shared_ptr<wayland_selection::SelectionPipes> m_pPipes = std::make_shared<wayland_selection::SelectionPipes>();
    };
}
