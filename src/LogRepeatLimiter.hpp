#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>

class LogRepeatLimiter
{
public:
    using Clock = std::chrono::steady_clock;

    // An empty result suppresses this entry. Otherwise the result is the
    // number of identical entries skipped since this entry last appeared.
    [[nodiscard]] std::optional<std::size_t> Observe(int level,
        const std::source_location& location, std::string_view message, Clock::time_point now)
    {
        const auto match = std::find_if(m_recent.begin(), m_recent.end(), [&](const Entry& entry)
            {
                return entry.level == level && entry.line == location.line()
                    && entry.column == location.column() && entry.message == message
                    && entry.file == location.file_name() && entry.function == location.function_name();
            });
        if(match == m_recent.end())
        {
            m_recent.push_front({level, location.line(), location.column(), std::string(location.file_name()),
                std::string(location.function_name()), std::string(message), now, 0});
            if(m_recent.size() > kMaxEntries)
                m_recent.pop_back();
            return 0;
        }

        m_recent.splice(m_recent.begin(), m_recent, match);
        if(now - match->last_written < kInterval)
        {
            ++match->skipped;
            return std::nullopt;
        }

        const auto skipped = match->skipped;
        match->skipped = 0;
        match->last_written = now;
        return skipped;
    }

private:
    static constexpr auto kInterval = std::chrono::minutes(1);
    static constexpr std::size_t kMaxEntries = 128;

    struct Entry
    {
        int level;
        std::uint_least32_t line;
        std::uint_least32_t column;
        std::string file;
        std::string function;
        std::string message;
        Clock::time_point last_written;
        std::size_t skipped;
    };

    std::list<Entry> m_recent;
};
