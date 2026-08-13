#include "WaylandSelection.hpp"
#include "wlserver.hpp"
#include "steamcompmgr.hpp"
#include <cassert>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

static LogScope selection_log( "wayland_selection" );
#define SELECTION_CALLBACK(type, name) []<typename... Args> ( void *pData, Args... args ) { type *pThing = (type *)pData; pThing->name( std::forward<Args>(args)... ); }

namespace gamescope
{
    void CWaylandSelection::BindGlobal( wl_registry *pRegistry, uint32_t uName, const char *pInterface, uint32_t uVersion )
    {
        if ( !strcmp( pInterface, ext_data_control_manager_v1_interface.name ) )
        {
            m_pExtDataControlManager = (ext_data_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &ext_data_control_manager_v1_interface, 1u );
        }
        else if ( !strcmp( pInterface, zwlr_data_control_manager_v1_interface.name ) && uVersion >= 2u )
        {
            // Version 2 is the one that carries the primary selection.
            m_pWlrDataControlManager = (zwlr_data_control_manager_v1 *)wl_registry_bind( pRegistry, uName, &zwlr_data_control_manager_v1_interface, 2u );
        }
    }

    void CWaylandSelection::Init( wl_display *pDisplay, wl_seat *pSeat )
    {
        m_pDisplay = pDisplay;

        if ( m_pExtDataControlManager )
        {
            m_pExtDataControlDevice = ext_data_control_manager_v1_get_data_device( m_pExtDataControlManager, pSeat );
            if ( m_pExtDataControlDevice )
            {
                ext_data_control_device_v1_add_listener( m_pExtDataControlDevice, &s_ExtDataControlDeviceListener, this );
                m_eSelectionTransport = SelectionTransport::ExtDataControl;
            }
        }

        if ( m_eSelectionTransport == SelectionTransport::Unavailable && m_pWlrDataControlManager )
        {
            m_pWlrDataControlDevice = zwlr_data_control_manager_v1_get_data_device( m_pWlrDataControlManager, pSeat );
            if ( m_pWlrDataControlDevice )
            {
                zwlr_data_control_device_v1_add_listener( m_pWlrDataControlDevice, &s_WlrDataControlDeviceListener, this );
                m_eSelectionTransport = SelectionTransport::WlrDataControl;
            }
        }

        switch ( m_eSelectionTransport )
        {
            case SelectionTransport::ExtDataControl:
                selection_log.infof( "Syncing selections over ext-data-control-v1." );
                break;

            case SelectionTransport::WlrDataControl:
                selection_log.infof( "Syncing selections over wlr-data-control-v1." );
                break;

            case SelectionTransport::Unavailable:
                selection_log.infof( "Host has no data control; nested copies go out over the seat devices and host copies are not synced in." );
                break;
        }

        // The seat fallback also serves text to potentially slow host readers.
        wlserver_emit( [pipes = m_pPipes] { pipes->Attach( wlserver.event_loop ); } );
    }

    void CWaylandSelection::Shutdown()
    {
        // Backend setup can fail before wlsession_init creates the command thread.
        if ( !m_pDisplay )
            return;

        for ( SelectionState &selection : m_Selections )
            selection.pending.Clear();

        wlserver_emit_and_wait( [pipes = m_pPipes, sync = HasDataControl()]
        {
            pipes->Reset();
            if ( sync )
                wlserver_set_host_clipboard( {}, {} );
        } );
    }

    const ext_data_control_device_v1_listener CWaylandSelection::s_ExtDataControlDeviceListener =
    {
        .data_offer        = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlDevice_DataOffer ),
        .selection         = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlDevice_Selection ),
        .finished          = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlDevice_Finished ),
        .primary_selection = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlDevice_PrimarySelection ),
    };
    const ext_data_control_offer_v1_listener CWaylandSelection::s_ExtDataControlOfferListener =
    {
        .offer = Wayland_ExtDataControlOffer_Offer,
    };
    const ext_data_control_source_v1_listener CWaylandSelection::s_ExtDataControlSourceListener =
    {
        .send      = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlSource_Send ),
        .cancelled = SELECTION_CALLBACK( CWaylandSelection, Wayland_ExtDataControlSource_Cancelled ),
    };
    const zwlr_data_control_device_v1_listener CWaylandSelection::s_WlrDataControlDeviceListener =
    {
        .data_offer        = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlDevice_DataOffer ),
        .selection         = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlDevice_Selection ),
        .finished          = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlDevice_Finished ),
        .primary_selection = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlDevice_PrimarySelection ),
    };
    const zwlr_data_control_offer_v1_listener CWaylandSelection::s_WlrDataControlOfferListener =
    {
        .offer = Wayland_WlrDataControlOffer_Offer,
    };
    const zwlr_data_control_source_v1_listener CWaylandSelection::s_WlrDataControlSourceListener =
    {
        .send      = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlSource_Send ),
        .cancelled = SELECTION_CALLBACK( CWaylandSelection, Wayland_WlrDataControlSource_Cancelled ),
    };

    bool CWaylandSelection::SetSelection( std::shared_ptr<std::string> szContents, GamescopeSelection eSelection )
    {
        if ( !HasDataControl() )
            return false;

        // The nested acquisition has already invalidated the read. Closing
        // its pipe can run in order before the next host read.
        wlserver_emit( [pipes = m_pPipes, eSelection] { pipes->CancelRead( eSelection ); } );
        m_Selections[eSelection].pending.NestedCopy( szContents );
        if ( m_HasKeyboardFocus() )
            ApplyPendingSelection( eSelection );

        return true;
    }

    // Host-to-session

    template <typename Protocol>
    void CWaylandSelection::OnHostSelection( GamescopeSelection eSelection, typename Protocol::OfferProxy *pOffer )
    {
        SelectionState &selection = m_Selections[eSelection];
        std::unique_ptr<SelectionOffer> offer( pOffer ? Protocol::OfferData( pOffer ) : nullptr );

        // The host cancels our source before offering another client's copy.
        // Ignore echoes and the null offer caused by our own withdrawal.
        const bool wasWithdrawn = std::exchange( selection.awaitingSourceClear, false );
        if ( !selection.pending.HostChanged( std::move( offer ), selection.pOwnedSource || ( wasWithdrawn && !pOffer ) ) )
            return;

        if ( m_HasKeyboardFocus() )
            ApplyPendingSelection( eSelection );
        else
        {
            // Discard a completed host read before steamcompmgr can take
            // it. A new generation here would also cancel a nested copy.
            bool hadPendingImport = false;
            wlserver_emit_and_wait( [&]
            {
                m_pPipes->CancelRead( eSelection );
                hadPendingImport = gamescope_discard_host_import( eSelection );
            } );
            gamescope_withdraw_host_selection( eSelection, hadPendingImport );
        }
    }

    template <typename Protocol>
    void CWaylandSelection::OnDataControlFinished()
    {
        for ( SelectionState &selection : m_Selections )
        {
            selection.pending.Clear();
            DestroySelectionSource<Protocol>( std::exchange( selection.pOwnedSource, nullptr ) );
            selection.pContents.reset();
        }

        wlserver_emit_and_wait( [&]
        {
            for ( uint32_t i = 0; i < GAMESCOPE_SELECTION_COUNT; ++i )
            {
                const auto selection = GamescopeSelection( i );
                const auto generation = gamescope_begin_selection_transfer( selection );
                m_pPipes->CancelRead( selection );
                gamescope_set_host_selection( {}, {}, selection, generation );
            }
        } );

        m_eSelectionTransport = SelectionTransport::Unavailable;
        selection_log.infof( "Host withdrew data control; nested copies go out over the seat devices from now on." );
    }

    // Only the host thread handles offer proxies. Transfer the read end
    // after marshalling the request, before giving up the offer.
    int CWaylandSelection::ReceiveOffer( SelectionOffer &offer, const char *pszMimeType )
    {
        int nFds[2];
        if ( pipe2( nFds, O_CLOEXEC ) < 0 )
        {
            selection_log.errorf( "Failed to create pipe for selection data." );
            return -1;
        }

        // Only our read end goes non-blocking: SCM_RIGHTS hands the host the
        // same open file description as our write end, so pipe2( O_NONBLOCK )
        // would make the sending client's writes fail with EAGAIN too.
        const int nFlags = fcntl( nFds[0], F_GETFL, 0 );
        if ( nFlags < 0 || fcntl( nFds[0], F_SETFL, nFlags | O_NONBLOCK ) < 0 )
        {
            selection_log.errorf( "Failed to make a selection pipe non-blocking; dropping the transfer." );
            close( nFds[0] );
            close( nFds[1] );
            return -1;
        }

        // Close our write end so the read end reaches EOF once the source finishes.
        offer.Receive( pszMimeType, nFds[1] );
        close( nFds[1] );
        wl_display_flush( m_pDisplay );

        return nFds[0];
    }

    void CWaylandSelection::WatchSelectionRead( GamescopeSelection eSelection, int nFd, const char *pszMimeType )
    {
        assert( wlserver_is_command_thread() );
        const uint64_t generation = gamescope_begin_selection_transfer( eSelection );
        if ( nFd < 0 )
        {
            m_pPipes->CancelRead( eSelection );
            gamescope_set_host_selection( {}, {}, eSelection, generation );
            return;
        }

        // FirstSupportedMimeType returns a name from our static table.
        auto current = [eSelection, generation] { return gamescope_selection_transfer_current( eSelection, generation ); };
        auto finish = [eSelection, pszMimeType, generation]( std::string *text )
        {
            if ( text )
                gamescope_set_host_selection( std::move( *text ), pszMimeType, eSelection, generation );
            else
            {
                selection_log.errorf( "Incoming selection failed or exceeded %zu bytes.", wayland_selection::SelectionPipes::MaxBytes );
                gamescope_set_host_selection( {}, {}, eSelection, generation );
            }
        };

        if ( !m_pPipes->WatchRead( eSelection, nFd, current, finish ) )
        {
            selection_log.errorf( "Failed to watch an incoming selection pipe; dropping the transfer." );
            gamescope_set_host_selection( {}, {}, eSelection, generation );
        }
    }

    // Session-to-host

    void CWaylandSelection::RevokeSelection( GamescopeSelection eSelection )
    {
        SelectionState &selection = m_Selections[eSelection];
        // A failed nested conversion can only revoke our own publication.
        selection.pending.RevokeNestedCopy();
        void *source = std::exchange( selection.pOwnedSource, nullptr );
        if ( source )
            selection.awaitingSourceClear = true;
        selection.pContents.reset();
        if ( !source )
            return;

        // Destroying this source cannot clear a newer host client's copy,
        // even if the compositor has not delivered its cancelled event yet.
        if ( m_eSelectionTransport == SelectionTransport::ExtDataControl )
            DestroySelectionSource<ExtDataControlProtocol>( source );
        else if ( m_eSelectionTransport == SelectionTransport::WlrDataControl )
            DestroySelectionSource<WlrDataControlProtocol>( source );
        wl_display_flush( m_pDisplay );
    }

    void CWaylandSelection::PublishSelection( GamescopeSelection eSelection )
    {
        switch ( m_eSelectionTransport )
        {
            case SelectionTransport::ExtDataControl:
                PublishSelectionFor<ExtDataControlProtocol>( eSelection );
                break;

            case SelectionTransport::WlrDataControl:
                PublishSelectionFor<WlrDataControlProtocol>( eSelection );
                break;

            case SelectionTransport::Unavailable:
                break;
        }
    }

    template <typename Protocol>
    void CWaylandSelection::PublishSelectionFor( GamescopeSelection eSelection )
    {
        if ( !Protocol::Available( this ) )
            return;

        typename Protocol::Source *pSource = Protocol::CreateSource( this );
        Protocol::AddListener( pSource, this );

        SelectionState &selection = m_Selections[eSelection];
        // Data control takes no serial and cannot refuse. The replaced
        // source is ours to destroy as soon as the new one is published.
        const std::string_view bytes = selection.pContents ? std::string_view( *selection.pContents ) : std::string_view{};
        for ( const char *pMime : wayland_selection::OutboundMimeTypes( bytes ) )
            Protocol::Offer( pSource, pMime );
        Protocol::Publish( this, pSource, eSelection );
        DestroySelectionSource<Protocol>( std::exchange( selection.pOwnedSource, pSource ) );

        // The host connection is only dispatched while we are painting, so a
        // copy made with nothing on screen would otherwise sit unsent.
        wl_display_flush( m_pDisplay );
    }

    void CWaylandSelection::ApplyPendingSelection( GamescopeSelection eSelection )
    {
        SelectionState &selection = m_Selections[eSelection];
        auto pending = selection.pending.Take();
        if ( auto *contents = std::get_if<std::shared_ptr<std::string>>( &pending ) )
        {
            selection.pContents = std::move( *contents );
            PublishSelection( eSelection );
        }
        else if ( auto *offer = std::get_if<std::unique_ptr<SelectionOffer>>( &pending ) )
        {
            const char *mime = *offer ? wayland_selection::FirstSupportedMimeType( wayland_selection::k_SupportedMimeTypes, (*offer)->mimeTypes ) : nullptr;
            const int fd = mime ? ReceiveOffer( **offer, mime ) : -1;
            bool hadPendingImport = false;
            wlserver_emit_and_wait( [&]
            {
                hadPendingImport = gamescope_discard_host_import( eSelection );
                WatchSelectionRead( eSelection, fd, mime );
            } );
            gamescope_withdraw_host_selection( eSelection, hadPendingImport );
        }
    }

    void CWaylandSelection::ApplyPendingSelections()
    {
        for ( uint32_t i = 0; i < GAMESCOPE_SELECTION_COUNT; ++i )
            ApplyPendingSelection( GamescopeSelection( i ) );
    }

    void CWaylandSelection::SendContents( std::shared_ptr<const std::string> pContents, const char *pMime, int nFd )
    {
        // Closing the write end is what tells the host reader the transfer is over.
        if ( !pContents || pContents->empty() || !wayland_selection::CanSendUtf8( pMime, *pContents ) )
        {
            close( nFd );
            return;
        }

        // Bound queued fds as well as active writes. The host can immediately
        // replace its source after this returns, so the watch owns its bytes.
        wlserver_emit_and_wait( [&]
        {
            if ( !m_pPipes->WatchWrite( nFd, std::move( pContents ) ) )
                selection_log.errorf( "Cannot serve outbound selection (at most %zu transfers at once).", wayland_selection::SelectionPipes::MaxWrites );
        } );
    }

    void CWaylandSelection::SendSelectionSource( void *pSource, const char *pMime, int nFd )
    {
        for ( uint32_t uSelection = 0; uSelection < GAMESCOPE_SELECTION_COUNT; uSelection++ )
        {
            if ( m_Selections[uSelection].pOwnedSource == pSource )
            {
                SendContents( m_Selections[uSelection].pContents, pMime, nFd );
                return;
            }
        }

        close( nFd );
    }

    void CWaylandSelection::DisownSelectionSource( void *pSource )
    {
        for ( SelectionState &selection : m_Selections )
        {
            if ( selection.pOwnedSource == pSource )
                selection.pOwnedSource = nullptr;
        }
    }

    template <typename Protocol>
    void CWaylandSelection::DestroySelectionSource( void *pSource )
    {
        if ( !pSource )
            return;

        Protocol::DestroySource( (typename Protocol::Source *)pSource );
    }

    // Data control

    void CWaylandSelection::Wayland_ExtDataControlDevice_DataOffer( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer )
    {
        SelectionOffer *pSelectionOffer = new HostOffer<ExtDataControlProtocol>( pOffer );
        ext_data_control_offer_v1_add_listener( pOffer, &s_ExtDataControlOfferListener, pSelectionOffer );
    }

    void CWaylandSelection::Wayland_ExtDataControlOffer_Offer( void *pData, ext_data_control_offer_v1 *pOffer, const char *pMime )
    {
        ( (SelectionOffer *)pData )->mimeTypes.emplace_back( pMime );
    }

    void CWaylandSelection::Wayland_ExtDataControlDevice_Selection( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer )
    {
        OnHostSelection<ExtDataControlProtocol>( GAMESCOPE_SELECTION_CLIPBOARD, pOffer );
    }

    void CWaylandSelection::Wayland_ExtDataControlDevice_PrimarySelection( ext_data_control_device_v1 *pDevice, ext_data_control_offer_v1 *pOffer )
    {
        OnHostSelection<ExtDataControlProtocol>( GAMESCOPE_SELECTION_PRIMARY, pOffer );
    }

    void CWaylandSelection::Wayland_ExtDataControlDevice_Finished( ext_data_control_device_v1 *pDevice )
    {
        OnDataControlFinished<ExtDataControlProtocol>();

        ext_data_control_device_v1_destroy( pDevice );
        m_pExtDataControlDevice = nullptr;
    }

    void CWaylandSelection::Wayland_ExtDataControlSource_Send( ext_data_control_source_v1 *pSource, const char *pMime, int nFd )
    {
        SendSelectionSource( pSource, pMime, nFd );
    }

    void CWaylandSelection::Wayland_ExtDataControlSource_Cancelled( ext_data_control_source_v1 *pSource )
    {
        DisownSelectionSource( pSource );
        ext_data_control_source_v1_destroy( pSource );
    }

    void CWaylandSelection::Wayland_WlrDataControlDevice_DataOffer( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer )
    {
        SelectionOffer *pSelectionOffer = new HostOffer<WlrDataControlProtocol>( pOffer );
        zwlr_data_control_offer_v1_add_listener( pOffer, &s_WlrDataControlOfferListener, pSelectionOffer );
    }

    void CWaylandSelection::Wayland_WlrDataControlOffer_Offer( void *pData, zwlr_data_control_offer_v1 *pOffer, const char *pMime )
    {
        ( (SelectionOffer *)pData )->mimeTypes.emplace_back( pMime );
    }

    void CWaylandSelection::Wayland_WlrDataControlDevice_Selection( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer )
    {
        OnHostSelection<WlrDataControlProtocol>( GAMESCOPE_SELECTION_CLIPBOARD, pOffer );
    }

    void CWaylandSelection::Wayland_WlrDataControlDevice_PrimarySelection( zwlr_data_control_device_v1 *pDevice, zwlr_data_control_offer_v1 *pOffer )
    {
        OnHostSelection<WlrDataControlProtocol>( GAMESCOPE_SELECTION_PRIMARY, pOffer );
    }

    void CWaylandSelection::Wayland_WlrDataControlDevice_Finished( zwlr_data_control_device_v1 *pDevice )
    {
        OnDataControlFinished<WlrDataControlProtocol>();

        zwlr_data_control_device_v1_destroy( pDevice );
        m_pWlrDataControlDevice = nullptr;
    }

    void CWaylandSelection::Wayland_WlrDataControlSource_Send( zwlr_data_control_source_v1 *pSource, const char *pMime, int nFd )
    {
        SendSelectionSource( pSource, pMime, nFd );
    }

    void CWaylandSelection::Wayland_WlrDataControlSource_Cancelled( zwlr_data_control_source_v1 *pSource )
    {
        DisownSelectionSource( pSource );
        zwlr_data_control_source_v1_destroy( pSource );
    }

}
