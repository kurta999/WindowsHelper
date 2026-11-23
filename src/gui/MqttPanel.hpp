#pragma once

#include <wx/panel.h>

#include <memory>

namespace mqtt
{
class Workspace;

class Panel final : public wxPanel
{
public:
    Panel(wxWindow* parent, Workspace& workspace, const wxSize& size);
    ~Panel() override;
    void On10MsTimer();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
