#pragma once

// Observation hooks for the headless stand-ins in HeadlessAppServices.cpp.
//
// The TCP backend hands measurement payloads to Sensors and asks DatabaseLogic
// to regenerate graphs. Neither belongs in a networking test: one owns the
// sensor accumulation pipeline, the other opens the measurement database and
// spawns a graph worker. Both are replaced by definitions that record what they
// were asked to do, so the tests can assert on the hand-off itself.

#include <cstddef>
#include <string>
#include <vector>

namespace e2e
{
struct ForwardedMeasurement
{
    std::string payload;
    std::string from_ip;
};

// !\brief Everything the TCP backend has handed to Sensors since the last reset.
[[nodiscard]] std::vector<ForwardedMeasurement> ForwardedMeasurements();

// !\brief Number of times the backend asked for a graph regeneration.
[[nodiscard]] int GraphGenerationRequests();

void ResetHeadlessAppServices();
}
