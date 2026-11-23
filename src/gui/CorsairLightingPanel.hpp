#pragma once

#include "CorsairLighting.hpp"

#include <wx/panel.h>
#include <functional>

class MacroSettings;
class wxCheckBox;
class wxChoice;
class wxColourPickerCtrl;
class wxSlider;
class wxStaticText;

class CorsairLightingPanel final : public wxPanel
{
public:
    CorsairLightingPanel(wxWindow* parent, corsair_lighting::Controller& controller,
        MacroSettings& macros, std::function<void()> macrosChanged);
    void On100msTimer();

private:
    void ApplyControls();
    void UpdateControls(const corsair_lighting::Options& options);
    void UpdateStatus();
    bool UpdateKeyLabels();
    void PaintPreview();
    void EditKey(const wxPoint& position);

    corsair_lighting::Controller& m_controller;
    MacroSettings& m_macros;
    std::function<void()> m_macrosChanged;
    corsair_lighting::Options m_options;
    std::optional<std::uintptr_t> m_inputLayout;
    std::array<wxString, corsair_lighting::LedCount> m_keyLabels;
    wxCheckBox* m_enabled = nullptr;
    wxCheckBox* m_startOnLaunch = nullptr;
    wxStaticText* m_status = nullptr;
    wxChoice* m_effect = nullptr;
    wxChoice* m_direction = nullptr;
    wxChoice* m_layout = nullptr;
    wxSlider* m_speed = nullptr;
    wxSlider* m_width = nullptr;
    wxSlider* m_brightness = nullptr;
    wxSlider* m_saturation = nullptr;
    wxSlider* m_density = nullptr;
    wxColourPickerCtrl* m_first = nullptr;
    wxColourPickerCtrl* m_second = nullptr;
    wxPanel* m_preview = nullptr;
};
