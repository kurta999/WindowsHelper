#pragma once

#include "CorsairLighting.hpp"

#include <wx/panel.h>

class wxCheckBox;
class wxChoice;
class wxColourPickerCtrl;
class wxSlider;
class wxStaticText;

class CorsairLightingPanel final : public wxPanel
{
public:
    CorsairLightingPanel(wxWindow* parent, corsair_lighting::Controller& controller);
    void On100msTimer();

private:
    void ApplyControls();
    void UpdateControls(const corsair_lighting::Options& options);
    void UpdateStatus();
    void PaintPreview();

    corsair_lighting::Controller& m_controller;
    corsair_lighting::Options m_options;
    wxCheckBox* m_enabled = nullptr;
    wxStaticText* m_status = nullptr;
    wxChoice* m_effect = nullptr;
    wxChoice* m_direction = nullptr;
    wxSlider* m_speed = nullptr;
    wxSlider* m_width = nullptr;
    wxSlider* m_brightness = nullptr;
    wxSlider* m_saturation = nullptr;
    wxSlider* m_density = nullptr;
    wxColourPickerCtrl* m_first = nullptr;
    wxColourPickerCtrl* m_second = nullptr;
    wxPanel* m_preview = nullptr;
};
