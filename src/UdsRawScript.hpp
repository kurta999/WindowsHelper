#pragma once

#include "utils/HexBytes.hpp"
#include "utils/NumberParsing.hpp"

#include <chrono>
#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// !\brief The mini-script the UDS raw dialog sends: frames and delays.
//
// The parsing lived inside CanUdsRawDialog::HandleFrameSending, interleaved
// with the sending and the sleeping, so the syntax - lines split on newlines
// or semicolons, "DELAY:<ms>" directives, everything else hex with separators
// allowed - existed only as the shape of one GUI loop and had no tests.
namespace uds_raw
{
struct Step
{
    enum class Kind : std::uint8_t { Delay, Frame };
    Kind kind = Kind::Frame;
    // !\brief Milliseconds, for a Delay step.
    int delay_ms = 0;
    // !\brief The bytes to send, for a Frame step.
    std::vector<std::uint8_t> payload;
};

struct Skipped
{
    std::string line;
    // !\brief "empty" or "not hex" - the two reasons the dialog logged.
    std::string_view reason;
};

struct Script
{
    std::vector<Step> steps;
    std::vector<Skipped> skipped;
};

// !\brief Parse one script. Lines that parse as neither delay nor hex are
// collected in `skipped` and otherwise ignored, exactly as the dialog's loop
// logged and continued.
[[nodiscard]] inline Script Parse(std::string_view text, std::size_t max_frame_len)
{
    Script script;

    std::size_t begin = 0;
    while(begin <= text.size())
    {
        const std::size_t end = text.find_first_of("\n;", begin);
        std::string_view line = text.substr(begin,
            end == std::string_view::npos ? std::string_view::npos : end - begin);
        begin = end == std::string_view::npos ? text.size() + 1 : end + 1;

        /* The old split compressed adjacent separators; an all-separator gap
           produced no line at all rather than an "empty input" warning. */
        if(line.empty())
            continue;

        /* "DELAY" plus one separator character of any kind, then the number -
           the same shape the sscanf format accepted. */
        if(line.starts_with("DELAY") && line.size() > 6)
        {
            const auto digits = line.substr(6);
            if(digits.front() >= '0' && digits.front() <= '9')
            {
                if(const auto delay = utils::TryParse<int>(digits, utils::ParseMode::Prefix))
                {
                    script.steps.push_back({ Step::Kind::Delay, *delay, {} });
                    continue;
                }
            }
        }

        const std::string digits = utils::StripHexSeparators(line);
        if(digits.empty())
        {
            script.skipped.push_back({ std::string(line), "empty" });
            continue;
        }

        auto payload = utils::ParseHexBytes(digits, max_frame_len);
        if(!payload)
        {
            script.skipped.push_back({ std::string(line), "not hex" });
            continue;
        }

        script.steps.push_back({ Step::Kind::Frame, 0, std::move(*payload) });
    }
    return script;
}

template<typename Send, typename Wait>
[[nodiscard]] bool Run(const Script& script, std::chrono::milliseconds frame_delay,
    std::chrono::milliseconds response_wait, std::stop_token stop, Send&& send, Wait&& wait)
{
    for(const auto& step : script.steps)
    {
        if(stop.stop_requested())
            return false;
        if(step.kind == Step::Kind::Delay)
            wait(std::chrono::milliseconds(step.delay_ms));
        else
        {
            if(!send(step.payload))
                return false;
            wait(frame_delay);
        }
    }
    if(stop.stop_requested())
        return false;
    // Receive traffic never extends this final wait.
    wait(response_wait);
    return !stop.stop_requested();
}
}
