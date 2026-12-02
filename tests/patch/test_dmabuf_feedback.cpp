#include <catch2/catch_test_macros.hpp>

#include <array>
#include <initializer_list>
#include <map>

#include "dmabuf_feedback_helpers.hpp"

using gamescope::CDmabufFeedbackBuilder;
using gamescope::DmabufFeedbackTranche;
using gamescope::DmabufFormatModifier;
using gamescope::FindScanoutTranche;
using gamescope::k_uDmabufTrancheFlagScanout;

namespace
{
    struct TableEntry
    {
        uint32_t uFormat;
        uint32_t uPadding;
        uint64_t ulModifier;
    };

    constexpr std::array<TableEntry, 3> k_Table =
    {{
        { 0x34325241, 0, 0x0200000028a6bf04 },
        { 0x34325241, 0, 0x0200000028a67f04 },
        { 0x30334241, 0, 0x0000000000000000 },
    }};

    CDmabufFeedbackBuilder BuilderWithTable()
    {
        CDmabufFeedbackBuilder builder;
        builder.SetFormatTable( k_Table.data(), sizeof( k_Table ) );
        return builder;
    }

    using Forwarder = gamescope::CScanoutTrancheForwarder<int>;

    DmabufFeedbackTranche Scanout( dev_t device )
    {
        DmabufFeedbackTranche tranche;
        tranche.targetDevice = device;
        tranche.uFlags = k_uDmabufTrancheFlagScanout;
        tranche.formats.push_back( DmabufFormatModifier{ 0x34325258, 0x0200000028a37f04 } );
        return tranche;
    }

    // Surface 0 stands for a plane that shows no client surface.
    struct Clients
    {
        Forwarder forwarder;
        std::map<int, std::optional<DmabufFeedbackTranche>> offered;
        std::map<int, int> changes;

        void Frame( std::initializer_list<Forwarder::Plane> planes )
        {
            for ( const Forwarder::Offer &offer : forwarder.Forward( std::span( planes.begin(), planes.size() ) ) )
            {
                offered[ offer.surface ] = offer.oTranche;
                changes[ offer.surface ]++;
            }
        }
    };
}

TEST_CASE( "Tranche indices resolve through the format table", "[dmabuf_feedback]" )
{
    CDmabufFeedbackBuilder builder = BuilderWithTable();
    const std::array<uint16_t, 2> indices = { 2, 1 };
    builder.SetTrancheTargetDevice( 0xE200 );
    builder.SetTrancheFlags( k_uDmabufTrancheFlagScanout );
    builder.AddTrancheFormats( indices );
    builder.EndTranche();

    const std::vector<DmabufFeedbackTranche> tranches = builder.Done();
    REQUIRE( tranches.size() == 1 );
    CHECK( tranches[0].targetDevice == 0xE200 );
    CHECK( tranches[0].uFlags == k_uDmabufTrancheFlagScanout );
    REQUIRE( tranches[0].formats.size() == 2 );
    CHECK( tranches[0].formats[0] == DmabufFormatModifier{ 0x30334241, 0 } );
    CHECK( tranches[0].formats[1] == DmabufFormatModifier{ 0x34325241, 0x0200000028a67f04 } );
}

TEST_CASE( "An index past the format table is skipped", "[dmabuf_feedback]" )
{
    CDmabufFeedbackBuilder builder = BuilderWithTable();
    const std::array<uint16_t, 2> indices = { 3, 0 };
    builder.AddTrancheFormats( indices );
    builder.EndTranche();

    const std::vector<DmabufFeedbackTranche> tranches = builder.Done();
    REQUIRE( tranches.size() == 1 );
    REQUIRE( tranches[0].formats.size() == 1 );
    CHECK( tranches[0].formats[0] == DmabufFormatModifier{ 0x34325241, 0x0200000028a6bf04 } );
}

TEST_CASE( "A trailing partial table entry is ignored", "[dmabuf_feedback]" )
{
    CDmabufFeedbackBuilder builder;
    builder.SetFormatTable( k_Table.data(), sizeof( TableEntry ) + 8 );
    const std::array<uint16_t, 2> indices = { 0, 1 };
    builder.AddTrancheFormats( indices );
    builder.EndTranche();

    const std::vector<DmabufFeedbackTranche> tranches = builder.Done();
    REQUIRE( tranches.size() == 1 );
    CHECK( tranches[0].formats.size() == 1 );
}

TEST_CASE( "A batch starts empty and keeps the format table", "[dmabuf_feedback]" )
{
    CDmabufFeedbackBuilder builder = BuilderWithTable();
    const std::array<uint16_t, 1> first = { 0 };
    builder.SetTrancheFlags( k_uDmabufTrancheFlagScanout );
    builder.AddTrancheFormats( first );
    builder.EndTranche();
    REQUIRE( builder.Done().size() == 1 );

    const std::array<uint16_t, 1> second = { 1 };
    builder.AddTrancheFormats( second );
    builder.EndTranche();

    const std::vector<DmabufFeedbackTranche> tranches = builder.Done();
    REQUIRE( tranches.size() == 1 );
    CHECK( tranches[0].uFlags == 0 );
    REQUIRE( tranches[0].formats.size() == 1 );
    CHECK( tranches[0].formats[0] == DmabufFormatModifier{ 0x34325241, 0x0200000028a67f04 } );
}

TEST_CASE( "The first scanout tranche is found", "[dmabuf_feedback]" )
{
    std::vector<DmabufFeedbackTranche> tranches( 3 );
    tranches[0].targetDevice = 1;
    tranches[1].targetDevice = 2;
    tranches[1].uFlags = k_uDmabufTrancheFlagScanout;
    tranches[2].targetDevice = 3;
    tranches[2].uFlags = k_uDmabufTrancheFlagScanout;

    const std::optional<DmabufFeedbackTranche> oScanout = FindScanoutTranche( tranches );
    REQUIRE( oScanout );
    CHECK( oScanout->targetDevice == 2 );
}

TEST_CASE( "Feedback without a scanout tranche has none", "[dmabuf_feedback]" )
{
    std::vector<DmabufFeedbackTranche> tranches( 1 );
    CHECK_FALSE( FindScanoutTranche( tranches ) );
}

TEST_CASE( "Composition feedback keeps the tranche a surface was offered", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche scanout = Scanout( 0xE200 );
    Clients clients;
    clients.Frame( { { 1, &scanout } } );
    clients.Frame( { { 1, nullptr } } );

    CHECK( clients.offered[1] == scanout );
    CHECK( clients.changes[1] == 1 );
}

TEST_CASE( "A new surface gets only the host's current tranche", "[dmabuf_feedback]" )
{
    Clients clients;
    clients.Frame( { { 1, nullptr } } );

    CHECK( clients.changes.empty() );
}

TEST_CASE( "A changed host tranche replaces the offered one", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche first = Scanout( 1 );
    const DmabufFeedbackTranche second = Scanout( 2 );
    Clients clients;
    clients.Frame( { { 1, &first } } );
    clients.Frame( { { 1, &second } } );

    CHECK( clients.offered[1] == second );
    CHECK( clients.changes[1] == 2 );
}

TEST_CASE( "A frame that shows no client surface changes no offer", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche scanout = Scanout( 1 );
    Clients clients;
    clients.Frame( { { 1, &scanout } } );
    clients.Frame( { {}, {} } );
    clients.Frame( { { 1, &scanout } } );

    CHECK( clients.offered[1] == scanout );
    CHECK( clients.changes[1] == 1 );
}

TEST_CASE( "A surface that another surface replaces returns to the default feedback", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche scanout = Scanout( 1 );
    Clients clients;
    clients.Frame( { { 1, &scanout } } );
    clients.Frame( { { 2, &scanout } } );

    CHECK_FALSE( clients.offered[1] );
    CHECK( clients.offered[2] == scanout );
}

TEST_CASE( "A surface keeps its tranche on a plane that another surface used", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche scanout = Scanout( 1 );
    Clients clients;
    clients.Frame( { {}, { 2, &scanout } } );
    clients.Frame( { { 1, &scanout }, {} } );
    // The backing plane moves surface 1 to a plane whose host feedback has no
    // scanout tranche yet, and then surface 1 returns.
    clients.Frame( { {}, { 1, nullptr } } );
    clients.Frame( { { 1, &scanout }, {} } );

    CHECK( clients.offered[1] == scanout );
    CHECK( clients.changes[1] == 1 );
}

TEST_CASE( "A root and its covering child keep their tranches when both change planes", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche scanout = Scanout( 1 );
    Clients clients;
    clients.Frame( { { 1, nullptr }, { 2, &scanout } } );
    clients.Frame( { {}, { 1, &scanout }, { 2, nullptr } } );
    clients.Frame( { { 1, nullptr }, { 2, &scanout } } );

    CHECK( clients.offered[2] == scanout );
    CHECK( clients.changes[2] == 1 );
    CHECK( clients.changes[1] <= 1 );
}

TEST_CASE( "A surface shown on two planes follows the first", "[dmabuf_feedback]" )
{
    const DmabufFeedbackTranche first = Scanout( 1 );
    const DmabufFeedbackTranche second = Scanout( 2 );
    Clients clients;
    clients.Frame( { { 1, &first }, { 1, &second } } );
    clients.Frame( { { 1, &first }, { 1, &second } } );

    CHECK( clients.offered[1] == first );
    CHECK( clients.changes[1] == 1 );
}
