#include "pch_core.hpp"

#include "CanFrameLog.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <vector>

/* The two log line layouts had no test of their own: rendering lived inside
   CanEntryHandler, needed the model lock, the transmit list and the receive
   comment map, and was only ever reached through a recorded session. The CSV
   one is a file format - anything reading an exported recording depends on
   these exact fields in this exact order. */

namespace
{
constexpr auto kStart = std::chrono::steady_clock::time_point{};

// !\brief One recorded frame, `ms` milliseconds into the recording.
std::unique_ptr<CanLogEntry> Entry(std::uint8_t direction, std::uint32_t frame_id,
    std::vector<std::uint8_t> payload, int ms)
{
    return std::make_unique<CanLogEntry>(direction, frame_id, payload.data(),
        static_cast<std::uint8_t>(payload.size()), kStart + std::chrono::milliseconds(ms));
}

CanFrameLog MakeLog()
{
    CanFrameLog log;
    log.SetStart(kStart);
    return log;
}
}

TEST(CanFrameLogTest, ACsvLineIsTheSixColumnsTheHeaderPromises)
{
    const auto log = MakeLog();
    const auto entry = Entry(CAN_LOG_DIR_TX, 0x1A2, { 0xDE, 0xAD }, 1250);

    EXPECT_EQ(log.FormatLine(*entry, "", CanFrameLog::LineStyle::Csv), "1.250,TX,1A2,2,DE AD");
    EXPECT_EQ(CanFrameLog::kCsvHeader, "Time,Direction,FrameID,DataSize,Data,Comment");
}

TEST(CanFrameLogTest, ACommentIsTheSixthCsvColumnAndIsOmittedWhenEmpty)
{
    const auto log = MakeLog();
    const auto entry = Entry(CAN_LOG_DIR_RX, 0x7FF, { 0x01 }, 0);

    EXPECT_EQ(log.FormatLine(*entry, "wheel speed", CanFrameLog::LineStyle::Csv),
        "0.000,RX,7FF,1,01,wheel speed");
    EXPECT_EQ(log.FormatLine(*entry, "", CanFrameLog::LineStyle::Csv), "0.000,RX,7FF,1,01")
        << "an empty comment must not leave a trailing separator";
}

TEST(CanFrameLogTest, TheDirectionColumnFollowsTheEntryNotTheCaller)
{
    const auto log = MakeLog();
    EXPECT_EQ(log.FormatLine(*Entry(CAN_LOG_DIR_TX, 1, { 0x00 }, 0), "",
        CanFrameLog::LineStyle::Csv).substr(6, 2), "TX");
    EXPECT_EQ(log.FormatLine(*Entry(CAN_LOG_DIR_RX, 1, { 0x00 }, 0), "",
        CanFrameLog::LineStyle::Csv).substr(6, 2), "RX");
}

TEST(CanFrameLogTest, ElapsedTimeIsMeasuredFromTheStartTheLogWasGiven)
{
    CanFrameLog log;
    log.SetStart(kStart + std::chrono::milliseconds(1000));

    /* The same entry reads as 0.250 rather than 1.250 once the recording is
       said to have begun a second later. */
    EXPECT_EQ(log.FormatLine(*Entry(CAN_LOG_DIR_TX, 1, { 0x00 }, 1250), "",
        CanFrameLog::LineStyle::Csv).substr(0, 5), "0.250");
}

TEST(CanFrameLogTest, TheColumnLayoutPadsRatherThanSeparates)
{
    const auto log = MakeLog();
    const auto entry = Entry(CAN_LOG_DIR_TX, 0x1A2, { 0xDE, 0xAD }, 1250);

    const std::string line = log.FormatLine(*entry, "", CanFrameLog::LineStyle::Columns);
    EXPECT_EQ(line.find(','), std::string::npos) << "the column layout is not CSV";
    EXPECT_EQ(line.substr(0, 6), "1.250 ");
    EXPECT_EQ(line.substr(6, 6), "TX    ");
    EXPECT_EQ(line.substr(12, 6), "1A2   ");
    EXPECT_EQ(line.substr(18, 6), "2     ");
}

TEST(CanFrameLogTest, AnExtendedIdentifierKeepsAllTwentyNineBits)
{
    const auto log = MakeLog();
    const auto entry = Entry(CAN_LOG_DIR_RX, 0x1FFFFFFF, { 0x00 }, 0);

    EXPECT_NE(log.FormatLine(*entry, "", CanFrameLog::LineStyle::Csv).find("1FFFFFFF"),
        std::string::npos);
}

TEST(CanFrameLogTest, RecordingIsOffUntilItIsTurnedOnAndClearingKeepsIt)
{
    CanFrameLog log = MakeLog();
    EXPECT_FALSE(log.IsRecording());
    EXPECT_TRUE(log.Empty());

    log.SetRecording(true);
    log.Append(Entry(CAN_LOG_DIR_TX, 1, { 0x00 }, 0));
    EXPECT_FALSE(log.Empty());
    EXPECT_EQ(log.Entries().size(), 1u);

    log.Clear();
    EXPECT_TRUE(log.Empty());
    EXPECT_TRUE(log.IsRecording()) << "clearing the entries is not the same as stopping";
}
