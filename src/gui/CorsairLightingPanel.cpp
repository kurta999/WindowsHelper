#include "pch.hpp"
#include "CorsairLightingPanel.hpp"
#include "KeyboardKeyDialog.hpp"

#include <wx/clrpicker.h>
#include <wx/dcbuffer.h>

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
using namespace corsair_lighting;

wxColour ToWxColour(Rgb color) { return { color.r, color.g, color.b }; }

Rgb FromWxColour(const wxColour& color) { return { color.Red(), color.Green(), color.Blue() }; }

struct PreviewGeometry
{
    double scale, left, top;

    wxRect Bounds(const Key& key) const
    {
        return { static_cast<int>(std::lround(left + key.x * scale)),
            static_cast<int>(std::lround(top + key.y * scale)),
            static_cast<int>(std::lround((key.width - 0.13) * scale)),
            static_cast<int>(std::lround((key.height - 0.13) * scale)) };
    }
};

PreviewGeometry Geometry(const wxWindow& preview)
{
    const auto size = preview.GetClientSize();
    const int padding = preview.FromDIP(10);
    const double scale = std::min((size.x - 2 * padding) / KeyboardWidth,
        (size.y - 2 * padding) / KeyboardHeight);
    return { scale, (size.x - scale * KeyboardWidth) * 0.5, (size.y - scale * KeyboardHeight) * 0.5 };
}

#ifdef _WIN32
// The LED addresses follow the K95, while Windows labels follow physical scan codes.
constexpr auto KeyScanCodes = []
{
    std::array<unsigned char, LedCount> codes{};
    const auto row = [&](unsigned char scanCode, std::initializer_list<unsigned char> leds)
    {
        for(const auto led : leds)
            codes[led] = scanCode++;
    };
    row(0x02, { 0x0d, 0x19, 0x25, 0x31, 0x3d, 0x49, 0x55, 0x61, 0x6d, 0x79, 0x85, 0x07 });
    row(0x10, { 0x0e, 0x1a, 0x26, 0x32, 0x3e, 0x4a, 0x56, 0x62, 0x6e, 0x7a, 0x86, 0x5a });
    row(0x1e, { 0x0f, 0x1b, 0x27, 0x33, 0x3f, 0x4b, 0x57, 0x63, 0x6f, 0x7b, 0x87 });
    row(0x2c, { 0x1c, 0x28, 0x34, 0x40, 0x4c, 0x58, 0x64, 0x70, 0x7c, 0x88 });
    codes[0x01] = 0x29; // The key to the left of 1.
    codes[0x66] = codes[0x72] = 0x2b; // ANSI backslash and the key beside ISO Enter.
    codes[0x10] = 0x56; // The key beside ISO Left Shift.
    codes[0x13] = 0x7d; // JIS Yen.
    codes[0x8a] = 0x73; // JIS Ro.
    codes[0x8d] = 0x53; // Numpad decimal.
    return codes;
}();

wxString CharacterLabel(std::uint8_t led, HKL layout)
{
    const auto scanCode = KeyScanCodes[led];
    if(!scanCode || !layout)
        return {};
    const auto key = led == 0x8d ? VK_DECIMAL : MapVirtualKeyExW(scanCode, MAPVK_VSC_TO_VK_EX, layout);
    constexpr BYTE unmodified[256]{};
    constexpr UINT preserveKeyboardState = 1 << 2;
    wchar_t characters[8]{};
    const int count = ToUnicodeEx(key, scanCode, unmodified, characters,
        static_cast<int>(std::size(characters)), preserveKeyboardState, layout);
    if(count == 0 || !characters[0])
        return {};
    const auto length = std::min(static_cast<int>(std::size(characters)), count < 0 ? 1 : count);
    CharUpperBuffW(characters, length);
    return wxString(characters, length);
}
#endif

wxString StatusText(Status status)
{
    switch(status)
    {
        case Status::Unavailable: return "Keyboard lighting requires a build with HIDAPI.";
        case Status::Disabled: return "Keyboard control is off.";
        case Status::Connecting: return "Connecting to the K95 RGB...";
        case Status::Missing: return "Waiting for a Corsair K95 RGB (18 G-keys).";
        case Status::OpenFailed: return "The K95 RGB could not be opened. Retrying...";
        case Status::WriteFailed: return "Lighting reports could not be sent. Retrying...";
        case Status::Active: return "Sending lighting to the Corsair K95 RGB.";
        case Status::InUse: return "Another WindowsHelper instance controls the K95 RGB lighting.";
    }
    return {};
}
}

CorsairLightingPanel::CorsairLightingPanel(wxWindow* parent, Controller& controller,
    MacroSettings& macros, std::function<void()> macrosChanged)
    : wxPanel(parent, wxID_ANY), m_controller(controller), m_macros(macros),
      m_macrosChanged(std::move(macrosChanged))
{
    const int spacing = FromDIP(10);
    auto* root = new wxBoxSizer(wxVERTICAL);

    m_enabled = new wxCheckBox(this, wxID_ANY, "Control keyboard lighting");
    m_startOnLaunch = new wxCheckBox(this, wxID_ANY, "Start selected effect on launch");
    auto* switches = new wxBoxSizer(wxHORIZONTAL);
    switches->Add(m_enabled, 0, wxRIGHT, 2 * spacing);
    switches->Add(m_startOnLaunch);
    root->Add(switches, 0, wxBOTTOM, spacing);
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
    for(const char* name : { "Rainbow", "Color wave", "Breathing", "Sparkle", "Solid", "Static rainbow" })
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
    m_layout = new wxChoice(boxWindow, wxID_ANY);
    for(const char* name : { "ANSI", "ISO", "JIS" })
        m_layout->Append(name);
    add("Keyboard layout", m_layout);
    box->Add(grid, 1, wxEXPAND | wxALL, spacing);
    root->Add(box, 0, wxEXPAND | wxBOTTOM, spacing);

    auto* previewBox = new wxStaticBoxSizer(wxVERTICAL, this, "Keyboard preview");
    m_preview = new wxPanel(previewBox->GetStaticBox());
    m_preview->SetMinSize(FromDIP(wxSize(240, 130)));
    m_preview->SetBackgroundStyle(wxBG_STYLE_PAINT);
    m_preview->Bind(wxEVT_PAINT, [this](wxPaintEvent&) { PaintPreview(); });
    m_preview->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& event) { EditKey(event.GetPosition()); });
    m_preview->Bind(wxEVT_SIZE, [this](wxSizeEvent& event)
    {
        m_preview->Refresh(false);
        event.Skip();
    });
    previewBox->Add(m_preview, 1, wxEXPAND | wxALL, spacing);
    previewBox->Add(new wxStaticText(previewBox->GetStaticBox(), wxID_ANY,
        "Click a key in Solid or Static rainbow to set its color. Click G1-G18 to edit a macro."),
        0, wxLEFT | wxRIGHT | wxBOTTOM, spacing);
    root->Add(previewBox, 1, wxEXPAND | wxBOTTOM, spacing);
    root->Add(new wxStaticText(this, wxID_ANY, "Use Save everything to keep these settings for the next launch."));

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(root, 1, wxEXPAND | wxALL, spacing);
    SetSizer(outer);

    m_enabled->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ApplyControls(); });
    m_startOnLaunch->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { ApplyControls(); });
    m_effect->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyControls(); });
    m_direction->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyControls(); });
    m_layout->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { ApplyControls(); });
    m_first->Bind(wxEVT_COLOURPICKER_CHANGED, [this](wxColourPickerEvent&) { ApplyControls(); });
    m_second->Bind(wxEVT_COLOURPICKER_CHANGED, [this](wxColourPickerEvent&) { ApplyControls(); });
    UpdateControls(m_controller.GetOptions());
    UpdateKeyLabels();
    UpdateStatus();
}

void CorsairLightingPanel::ApplyControls()
{
    auto options = m_controller.GetOptions();
    options.enabled = m_enabled->GetValue();
    options.startOnLaunch = m_startOnLaunch->GetValue();
    options.effect = static_cast<Effect>(m_effect->GetSelection());
    options.direction = static_cast<Direction>(m_direction->GetSelection());
    options.layout = static_cast<corsair_lighting::Layout>(m_layout->GetSelection());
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
    m_startOnLaunch->SetValue(options.startOnLaunch);
    m_effect->SetSelection(static_cast<int>(options.effect));
    m_direction->SetSelection(static_cast<int>(options.direction));
    m_layout->SetSelection(static_cast<int>(options.layout));
    m_speed->SetValue(options.speed);
    m_width->SetValue(options.width);
    m_brightness->SetValue(options.brightness);
    m_saturation->SetValue(options.saturation);
    m_density->SetValue(options.density);
    m_first->SetColour(ToWxColour(options.first));
    m_second->SetColour(ToWxColour(options.second));

    const bool rainbow = options.effect == Effect::Rainbow || options.effect == Effect::StaticRainbow;
    const bool spatial = rainbow || options.effect == Effect::ColorWave;
    const bool available = m_controller.GetStatus() != Status::Unavailable;
    m_enabled->Enable(available);
    m_startOnLaunch->Enable(available);
    m_direction->Enable(spatial);
    m_width->Enable(spatial);
    m_speed->Enable(!IsStatic(options.effect));
    m_saturation->Enable(rainbow);
    m_density->Enable(options.effect == Effect::Sparkle);
    m_first->Enable(!rainbow);
    m_second->Enable(!rainbow && options.effect != Effect::Solid);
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
    const bool labelsChanged = UpdateKeyLabels();
    if(changed || labelsChanged || !IsStatic(options.effect))
        m_preview->Refresh(false);
}

bool CorsairLightingPanel::UpdateKeyLabels()
{
#ifdef _WIN32
    const auto layout = GetKeyboardLayout(0);
    const auto inputLayout = reinterpret_cast<std::uintptr_t>(layout);
#else
    constexpr std::uintptr_t inputLayout = 0;
#endif
    if(m_inputLayout == inputLayout)
        return false;
    m_inputLayout = inputLayout;

    for(const auto& key : K95Keys())
    {
        auto& text = m_keyLabels[key.led];
#ifdef _WIN32
        text = CharacterLabel(key.led, layout);
        if(!text.empty())
            continue;
#endif
        const auto label = KeyLabel(key.led);
        text = wxString::FromUTF8(label.data(), label.size());
    }
    return true;
}

void CorsairLightingPanel::PaintPreview()
{
    wxAutoBufferedPaintDC dc(m_preview);
    dc.SetBackground(wxBrush(wxColour(27, 30, 37)));
    dc.Clear();
    dc.SetPen(wxPen(wxColour(53, 57, 66)));

    const auto geometry = Geometry(*m_preview);
    if(geometry.scale < 2.0)
        return;

    const int fontSize = std::clamp(static_cast<int>(std::lround(geometry.scale * 0.33)),
        m_preview->FromDIP(8), m_preview->FromDIP(14));
    const wxFont keyFont(wxFontInfo(wxSize(0, fontSize)));
    const wxFont smallerFont(wxFontInfo(wxSize(0, fontSize - m_preview->FromDIP(2))));
    dc.SetFont(keyFont);
    const auto frame = m_controller.RenderPreview();
    for(const auto& definition : K95Keys())
    {
        const auto key = PreviewKey(definition, m_options.layout);
        if(!key)
            continue;
        const auto color = frame[key->led];
        const auto bounds = geometry.Bounds(*key);
        dc.SetBrush(wxBrush(ToWxColour(color)));
        dc.DrawRoundedRectangle(bounds, geometry.scale * 0.14);
        const auto& label = m_keyLabels[key->led];
        const auto text = label.StartsWith("Num ") ? label.Mid(4) : label;
        auto textSize = dc.GetTextExtent(text);
        const bool useSmallerFont = textSize.x + 2 > bounds.width || textSize.y > bounds.height;
        if(useSmallerFont)
        {
            dc.SetFont(smallerFont);
            textSize = dc.GetTextExtent(text);
        }
        if(textSize.x + 2 <= bounds.width && textSize.y <= bounds.height)
        {
            dc.SetTextForeground(3 * color.r + 6 * color.g + color.b > 1400 ? *wxBLACK : *wxWHITE);
            dc.DrawText(text, bounds.x + (bounds.width - textSize.x) / 2,
                bounds.y + (bounds.height - textSize.y) / 2);
        }
        if(useSmallerFont)
            dc.SetFont(keyFont);
    }
}

void CorsairLightingPanel::EditKey(const wxPoint& position)
{
    const auto geometry = Geometry(*m_preview);
    if(geometry.scale < 2.0)
        return;
    auto options = m_controller.GetOptions();
    for(const auto& definition : K95Keys())
    {
        const auto key = PreviewKey(definition, options.layout);
        if(!key || !geometry.Bounds(*key).Contains(position))
            continue;
        const bool custom = IsStatic(options.effect);
        const bool macro = IsMacroKey(key->led);
        if(!custom && !macro)
            return;
        const auto overrideColor = options.keyColors[key->led];
        std::optional<Rgb> effectColor;
        if(custom)
        {
            auto base = options;
            base.keyColors[key->led].reset();
            base.brightness = 100;
            effectColor = Render(base, 0.0)[key->led];
        }
        const auto displayName = m_keyLabels[key->led].ToStdString(wxConvUTF8);
        KeyboardKeyDialog dialog(this, std::string(KeyLabel(key->led)), macro ? &m_macros : nullptr,
            effectColor, overrideColor, displayName);
        if(dialog.ShowModal() == wxID_OK)
        {
            if(custom)
            {
                options = m_controller.GetOptions();
                options.keyColors[key->led] = dialog.ColorOverride();
                m_controller.SetOptions(options);
                m_options = options;
                m_preview->Refresh(false);
            }
            if(dialog.MacroSaved())
                m_macrosChanged();
        }
        return;
    }
}
