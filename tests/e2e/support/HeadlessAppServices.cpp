// A headless stand-in for the measurement database.
//
// This is the same idea as HeadlessLogger: link a different definition of a few
// out-of-line members instead of the translation unit that drags the rest of
// the application in. src/DatabaseLogic.cpp and src/GraphGenerator.cpp are
// deliberately not part of the end-to-end target, so there is nothing here to
// collide with - and no test opens meas_data.db or starts a graph worker.
//
// Everything above the database is the real thing: Sensors accumulates and
// writes graphs for real, and the TCP backend feeds it for real.

#include "pch.hpp"

#include "support/HeadlessAppServices.hpp"

namespace
{
std::mutex g_mutex;
std::vector<Measurement> g_inserted;
int g_graphRequests = 0;
}

namespace e2e
{
std::vector<Measurement> InsertedMeasurements()
{
    std::scoped_lock lock(g_mutex);
    return g_inserted;
}

int GraphGenerationRequests()
{
    std::scoped_lock lock(g_mutex);
    return g_graphRequests;
}

void ResetHeadlessAppServices()
{
    std::scoped_lock lock(g_mutex);
    g_inserted.clear();
    g_graphRequests = 0;
}
}

/* --- DatabaseLogic and the graph worker it owns --- */

DatabaseLogic::DatabaseLogic() = default;
DatabaseLogic::~DatabaseLogic() = default;

void DatabaseLogic::GenerateGraphs(uint16_t)
{
    std::scoped_lock lock(g_mutex);
    ++g_graphRequests;
}

void DatabaseLogic::InsertMeasurement(const Measurement& measurement)
{
    std::scoped_lock lock(g_mutex);
    g_inserted.push_back(measurement);
}

std::optional<GraphData> DatabaseLogic::TakeGeneratedGraphs()
{
    /* Nothing was generated, so the sensor pipeline keeps the rolling window it
       accumulated itself rather than replacing it with database rows. */
    return std::nullopt;
}

std::chrono::steady_clock::time_point DatabaseLogic::GetLastUpdateTime() const
{
    return std::chrono::steady_clock::now();
}

/* DatabaseLogic owns the [Graph] settings block. The end-to-end suite never
   reads settings for it, so the binding is present but inert. */
void DatabaseLogic::LoadSettings(SettingsReader&)
{
}

void DatabaseLogic::SaveSettings(std::ostream&, bool) const
{
}

GraphGenerator::~GraphGenerator() = default;
