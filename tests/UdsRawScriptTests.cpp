#include "TestFramework.hpp"

#include "UdsRawScript.hpp"

/* The mini-script syntax the UDS raw dialog sends. It existed only as the
   shape of a GUI loop; these are its first tests. */

using uds_raw::Step;

TEST_CASE(UdsRawScriptSplitsOnNewlinesAndSemicolons)
{
    const auto script = uds_raw::Parse("22 F1 90\n2E F1 90 01;22 F1 91", 4096);
    EXPECT_TRUE(script.steps.size() == 3);
    EXPECT_TRUE(script.steps[0].payload == (std::vector<std::uint8_t>{ 0x22, 0xF1, 0x90 }));
    EXPECT_TRUE(script.steps[1].payload == (std::vector<std::uint8_t>{ 0x2E, 0xF1, 0x90, 0x01 }));
    EXPECT_TRUE(script.skipped.empty());
}

TEST_CASE(UdsRawScriptReadsDelayDirectives)
{
    const auto script = uds_raw::Parse("22 F1 90;DELAY:250;22 F1 91", 4096);
    EXPECT_TRUE(script.steps.size() == 3);
    EXPECT_TRUE(script.steps[1].kind == Step::Kind::Delay);
    EXPECT_TRUE(script.steps[1].delay_ms == 250);

    /* The old sscanf skipped exactly one character after DELAY, whatever it
       was - both spellings below were accepted, so both stay accepted. */
    EXPECT_TRUE(uds_raw::Parse("DELAY=90", 4096).steps[0].delay_ms == 90);
    EXPECT_TRUE(uds_raw::Parse("DELAY 15", 4096).steps[0].delay_ms == 15);
}

TEST_CASE(UdsRawScriptCollectsWhatItCannotParse)
{
    /* Dots are hex separators (the raw dialog accepted "AA.BB"), so a line of
       only dots strips to nothing - the "input length is zero" case. Dashes
       are not separators; they make the line non-hex. */
    const auto script = uds_raw::Parse("22 F1 90;NOT HEX AT ALL;. .", 4096);
    EXPECT_TRUE(script.steps.size() == 1);
    EXPECT_TRUE(script.skipped.size() == 2);
    EXPECT_TRUE(script.skipped[0].reason == "not hex");
    EXPECT_TRUE(script.skipped[1].reason == "empty");
}

TEST_CASE(UdsRawScriptCompressesAdjacentSeparators)
{
    /* boost::split with token_compress_on never produced empty lines for
       ";;\n;" runs, so neither does this. */
    const auto script = uds_raw::Parse("22;;\n;2E", 4096);
    EXPECT_TRUE(script.steps.size() == 2);
    EXPECT_TRUE(script.skipped.empty());
}

TEST_CASE(UdsRawScriptTruncatesToTheFrameLengthLimit)
{
    /* ParseHexBytes cuts over-long input rather than rejecting it - the TX
       grid cell has always relied on that - so the dialog's loop did too. */
    const auto script = uds_raw::Parse("22 F1 90 01", 2);
    EXPECT_TRUE(script.steps.size() == 1);
    EXPECT_TRUE(script.steps[0].payload == (std::vector<std::uint8_t>{ 0x22, 0xF1 }));
    EXPECT_TRUE(script.skipped.empty());
}

TEST_CASE(UdsRawScriptDelayWithoutANumberIsTreatedAsAFrameLine)
{
    /* "DELAY:" with nothing after it never matched the sscanf either; it fell
       through to hex parsing and was skipped there. */
    const auto script = uds_raw::Parse("DELAY:", 4096);
    EXPECT_TRUE(script.steps.empty());
    EXPECT_TRUE(script.skipped.size() == 1);
}

TEST_CASE(UdsRawScriptRunsInOrderAndWaitsForOneResponseWindow)
{
    using namespace std::chrono_literals;
    const auto script = uds_raw::Parse("22;DELAY:15;2E", 4096);
    std::vector<int> events;
    EXPECT_TRUE(uds_raw::Run(script, 3ms, 40ms, {},
        [&](const auto& payload)
        {
            events.push_back(-payload.front());
            return true;
        },
        [&](auto delay) { events.push_back(static_cast<int>(delay.count())); }));
    EXPECT_EQ(events, (std::vector<int>{ -0x22, 3, 15, -0x2e, 3, 40 }));
}

TEST_CASE(UdsRawScriptStopsBeforeTheNextSendOnCancellation)
{
    using namespace std::chrono_literals;
    const auto script = uds_raw::Parse("22;DELAY:15;2E", 4096);
    std::stop_source stop;
    int sends = 0;
    int waits = 0;
    EXPECT_TRUE(!uds_raw::Run(script, 3ms, 40ms, stop.get_token(),
        [&](const auto&) { ++sends; return true; },
        [&](auto) { ++waits; stop.request_stop(); }));
    EXPECT_EQ(sends, 1);
    EXPECT_EQ(waits, 1);
}
