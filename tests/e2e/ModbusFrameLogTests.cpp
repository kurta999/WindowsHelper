#include "pch_core.hpp"

#include "ModbusFrameLog.hpp"

#include <gtest/gtest.h>

#include <thread>
#include <vector>

// The recording is filled by the polling worker and read by the grid that
// renders it. These cover the drain contract that keeps the two apart: a view
// asks for what it has not seen, and is told when the buffer it was reading
// no longer exists.

namespace
{
    // The log owns a mutex, so it is neither copyable nor movable and cannot be
    // handed back from a factory.
    struct RecordingLog
    {
        RecordingLog() { log.SetRecording(true); }
        ModbusFrameLog log;
    };

    void AppendFrame(ModbusFrameLog& log, uint8_t payload)
    {
        const uint8_t data[] = { payload };
        log.Append(MODBUS_LOG_DIR_TX, 0x03, MB_ERR_OK, data, sizeof(data));
    }
}

TEST(ModbusFrameLogTest, AFreshCursorTakesEverythingRecordedSoFar)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    AppendFrame(log, 1);
    AppendFrame(log, 2);

    ModbusLogCursor cursor;
    const auto slice = log.TakeFramesSince(cursor);

    ASSERT_EQ(slice.entries.size(), 2u);
    EXPECT_FALSE(slice.restarted) << "an empty log and a fresh cursor are the same generation";
    EXPECT_EQ(slice.entries[0].data[0], 1);
    EXPECT_EQ(slice.entries[1].data[0], 2);
}

TEST(ModbusFrameLogTest, ASecondDrainOnlyReturnsWhatArrivedInBetween)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    AppendFrame(log, 1);

    ModbusLogCursor cursor;
    EXPECT_EQ(log.TakeFramesSince(cursor).entries.size(), 1u);

    EXPECT_TRUE(log.TakeFramesSince(cursor).entries.empty()) << "nothing new was recorded";

    AppendFrame(log, 2);
    const auto slice = log.TakeFramesSince(cursor);
    ASSERT_EQ(slice.entries.size(), 1u) << "only the frame recorded after the last drain";
    EXPECT_EQ(slice.entries[0].data[0], 2);
}

TEST(ModbusFrameLogTest, ClearingTellsTheNextDrainToStartOver)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    AppendFrame(log, 1);

    ModbusLogCursor cursor;
    ASSERT_EQ(log.TakeFramesSince(cursor).entries.size(), 1u);

    log.Clear();
    AppendFrame(log, 2);

    const auto slice = log.TakeFramesSince(cursor);
    EXPECT_TRUE(slice.restarted) << "the entries the view is showing were discarded";
    ASSERT_EQ(slice.entries.size(), 1u) << "the cursor's old index must not skip the new fill";
    EXPECT_EQ(slice.entries[0].data[0], 2);
}

TEST(ModbusFrameLogTest, ReachingTheEntryLimitAlsoRestartsTheView)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    log.SetMaxEntries(2);
    AppendFrame(log, 1);
    AppendFrame(log, 2);

    ModbusLogCursor cursor;
    ASSERT_EQ(log.TakeFramesSince(cursor).entries.size(), 2u);

    log.TrimIfFull();  /* at the cap, so the whole buffer goes */
    EXPECT_EQ(log.FrameCount(), 0u);

    const auto slice = log.TakeFramesSince(cursor);
    EXPECT_TRUE(slice.restarted);
    EXPECT_TRUE(slice.entries.empty());
}

TEST(ModbusFrameLogTest, StayingUnderTheEntryLimitLeavesTheViewAlone)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    log.SetMaxEntries(10);
    AppendFrame(log, 1);

    ModbusLogCursor cursor;
    ASSERT_EQ(log.TakeFramesSince(cursor).entries.size(), 1u);

    log.TrimIfFull();  /* nowhere near the cap, so nothing is discarded */

    EXPECT_FALSE(log.TakeFramesSince(cursor).restarted);
    EXPECT_EQ(log.FrameCount(), 1u);
}

TEST(ModbusFrameLogTest, ClearingTheFramesDoesNotRestartTheEventView)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    std::vector<uint16_t> registers{ 0x1234 };
    log.AppendEvent(registers);
    AppendFrame(log, 1);

    ModbusLogCursor event_cursor;
    ASSERT_EQ(log.TakeEventsSince(event_cursor).entries.size(), 1u);

    log.Clear();

    /* Clear only discards frames. The special-register grid reads the events,
       so a shared generation counter would have made it rebuild for nothing. */
    const auto slice = log.TakeEventsSince(event_cursor);
    EXPECT_FALSE(slice.restarted);
    EXPECT_TRUE(slice.entries.empty());
}

TEST(ModbusFrameLogTest, TheRecordingFlagIsAdvisoryAndTheCallerHonoursIt)
{
    /* Append stores what it is handed. The transport asks IsRecording before
       building the arguments, so the flag gates the call, not the store. */
    ModbusFrameLog log;
    ASSERT_FALSE(log.IsRecording());

    AppendFrame(log, 1);
    EXPECT_EQ(log.FrameCount(), 1u);
}

TEST(ModbusFrameLogTest, DrainingWhileTheWorkerAppendsLosesNothing)
{
    RecordingLog fixture;
    ModbusFrameLog& log = fixture.log;
    constexpr int kFrames = 2000;

    std::thread worker([&log]
    {
        for(int i = 0; i < kFrames; ++i)
            AppendFrame(log, static_cast<uint8_t>(i & 0xFF));
    });

    /* The grid drains on a timer while the poll loop records. Every frame must
       come back exactly once across the drains. */
    ModbusLogCursor cursor;
    std::vector<uint8_t> seen;
    while(static_cast<int>(seen.size()) < kFrames)
    {
        for(const ModbusLogEntry& entry : log.TakeFramesSince(cursor).entries)
            seen.push_back(entry.data[0]);
    }
    worker.join();

    ASSERT_EQ(static_cast<int>(seen.size()), kFrames);
    for(int i = 0; i < kFrames; ++i)
        ASSERT_EQ(seen[i], static_cast<uint8_t>(i & 0xFF)) << "frames arrived out of order at " << i;
}
