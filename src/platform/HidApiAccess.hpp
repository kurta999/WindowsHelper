#pragma once

#include <mutex>

namespace platform
{
// HIDAPI initializes on enumeration/open and keeps a global error buffer.
// Serialize those calls across the Corsair input and lighting workers.
inline std::mutex hidApiDiscoveryMutex;
}
