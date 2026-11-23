#include "pch.hpp"
#include "CorsairLightingPanel.hpp"

#include <wx/clrpicker.h>
#include <wx/dcbuffer.h>

#include <algorithm>
#include <cmath>

namespace
{
using namespace corsair_lighting;

wxColour ToWxColour(Rgb color) { return { color.r, color.g, color.b }; }

Rgb FromWxColour(const wxColour& color) { return { color.Red(), color.Green(), color.Blue() }; }

wxString StatusText(Status status)
{
    switch(status)
    {
        case Status::Unavailable: return "Keyboard control requires a Windows build with HIDAPI.";
        case Status::Disabled: return "Keyboard control is off.";
        case Status::Connecting: return "Connecting to the K95 RGB...";
        case Status::Missing: return "Waiting for a Corsair K95 RGB (18 G-keys).";
        case Status::OpenFailed: return "The K95 RGB could not be opened. Retrying...";
        case Status::WriteFailed: return "Lighting reports could not be sent. Retrying...";
        case Status::Active: return "Sending lighting to the Corsair K95 RGB.";
    }
    return {};
}
}

CorsairLightingPanel::CorsairLightingPanel(wxWindow* parent, Controller& controller)
    : wxPanel(parent, wxID_ANY), m_controller(controller)
{
    const int spacing = FromDIP(10);
    auto* root = new wxBoxSizer(wxVERTICAL);

    m_enabled = new wxCheckBox(this, wxID_ANY, "Control keyboard lighting");
    root->Add(m_enabled, 0, wxBOTTOM, spacing);
    m_status = new wxStaticText(this, wxID_ANY, wxEmptyString);
    root->Add(m_status, 0, wxBOTTOM, spacing);

    auto* box = new wxStaticBoxSizer(wxVERTICAL, this, "Effect settings");
    auto* boxWindow = box->GetStaticBox();
    auto* grid = new wxFlexGridSizer(4, spacing / 2, spacing);
    grid->AddGrowableCol(1);
    grid->AddGrowableCol(3);
    const auto add = [&](const wxString& label, wxWindow* control)
    {
        grid->Add(new wxStaticText(boxWindow, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(control, 0, wxEXPAND);
        control->SetName(label);
    };

    m_effect = new wxChoice(boxWindow, wxID_ANY);
    for(const char* name : { "Rainbow", "Color wave", "Breathing", "Sparkle", "Solid" })
        m_effect->Append(name);
    add("Effect", m_effect);
    m_direction = new wxChoice(boxWindow, wxID_ANY);
    for(const char* name : { "Left to right", "Right to left", "Top to bottom", "Bottom to top" })
        m_direction->Append(name);
    add("Direction", m_direction);

    const auto addSlider = [&](const wxString& label, int value, int minimum, int maximum)
    {
        auto* slider = new wxSlider(boxWindow, wxID_ANY, value, minimum, maximum,
            wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_LABELS);
        add(label, slider);
        slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { ApplyControls(); });
        return slider;
    };
    m_speed = addSlider("Speed (%)", 50, 1, 200);
    m_brightness = addSlider("Brightness (%)", 100, 0, 100);
    m_width = addSlider("Wave width (%)", 100, 25, 200);
    m_saturation = addSlider("Saturation (%)", 100, 0, 100);

    m_first = new wxColourPickerCtrl(boxWindow, wxID_ANY, ToWxColour(Options{}.first), wxDefaultPosition,
        wxDefaultSize, wxCLRP_DEFAULT_STYLE | wxCLRP_SHOW_LABEL);
    m_second = new wxColourPickerCtrl(boxWindow, wxID_ANY, ToWxColour(Options{}.second), wxDefaultPosition,
        wxDefaultSize, wxCLRP_DEFAULT_STYLE | wxCLRP_SHOW_LABEL);
    add("Primary color", m_first);
    add("Secondary color", m_second);
    m_density = addSlider("Sparkle density (%)", 25, 0, 100);
    box->Add(grid, 1, wxEXPAND | wxALL, spacing);
    root->Add(box, 0, wxEXPAND | wxBOTTOM, spacing);

    auto* previewBox = new wxStaticBoxSizer(wxVERTICAL, this, "Keyboard preview");
    m_preview = new wxPanel(previewBox->GetStaticBox());
    m_preview->SetMinSize(FromDIP(wxSize(240, 130)));
    m_preview->SetBackgroundStyle(wxBG_STYLE_PAINT);
    m_preview->Bind(wxEVT_PAINT, [this](wxPaintEvent&) { PaintPreview(); });
    m_preview->Bind(wxEVT_SIZE, [this](wxSizeEvent& event)
    {
        m_preview->Refresh(false);
        event.Skip();
    });
    previewBox->Add(m_preview, 1, wxEXPAND | wxALL, spacing);
    root->Add(previewBox, 1, wxEXPAND | wxBOTTOM, spacing);
    root->Add(new wxStaticText(this, wxID_ANY, "Use Save everything to keep these settings for the next launch."));

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(root, 1, wxEXPAND | wxALL, spacing);
    SetSizer(outer);

    m_enabled->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ApplyControls(); });
    m_effect->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyControls(); });
    m_direction->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyControls(); });
    m_first->Bind(wxEVT_COLOURPICKER_CHANGED, [this](wxColourPickerEvent&) { ApplyControls(); });
    m_second->Bind(wxEVT_COLOURPICKER_CHANGED, [this](wxColourPickerEvent&) { ApplyControls(); });
    UpdateControls(m_controller.GetOptions());
    UpdateStatus();
}

void CorsairLightingPanel::ApplyControls()
{
    Options options;
    options.enabled = m_enabled->GetValue();
    options.effect = static_cast<Effect>(m_effect->GetSelection());
    options.direction = static_cast<Direction>(m_direction->GetSelection());
    options.speed = m_speed->GetValue();
    options.width = m_width->GetValue();
    options.brightness = m_brightness->GetValue();
    options.saturation = m_saturation->GetValue();
    options.density = m_density->GetValue();
    options.first = FromWxColour(m_first->GetColour());
    options.second = FromWxColour(m_second->GetColour());
    m_controller.SetOptions(options);
    UpdateControls(options);
    UpdateStatus();
    m_preview->Refresh(false);
}

void CorsairLightingPanel::UpdateControls(const Options& options)
{
    m_options = options;
    m_enabled->SetValue(options.enabled);
    m_effect->SetSelection(static_cast<int>(options.effect));
    m_direction->SetSelection(static_cast<int>(options.direction));
    m_speed->SetValue(options.speed);
    m_width->SetValue(options.width);
    m_brightness->SetValue(options.brightness);
    m_saturation->SetValue(options.saturation);
    m_density->SetValue(options.density);
    m_first->SetColour(ToWxColour(options.first));
    m_second->SetColour(ToWxColour(options.second));

    const bool rainbow = options.effect == Effect::Rainbow;
    const bool traveling = rainbow || options.effect == Effect::ColorWave;
    const bool solid = options.effect == Effect::Solid;
    m_enabled->Enable(m_controller.GetStatus() != Status::Unavailable);
    m_direction->Enable(traveling);
    m_width->Enable(traveling);
    m_speed->Enable(!solid);
    m_saturation->Enable(rainbow);
    m_density->Enable(options.effect == Effect::Sparkle);
    m_first->Enable(!rainbow);
    m_second->Enable(!rainbow && !solid);
}

void CorsairLightingPanel::UpdateStatus()
{
    const auto text = StatusText(m_controller.GetStatus());
    if(m_status->GetLabel() != text)
    {
        m_status->SetLabel(text);
        Layout();
    }
}

void CorsairLightingPanel::On100msTimer()
{
    if(!IsShownOnScreen())
        return;

    const auto options = m_controller.GetOptions();
    const bool changed = options != m_options;
    if(changed)
        UpdateControls(options);
    UpdateStatus();
    if(changed || options.effect != Effect::Solid)
        m_preview->Refresh(false);
}

void CorsairLightingPanel::PaintPreview()
{
    wxAutoBufferedPaintDC dc(m_preview);
    dc.SetBackground(wxBrush(wxColour(27, 30, 37)));
    dc.Clear();
    dc.SetPen(wxPen(wxColour(53, 57, 66)));

    const auto size = m_preview->GetClientSize();
    const int padding = FromDIP(10);
    const double scale = std::min((size.x - 2 * padding) / KeyboardWidth,
        (size.y - 2 * padding) / KeyboardHeight);
    if(scale < 2.0)
        return;

    const double left = (size.x - scale * KeyboardWidth) * 0.5;
    const double top = (size.y - scale * KeyboardHeight) * 0.5;
    const auto frame = m_controller.RenderPreview();
    for(const Key& key : K95Keys())
    {
        if(key.alternate)
            continue;
        dc.SetBrush(wxBrush(ToWxColour(frame[key.led])));
        dc.DrawRoundedRectangle(static_cast<int>(std::lround(left + key.x * scale)),
            static_cast<int>(std::lround(top + key.y * scale)),
            static_cast<int>(std::lround((key.width - 0.13) * scale)),
            static_cast<int>(std::lround((key.height - 0.13) * scale)), scale * 0.14);
    }
}
