#pragma once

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

    // Host feedback without a scanout tranche keeps the tranche the surface
    // was already offered. wlroots sends it after a few dozen composited
    // frames, for instance while a cursor surface sits above the buffer, and
    // following it makes the client reallocate each time the cursor shows or
    // hides. The kept tranche holds only modifiers gamescope can also sample.
    inline std::optional<DmabufFeedbackTranche> ScanoutTrancheToOffer(
        const std::optional<DmabufFeedbackTranche> &oHost,
        const std::optional<DmabufFeedbackTranche> &oOffered,
        bool bSameSurface )
    {
        if ( !oHost && bSameSurface )
            return oOffered;

        return oHost;
    }
}
