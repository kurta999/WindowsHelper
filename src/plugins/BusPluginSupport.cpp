#include "pch.hpp"
#include "plugins/BusPluginSupport.hpp"
#include "gui/MainFrameAccess.hpp"

namespace
{
void (*postNotification)(AppNotification) = nullptr;
}

void SetBusPluginHost(const BusPluginHost& host)
{
    Logger::SetHostLogger(host.logger);
    postNotification = host.postNotification;
}

void PostAppNotification(AppNotification notification)
{
    postNotification(std::move(notification));
}
