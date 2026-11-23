#pragma once

#include "plugins/BusPlugin.hpp"

#ifdef _WIN32
#define WINDOWSHELPER_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define WINDOWSHELPER_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

void SetBusPluginHost(const BusPluginHost& host);

template <typename Page>
PluginPage MakePluginPage(Page* page)
{
    PluginPage result{page, nullptr, [](wxWindow& window, const wxSize& size)
    {
        if constexpr(requires(Page& p) { p.OnFrameResized(size); })
            static_cast<Page&>(window).OnFrameResized(size);
        else
            window.SetSize(size);
    }};
    if constexpr(requires(Page& p) { p.On10MsTimer(); })
        result.tick = [](wxWindow& window) { static_cast<Page&>(window).On10MsTimer(); };
    return result;
}
