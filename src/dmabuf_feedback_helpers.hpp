#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <sys/types.h>

namespace gamescope
{
    // ZWP_LINUX_DMABUF_FEEDBACK_V1_TRANCHE_FLAGS_SCANOUT
    inline constexpr uint32_t k_uDmabufTrancheFlagScanout = 1;

    struct DmabufFormatModifier
    {
        uint32_t uFormat = 0;
        uint64_t ulModifier = 0;

        bool operator==( const DmabufFormatModifier & ) const = default;
    };

    struct DmabufFeedbackTranche
    {
        dev_t targetDevice = 0;
        uint32_t uFlags = 0;
        std::vector<DmabufFormatModifier> formats;

        bool operator==( const DmabufFeedbackTranche & ) const = default;
    };

    // Collects the events of one zwp_linux_dmabuf_feedback_v1 object. The
    // format table outlives a batch: the compositor resends it only when it
    // changes, while every batch repeats all of its tranches.
    class CDmabufFeedbackBuilder
    {
    public:
        // The table holds 16-byte entries: format, 4 bytes of padding, modifier.
        void SetFormatTable( const void *pTable, size_t uSize )
        {
            struct Entry
            {
                uint32_t uFormat;
                uint32_t uPadding;
                uint64_t ulModifier;
            };
            static_assert( sizeof( Entry ) == 16 );

            m_Table.clear();
            m_Table.reserve( uSize / sizeof( Entry ) );
            const auto *pBytes = static_cast<const unsigned char *>( pTable );
            for ( size_t uOffset = 0; uOffset + sizeof( Entry ) <= uSize; uOffset += sizeof( Entry ) )
            {
                Entry entry;
                memcpy( &entry, pBytes + uOffset, sizeof( entry ) );
                m_Table.push_back( DmabufFormatModifier{ entry.uFormat, entry.ulModifier } );
            }
        }

        void SetTrancheTargetDevice( dev_t device ) { m_Pending.targetDevice = device; }
        void SetTrancheFlags( uint32_t uFlags ) { m_Pending.uFlags = uFlags; }

        // An index past the table names no format and is skipped.
        void AddTrancheFormats( std::span<const uint16_t> indices )
        {
            for ( uint16_t uIndex : indices )
            {
                if ( uIndex < m_Table.size() )
                    m_Pending.formats.push_back( m_Table[ uIndex ] );
            }
        }

        void EndTranche()
        {
            m_Tranches.push_back( std::move( m_Pending ) );
            m_Pending = DmabufFeedbackTranche{};
        }

        // Returns the batch's tranches in the compositor's preference order.
        std::vector<DmabufFeedbackTranche> Done()
        {
            m_Pending = DmabufFeedbackTranche{};
            return std::exchange( m_Tranches, {} );
        }

    private:
        std::vector<DmabufFormatModifier> m_Table;
        DmabufFeedbackTranche m_Pending;
        std::vector<DmabufFeedbackTranche> m_Tranches;
    };

    inline std::optional<DmabufFeedbackTranche> FindScanoutTranche( std::span<const DmabufFeedbackTranche> tranches )
    {
        for ( const DmabufFeedbackTranche &tranche : tranches )
        {
            if ( tranche.uFlags & k_uDmabufTrancheFlagScanout )
                return tranche;
        }

        return std::nullopt;
    }

    // Records which client surfaces hold a scanout tranche that one nested
    // output offered them. The host sends feedback per plane, and a surface
    // changes plane whenever the backing plane comes or goes, so the record is
    // kept per surface.
    template <typename Surface>
    class CScanoutTrancheForwarder
    {
    public:
        struct Plane
        {
            // The client surface whose buffer the plane shows, if any.
            Surface surface{};
            const DmabufFeedbackTranche *pHostTranche = nullptr;
        };

        struct Offer
        {
            Surface surface;
            // Empty returns the surface to the default feedback.
            std::optional<DmabufFeedbackTranche> oTranche;
        };

        // Takes the planes of one directly presented frame in order and
        // returns the feedback to send.
        //
        // Host feedback without a scanout tranche keeps the tranche the surface
        // holds. wlroots sends it after a few dozen composited frames, for
        // instance while a cursor surface sits above the buffer, and following
        // it makes the client reallocate each time the cursor shows or hides.
        // A frame that shows no client surface changes nothing, so a client
        // that is composited for a few frames does not reallocate twice.
        // Otherwise a surface that the frame does not show returns to the
        // default feedback.
        std::vector<Offer> Forward( std::span<const Plane> planes )
        {
            std::vector<Offer> offers;
            const auto ShownBefore = [&]( const Surface &surface, size_t uPlane )
            {
                return std::any_of( planes.begin(), planes.begin() + uPlane,
                    [&]( const Plane &plane ) { return plane.surface == surface; } );
            };

            if ( !std::any_of( planes.begin(), planes.end(), []( const Plane &plane ) { return bool( plane.surface ); } ) )
                return offers;

            for ( size_t i = 0; i < planes.size(); i++ )
            {
                const Plane &plane = planes[i];
                // A surface shown on several planes follows the first.
                if ( !plane.surface || !plane.pHostTranche || ShownBefore( plane.surface, i ) )
                    continue;

                auto it = std::find_if( m_Held.begin(), m_Held.end(),
                    [&]( const Held &held ) { return held.surface == plane.surface; } );
                if ( it == m_Held.end() )
                    m_Held.push_back( Held{ plane.surface, *plane.pHostTranche } );
                else if ( it->tranche != *plane.pHostTranche )
                    it->tranche = *plane.pHostTranche;
                else
                    continue;

                offers.push_back( Offer{ plane.surface, *plane.pHostTranche } );
            }

            std::erase_if( m_Held, [&]( const Held &held )
            {
                if ( ShownBefore( held.surface, planes.size() ) )
                    return false;

                offers.push_back( Offer{ held.surface, std::nullopt } );
                return true;
            } );

            return offers;
        }

    private:
        struct Held
        {
            Surface surface;
            DmabufFeedbackTranche tranche;
        };

        std::vector<Held> m_Held;
    };
}
