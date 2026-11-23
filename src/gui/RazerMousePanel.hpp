#pragma once

#include "RazerMouse.hpp"

#include <wx/panel.h>

class MacroSettings;
class wxButton;
class wxCheckBox;
class wxChoice;
class wxColourPickerCtrl;
class wxSlider;
class wxStaticText;

class RazerMousePanel final : public wxPanel
{
public:
    RazerMousePanel(wxWindow* parent, razer_mouse::Controller& controller, MacroSettings& macros);
    void On100msTimer();

private:
    void ReadControls();
    void UpdateControls(const razer_mouse::Options& options);

    razer_mouse::Controller& m_controller;
    razer_mouse::Options m_options;
    void* m_inputWindow;
    wxChoice* m_effect = nullptr;
    wxSlider* m_brightness = nullptr;
    wxChoice* m_duration = nullptr;
    std::array<wxColourPickerCtrl*, razer_mouse::Zones.size()> m_colors{};
    std::array<wxCheckBox*, razer_mouse::Zones.size()> m_cycle{};
    wxCheckBox* m_startOnLaunch = nullptr;
    wxCheckBox* m_enableMacros = nullptr;
    wxButton* m_apply = nullptr;
    wxStaticText* m_lightStatus = nullptr;
    wxStaticText* m_macroStatus = nullptr;
};
