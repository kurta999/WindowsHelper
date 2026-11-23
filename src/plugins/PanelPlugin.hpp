#pragma once

#include "Logger.hpp"
#include "plugins/BusPlugin.hpp"

#include <wx/dynlib.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/stdpaths.h>

#include <memory>

template <typename Plugin>
class PanelPlugin
{
public:
    template <typename... Args>
    Plugin* Load(const wxString& name, Args&... args)
    {
        const wxFileName executable(wxStandardPaths::Get().GetExecutablePath());
        const wxFileName module(executable.GetPath(), wxDynamicLibrary::CanonicalizeName(name, wxDL_MODULE));
        const wxString path = module.GetFullPath();
        wxLogNull suppressWxDialog;
        if(!m_library.Load(path, wxDL_VERBATIM | wxDL_NOW))
        {
            LOG(LogLevel::Error, "Could not load plugin '{}'", path.ToStdString());
            return nullptr;
        }

        // The entry point identifies the plugin's type and ABI version.
        auto create = reinterpret_cast<typename Plugin::Factory>(m_library.RawGetSymbol(Plugin::EntryPoint));
        if(create)
        {
            try
            {
                m_plugin.reset(create(args...));
                return m_plugin.get();
            }
            catch(const std::exception& error)
            {
                LOG(LogLevel::Error, "Could not initialize plugin '{}': {}", path.ToStdString(), error.what());
            }
        }
        else
            LOG(LogLevel::Error, "Plugin '{}' does not export {}", path.ToStdString(), Plugin::EntryPoint);
        m_library.Unload();
        return nullptr;
    }

    [[nodiscard]] Plugin* Get() const { return m_plugin.get(); }

    void Reset()
    {
        m_plugin.reset();
        if(m_library.IsLoaded())
            m_library.Unload();
    }

private:
    wxDynamicLibrary m_library;
    std::unique_ptr<Plugin> m_plugin;
};
