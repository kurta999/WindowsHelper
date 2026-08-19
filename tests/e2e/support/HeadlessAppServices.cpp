// Headless stand-ins for the services the TCP backend reaches for.
//
// This is the same idea as HeadlessLogger: link a different definition of a few
// out-of-line members instead of the translation unit that drags the rest of
// the application in. src/Sensors.cpp, src/DatabaseLogic.cpp and
// src/GraphGenerator.cpp are deliberately not part of the end-to-end target, so
// there is nothing here to collide with.
//
// Only the members Server, Session and TcpMessageExecutor actually call are
// defined. If a new call site appears, the linker says so.

#include "pch.hpp"

#include "support/HeadlessAppServices.hpp"

namespace
{
std::mutex g_mutex;
std::vector<e2e::ForwardedMeasurement> g_forwarded;
int g_graphRequests = 0;
}

namespace e2e
{
std::vector<ForwardedMeasurement> ForwardedMeasurements()
{
    std::scoped_lock lock(g_mutex);
    return g_forwarded;
}

int GraphGenerationRequests()
{
    std::scoped_lock lock(g_mutex);
    return g_graphRequests;
}

void ResetHeadlessAppServices()
{
    std::scoped_lock lock(g_mutex);
    g_forwarded.clear();
    g_graphRequests = 0;
}
}

/* --- Sensors --- */

void Sensors::HandleAndForwardIncomingMeasurements(const char* data, size_t len, const char* from_ip)
{
    std::scoped_lock lock(g_mutex);
    g_forwarded.push_back(e2e::ForwardedMeasurement{
        std::string(data ? data : "", data ? len : 0),
        std::string(from_ip ? from_ip : "") });
}

/* --- DatabaseLogic and the graph worker it owns --- */

DatabaseLogic::DatabaseLogic() = default;
DatabaseLogic::~DatabaseLogic() = default;

void DatabaseLogic::GenerateGraphs(uint16_t)
{
    std::scoped_lock lock(g_mutex);
    ++g_graphRequests;
}

GraphGenerator::~GraphGenerator() = default;
