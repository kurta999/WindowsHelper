#include "pch.hpp"
#include "RazerMousePanel.hpp"

#include "KeyboardKeyDialog.hpp"

#include <wx/clrpicker.h>

namespace
{
using namespace razer_mouse;

wxString LightingStatus(Status status)
{
    switch(status)
    {
        case Status::Unavailable: return "Mouse lighting requires a build with HIDAPI.";
        case Status::Ready: return "Choose an effect and apply it to the mouse.";
        case Status::Applying: return "Applying lighting...";
        case Status::Applied: return "Lighting applied to the DeathAdder Elite.";
        case Status::Missing: return "DeathAdder Elite not detected. Reconnect it and try again.";
        case Status::Failed: return "The mouse did not accept all lighting settings. Try applying again.";
        case Status::InUse: return "Another WindowsHelper instance controls the DeathAdder Elite.";
    }
    return {};
}
}

RazerMousePanel::RazerMousePanel(wxWindow* parent, Controller& controller, MacroSettings& macros)
    : wxPanel(parent, wxID_ANY), m_controller(controller),
#ifdef _WIN32
      m_inputWindow(parent->GetHandle())
#else
      m_inputWindow(nullptr)
#endif
{
    const int spacing = FromDIP(10);
    auto* root = new wxBoxSizer(wxVERTICAL);
    auto* lighting = new wxStaticBoxSizer(wxVERTICAL, this, "DeathAdder Elite lighting");
    auto* lightPanel = lighting->GetStaticBox();
    auto* grid = new wxFlexGridSizer(4, spacing / 2, spacing);
    grid->AddGrowableCol(1);
    grid->AddGrowableCol(3);
    const auto add = [&](const wxString& label, wxWindow* control)
    {
        grid->Add(new wxStaticText(lightPanel, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(control, 0, wxEXPAND);
        control->SetName(label);
    };
    m_effect = new wxChoice(lightPanel, wxID_ANY);
    for(const char* name : { "Static", "Spectrum cycling", "Breathing", "Reactive", "Off" })
        m_effect->Append(name);
    add("Effect", m_effect);
    m_brightness = new wxSlider(lightPanel, wxID_ANY, 70, 0, 100,
        wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_LABELS);
    add("Brightness (%)", m_brightness);
    for(std::size_t i = 0; i < Zones.size(); ++i)
    {
        m_colors[i] = new wxColourPickerCtrl(lightPanel, wxID_ANY, *wxBLACK,
            wxDefaultPosition, wxDefaultSize, wxCLRP_DEFAULT_STYLE | wxCLRP_SHOW_LABEL);
        const bool logo = Zones[i] == Zone::Logo;
        const auto* label = logo ? "Logo color" : "Scroll-wheel color";
        m_colors[i]->SetName(label);
        m_colors[i]->SetToolTip("Set the starting color when this light cycles.");
        m_cycle[i] = new wxCheckBox(lightPanel, wxID_ANY, "Cycle");
        m_cycle[i]->SetName(logo ? "Cycle logo light" : "Cycle scroll-wheel light");

        auto* zoneControls = new wxBoxSizer(wxHORIZONTAL);
        zoneControls->Add(m_colors[i], 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, spacing);
        zoneControls->Add(m_cycle[i], 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(new wxStaticText(lightPanel, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(zoneControls, 0, wxEXPAND);

        m_colors[i]->Bind(wxEVT_COLOURPICKER_CHANGED, [this](wxColourPickerEvent&) { ReadControls(); });
        m_cycle[i]->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ReadControls(); });
    }
    m_duration = new wxChoice(lightPanel, wxID_ANY);
    for(const char* name : { "Short", "Medium", "Long" })
        m_duration->Append(name);
    add("Reactive duration", m_duration);
    lighting->Add(grid, 0, wxEXPAND | wxALL, spacing);

    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    m_apply = new wxButton(lightPanel, wxID_ANY, "Apply lighting");
    m_startOnLaunch = new wxCheckBox(lightPanel, wxID_ANY, "Apply saved lighting on launch");
    actions->Add(m_apply, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, spacing);
    actions->Add(m_startOnLaunch, 0, wxALIGN_CENTER_VERTICAL);
    lighting->Add(actions, 0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    m_lightStatus = new wxStaticText(lightPanel, wxID_ANY, wxEmptyString);
    lighting->Add(m_lightStatus, 0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    root->Add(lighting, 0, wxEXPAND | wxBOTTOM, spacing);

    auto* bindings = new wxStaticBoxSizer(wxVERTICAL, this, "Mouse button macros");
    auto* macroPanel = bindings->GetStaticBox();
    m_enableMacros = new wxCheckBox(macroPanel, wxID_ANY, "Enable mouse button macros");
    bindings->Add(m_enableMacros, 0, wxALL, spacing);
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    for(const auto& button : Buttons)
    {
        auto* edit = new wxButton(macroPanel, wxID_ANY, button.label);
        edit->Bind(wxEVT_BUTTON, [this, button, &macros](wxCommandEvent&)
        {
            KeyboardKeyDialog dialog(this, button.key, &macros, std::nullopt, std::nullopt, button.label);
            dialog.ShowModal();
        });
        buttons->Add(edit, 0, wxRIGHT, spacing);
    }
    bindings->Add(buttons, 0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    m_macroStatus = new wxStaticText(macroPanel, wxID_ANY, wxEmptyString);
    bindings->Add(m_macroStatus, 0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    bindings->Add(new wxStaticText(macroPanel, wxID_ANY, "Macros run alongside the buttons' normal Windows actions."),
        0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    root->Add(bindings, 0, wxEXPAND | wxBOTTOM, spacing);
    root->Add(new wxStaticText(this, wxID_ANY, "Use Edit > Save everything to keep these settings for the next launch."));
    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(root, 1, wxEXPAND | wxALL, spacing);
    SetSizer(outer);

    m_effect->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ReadControls(); });
    m_brightness->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { ReadControls(); });
    m_duration->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ReadControls(); });
    m_startOnLaunch->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ReadControls(); });
    m_enableMacros->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ReadControls(); });
    m_apply->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
    {
        ReadControls();
        m_controller.ApplyLighting();
        On100msTimer();
    });
    UpdateControls(m_controller.GetOptions());
    m_controller.UpdateButtonInput(m_inputWindow);
    m_lightStatus->SetLabel(LightingStatus(m_controller.GetStatus()));
}

void RazerMousePanel::ReadControls()
{
    Options options;
    options.lighting.effect = static_cast<Effect>(m_effect->GetSelection());
    options.lighting.brightness = m_brightness->GetValue();
    options.lighting.reactiveDuration = m_duration->GetSelection() + 1;
    for(std::size_t i = 0; i < Zones.size(); ++i)
    {
        const auto color = m_colors[i]->GetColour();
        options.lighting.colors[i] = { color.Red(), color.Green(), color.Blue() };
        options.lighting.cycle[i] = m_cycle[i]->GetValue();
    }
    options.startOnLaunch = m_startOnLaunch->GetValue();
    options.macrosEnabled = m_enableMacros->GetValue();
    m_controller.SetOptions(options);
    UpdateControls(options);
    On100msTimer();
}

void RazerMousePanel::UpdateControls(const Options& options)
{
    m_options = options;
    const auto effect = options.lighting.effect;
    m_effect->SetSelection(static_cast<int>(effect));
    m_brightness->SetValue(options.lighting.brightness);
    m_brightness->Enable(effect != Effect::Off);
    m_duration->SetSelection(options.lighting.reactiveDuration - 1);
    m_duration->Enable(effect == Effect::Reactive);
    for(std::size_t i = 0; i < Zones.size(); ++i)
    {
        const auto color = options.lighting.colors[i];
        m_colors[i]->SetColour(wxColour(color.r, color.g, color.b));
        m_colors[i]->Enable(effect != Effect::Off);
        m_cycle[i]->SetValue(options.lighting.cycle[i]);
        m_cycle[i]->Enable(effect == Effect::Spectrum);
    }
    const bool available = m_controller.GetStatus() != Status::Unavailable;
    m_startOnLaunch->SetValue(options.startOnLaunch);
    m_startOnLaunch->Enable(available);
    m_enableMacros->SetValue(options.macrosEnabled);
}

void RazerMousePanel::On100msTimer()
{
    m_controller.UpdateButtonInput(m_inputWindow);
    if(!IsShownOnScreen())
        return;
    if(const auto options = m_controller.GetOptions(); options != m_options)
        UpdateControls(options);

    const auto status = m_controller.GetStatus();
    m_apply->Enable(status != Status::Unavailable && status != Status::Applying);
    const auto lightText = LightingStatus(status);
    if(m_lightStatus->GetLabel() != lightText)
        m_lightStatus->SetLabel(lightText);

    wxString text = "Mouse button macros are off.";
    if(m_options.macrosEnabled)
    {
        if(!m_controller.IsButtonInputRegistered())
            text = "Unable to register mouse button input.";
        else if(const auto button = m_controller.LastButton())
            text = wxString("Last pressed ") + Buttons[*button].label;
        else
            text = "Waiting for a DeathAdder Elite button press.";
    }
    if(m_macroStatus->GetLabel() != text)
        m_macroStatus->SetLabel(text);
}
