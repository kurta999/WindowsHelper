#pragma once

// Observation hooks for the headless stand-in in HeadlessAppServices.cpp.
//
// The sensor pipeline writes every finished measurement into the measurement
// database and asks a worker to regenerate the graphs from it. Neither belongs
// in these tests: one opens an SQLite file, the other spawns a thread that
// queries it. DatabaseLogic is therefore replaced by a definition that records
// what it was asked to do, so the tests can assert on the hand-off itself.

#include <cstddef>
#include <string>
#include <vector>

class Measurement;

namespace e2e
{
// !\brief Every measurement the pipeline handed to the database, in order.
[[nodiscard]] std::vector<Measurement> InsertedMeasurements();

// !\brief Number of times something asked for a graph regeneration.
[[nodiscard]] int GraphGenerationRequests();

void ResetHeadlessAppServices();
}
