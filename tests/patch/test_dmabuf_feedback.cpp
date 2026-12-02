#include <catch2/catch_test_macros.hpp>

#include <array>

#include "dmabuf_feedback_helpers.hpp"

using gamescope::CDmabufFeedbackBuilder;
using gamescope::DmabufFeedbackTranche;
using gamescope::DmabufFormatModifier;
using gamescope::FindScanoutTranche;
using gamescope::k_uDmabufTrancheFlagScanout;
using gamescope::ScanoutTrancheToOffer;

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
    DmabufFeedbackTranche scanout;
    scanout.targetDevice = 0xE200;
    scanout.uFlags = k_uDmabufTrancheFlagScanout;
    scanout.formats.push_back( DmabufFormatModifier{ 0x34325258, 0x0200000028a37f04 } );

    const std::optional<DmabufFeedbackTranche> oOffer = ScanoutTrancheToOffer( std::nullopt, scanout, true );
    REQUIRE( oOffer );
    CHECK( *oOffer == scanout );
}

TEST_CASE( "A new surface gets only the host's current tranche", "[dmabuf_feedback]" )
{
    DmabufFeedbackTranche scanout;
    scanout.uFlags = k_uDmabufTrancheFlagScanout;

    CHECK_FALSE( ScanoutTrancheToOffer( std::nullopt, scanout, false ) );
}

TEST_CASE( "A changed host tranche replaces the offered one", "[dmabuf_feedback]" )
{
    DmabufFeedbackTranche offered;
    offered.targetDevice = 1;
    DmabufFeedbackTranche host;
    host.targetDevice = 2;

    const std::optional<DmabufFeedbackTranche> oOffer = ScanoutTrancheToOffer( host, offered, true );
    REQUIRE( oOffer );
    CHECK( oOffer->targetDevice == 2 );
}
