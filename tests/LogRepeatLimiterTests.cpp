#include "TestFramework.hpp"

#include "LogRepeatLimiter.hpp"

using namespace std::chrono_literals;

TEST_CASE(ARepeatedLogFailureReportsTheNumberOfSkippedEntries)
{
    LogRepeatLimiter limiter;
    const auto location = std::source_location::current();
    const LogRepeatLimiter::Clock::time_point start{};
    constexpr auto message = "Exception SerialPort serial open: The system cannot find the file specified";

    EXPECT_TRUE(limiter.Observe(1, location, message, start) == 0);
    for(auto elapsed = 1s; elapsed < 60s; elapsed += 1s)
        EXPECT_TRUE(!limiter.Observe(1, location, message, start + elapsed));

    EXPECT_TRUE(limiter.Observe(1, location, message, start + 60s) == 59);
    EXPECT_TRUE(!limiter.Observe(1, location, message, start + 61s));
    EXPECT_TRUE(limiter.Observe(1, location, message, start + 120s) == 1);
    EXPECT_TRUE(limiter.Observe(1, location, message, start + 180s) == 0);
}

TEST_CASE(RepeatedLogsAreTrackedSeparatelyByMessageSeverityAndSource)
{
    LogRepeatLimiter limiter;
    const auto serial_worker = std::source_location::current();
    const auto manual_open = std::source_location::current();
    const LogRepeatLimiter::Clock::time_point start{};

    EXPECT_TRUE(limiter.Observe(1, serial_worker, "Port unavailable", start) == 0);
    EXPECT_TRUE(limiter.Observe(1, serial_worker, "Permission denied", start + 1s) == 0);
    EXPECT_TRUE(limiter.Observe(2, serial_worker, "Port unavailable", start + 1s) == 0);
    EXPECT_TRUE(limiter.Observe(1, manual_open, "Port unavailable", start + 1s) == 0);
    EXPECT_TRUE(!limiter.Observe(1, serial_worker, "Port unavailable", start + 2s));
    EXPECT_TRUE(!limiter.Observe(1, serial_worker, "Permission denied", start + 2s));
    EXPECT_TRUE(limiter.Observe(1, serial_worker, "Port unavailable", start + 60s) == 1);
}

TEST_CASE(RepeatTrackingRetainsRecentlySeenMessagesWhenTheCacheFills)
{
    LogRepeatLimiter limiter;
    const auto location = std::source_location::current();
    const LogRepeatLimiter::Clock::time_point start{};

    EXPECT_TRUE(limiter.Observe(1, location, "Still retrying", start) == 0);
    EXPECT_TRUE(limiter.Observe(1, location, "Old diagnostic", start) == 0);
    for(int diagnostic = 0; diagnostic < 128; ++diagnostic)
    {
        EXPECT_TRUE(limiter.Observe(1, location, std::to_string(diagnostic), start + 1s) == 0);
        EXPECT_TRUE(!limiter.Observe(1, location, "Still retrying", start + 1s));
    }

    EXPECT_TRUE(limiter.Observe(1, location, "Old diagnostic", start + 2s) == 0);
    EXPECT_TRUE(limiter.Observe(1, location, "Still retrying", start + 60s) == 128);
}
