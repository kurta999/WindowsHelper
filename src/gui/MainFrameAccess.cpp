#include "pch.hpp"

#include "MainFrameAccess.hpp"

MyFrame* TryGetMainFrame() noexcept
{
    wxApp* app = wxTheApp;
    if(!app)
        return nullptr;
    return dynamic_cast<MyFrame*>(app->GetTopWindow());
}
