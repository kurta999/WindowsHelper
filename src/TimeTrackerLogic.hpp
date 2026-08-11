#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace time_tracker_logic
{
struct Interval
{
    std::int64_t start{};
    std::int64_t end{};
};

// Returns one flag per input interval. End points that merely touch are not
// overlaps; invalid/zero-duration intervals are ignored.
[[nodiscard]] std::vector<bool> DetectOverlaps(std::span<const Interval> intervals);
}
