#include "pch.hpp"

#include "ModbusDialogs.hpp"
#include "ModbusMasterPanel.hpp"
#include "MainFrameAccess.hpp"

ModbusDataEditDialog::ModbusDataEditDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "Modbus Style editor", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    wxSizer* const sizerTop = new wxBoxSizer(wxVERTICAL);

    wxSizer* const sizerMsgs = new wxStaticBoxSizer(wxVERTICAL, this, "&CAN style properties");
    {
        m_useCustomColor = new wxCheckBox(this, wxID_ANY, "Use custom color?");
        sizerMsgs->Add(m_useCustomColor);

        sizerMsgs->Add(new wxStaticText(this, wxID_ANY, "&Color:"));
        m_color = new wxColourPickerCtrl(this, wxID_ANY);
        sizerMsgs->Add(m_color);
    }

    {
        m_useCustomBackgroundColor = new wxCheckBox(this, wxID_ANY, "Use custom background color?");
        sizerMsgs->Add(m_useCustomBackgroundColor);

        sizerMsgs->Add(new wxStaticText(this, wxID_ANY, "&Background color:"));
        m_backgroundColor = new wxColourPickerCtrl(this, wxID_ANY);
        sizerMsgs->Add(m_backgroundColor);
    }

    {
        sizerMsgs->Add(new wxStaticText(this, wxID_ANY, "&Bold?"));
        m_isBold = new wxCheckBox(this, wxID_ANY, "");
        sizerMsgs->Add(m_isBold);
    }

    {
        sizerMsgs->Add(new wxStaticText(this, wxID_ANY, "&Font Type:"));
        m_fontFace = new wxFontPickerCtrl(this, wxID_ANY);
        sizerMsgs->Add(m_fontFace);
    }

    {
        sizerMsgs->Add(new wxStaticText(this, wxID_ANY, "&Scale:"));
        m_scale = new wxSpinCtrlDouble(this, wxID_ANY, "0.0", wxDefaultPosition, wxDefaultSize, 16384, 0.0, 10.0, 1.0, 0.2);
        sizerMsgs->Add(m_scale);
    }

    m_floatPrecisionLabel = new wxStaticText(this, wxID_ANY, "Floating-point precision:");
    m_floatPrecision = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition,
        wxDefaultSize, wxSP_ARROW_KEYS, 0, 9, 3);
    sizerMsgs->Add(m_floatPrecisionLabel);
    sizerMsgs->Add(m_floatPrecision);

    sizerTop->Add(sizerMsgs, wxSizerFlags(1).Expand().Border());

    // finally buttons to show the resulting message box and close this dialog
    sizerTop->Add(CreateStdDialogButtonSizer(wxAPPLY | wxCLOSE), wxSizerFlags().Right().Border()); /* wxOK */

    SetSizerAndFit(sizerTop);
    CentreOnScreen();
}

void ModbusDataEditDialog::ShowDialog(std::optional<uint32_t> color, std::optional<uint32_t> bg_color,
    bool is_bold, const wxString& font_face, float scale, ModbusBitfieldType type, uint8_t float_precision)
{
    uint32_t color_rgb = color.has_value() ? *color : 0xFFFFFF;
    uint32_t bg_color_rgb = bg_color.has_value() ? *bg_color : 0xFFFFFF;

    m_useCustomColor->SetValue(color.has_value());
    m_color->SetColour(RGB_TO_WXCOLOR(color_rgb));
    m_backgroundColor->SetColour(RGB_TO_WXCOLOR(bg_color_rgb));
    m_useCustomBackgroundColor->SetValue(bg_color.has_value());
    m_isBold->SetValue(is_bold);

    if (!font_face.empty())
    {
        wxFont f;
        f.SetFaceName(font_face);
        m_fontFace->SetSelectedFont(f);
    }
    m_scale->SetValue(static_cast<double>(scale));
    const bool floating_point = type == MBT_FLOAT || type == MBT_DOUBLE;
    m_floatPrecisionLabel->Show(floating_point);
    m_floatPrecision->Show(floating_point);
    m_floatPrecision->SetValue(float_precision);
    Layout();
    Fit();

    m_IsApplyClicked = false;
    ShowModal();
    DBG("isapply: %d", IsApplyClicked());
}

std::optional<uint32_t> ModbusDataEditDialog::GetTextColor()
{
    std::optional<uint32_t> ret;
    if (m_useCustomColor->IsChecked())
    {
        uint32_t color = m_color->GetColour().GetRGB();
        ret = WXCOLOR_TO_RGB(color);
    }
    return ret;
}

std::optional<uint32_t> ModbusDataEditDialog::GetBgColor()
{
    std::optional<uint32_t> ret;
    if (m_useCustomBackgroundColor->IsChecked())
    {
        uint32_t color = m_backgroundColor->GetColour().GetRGB();
        ret = WXCOLOR_TO_RGB(color);
    }
    return ret;
}

void ModbusDataEditDialog::OnApply(wxCommandEvent& WXUNUSED(event))
{
    Close();
    m_IsApplyClicked = true;
}

ModbusConditionalColorsDialog::ModbusConditionalColorsDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "Conditional colors", wxDefaultPosition, wxDefaultSize,
        wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    auto* root = new wxBoxSizer(wxVERTICAL);
    for(size_t index = 0; index < m_controls.size(); ++index)
        CreateRuleControls(root, index);
    root->Add(CreateStdDialogButtonSizer(wxAPPLY | wxCLOSE), 0, wxALIGN_RIGHT | wxALL, 8);
    SetSizerAndFit(root);
}

void ModbusConditionalColorsDialog::CreateRuleControls(wxSizer* parent, size_t index)
{
    auto* box = new wxStaticBoxSizer(wxVERTICAL, this, wxString::Format("Rule %zu", index + 1));
    const wxArrayString comparisons{ "Not used", "Equal to", "Greater than", "Less than",
        "Greater than or equal", "Less than or equal" };
    auto& controls = m_controls[index];
    controls.comparison = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, comparisons);
    controls.value = new wxSpinCtrlDouble(this, wxID_ANY, "0", wxDefaultPosition, wxDefaultSize,
        wxSP_ARROW_KEYS, -1.0e12, 1.0e12, 0, 0.1);
    controls.useColor = new wxCheckBox(this, wxID_ANY, "Text color");
    controls.color = new wxColourPickerCtrl(this, wxID_ANY);
    controls.useBackgroundColor = new wxCheckBox(this, wxID_ANY, "Background color");
    controls.backgroundColor = new wxColourPickerCtrl(this, wxID_ANY);
    box->Add(controls.comparison, 0, wxEXPAND | wxALL, 3);
    box->Add(controls.value, 0, wxEXPAND | wxALL, 3);
    auto* colors = new wxBoxSizer(wxHORIZONTAL);
    colors->Add(controls.useColor, 0, wxALIGN_CENTER_VERTICAL | wxALL, 3);
    colors->Add(controls.color, 0, wxALL, 3);
    colors->Add(controls.useBackgroundColor, 0, wxALIGN_CENTER_VERTICAL | wxALL, 3);
    colors->Add(controls.backgroundColor, 0, wxALL, 3);
    box->Add(colors);
    parent->Add(box, 0, wxEXPAND | wxALL, 5);
}

void ModbusConditionalColorsDialog::ShowDialog(const std::array<ModbusConditionalColorRule, 2>& rules)
{
    m_rules = rules;
    for(size_t index = 0; index < rules.size(); ++index)
    {
        const auto& rule = rules[index];
        auto& controls = m_controls[index];
        controls.comparison->SetSelection(ComparisonToChoice(rule.comparison));
        controls.value->SetValue(rule.value);
        controls.useColor->SetValue(rule.color.has_value());
        controls.color->SetColour(RGB_TO_WXCOLOR(rule.color.value_or(0)));
        controls.useBackgroundColor->SetValue(rule.background_color.has_value());
        controls.backgroundColor->SetColour(RGB_TO_WXCOLOR(rule.background_color.value_or(0xFFFFFF)));
    }
    m_IsApplyClicked = false;
    ShowModal();
}

void ModbusConditionalColorsDialog::OnApply(wxCommandEvent&)
{
    for(size_t index = 0; index < m_rules.size(); ++index)
    {
        auto& rule = m_rules[index];
        const auto& controls = m_controls[index];
        rule.comparison = ChoiceToComparison(controls.comparison->GetSelection());
        rule.value = controls.value->GetValue();
        rule.color = controls.useColor->GetValue()
            ? std::optional<uint32_t>(WXCOLOR_TO_RGB(controls.color->GetColour().GetRGB())) : std::nullopt;
        rule.background_color = controls.useBackgroundColor->GetValue()
            ? std::optional<uint32_t>(WXCOLOR_TO_RGB(controls.backgroundColor->GetColour().GetRGB())) : std::nullopt;
    }
    m_IsApplyClicked = true;
    Close();
}

ModbusScalingDialog::ModbusScalingDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "Value scaling", wxDefaultPosition, wxDefaultSize,
        wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    auto* root = new wxBoxSizer(wxVERTICAL);
    m_enable = new wxCheckBox(this, wxID_ANY, "Enable linear scaling");
    root->Add(m_enable, 0, wxALL, 5);
    auto make_value = [&](const wxString& label, wxSpinCtrlDouble*& control)
    {
        root->Add(new wxStaticText(this, wxID_ANY, label), 0, wxLEFT | wxRIGHT | wxTOP, 5);
        control = new wxSpinCtrlDouble(this, wxID_ANY, "0", wxDefaultPosition, wxDefaultSize,
            wxSP_ARROW_KEYS, -1.0e12, 1.0e12, 0, 0.1);
        control->SetDigits(6);
        root->Add(control, 0, wxEXPAND | wxALL, 5);
    };
    make_value("Raw X1", m_x1); make_value("Display Y1", m_y1);
    make_value("Raw X2", m_x2); make_value("Display Y2", m_y2);
    root->Add(new wxStaticText(this, wxID_ANY, "Display precision"), 0, wxLEFT | wxRIGHT | wxTOP, 5);
    m_precision = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
        wxSP_ARROW_KEYS, 0, 9, 2);
    root->Add(m_precision, 0, wxEXPAND | wxALL, 5);
    m_notice = new wxStaticText(this, wxID_ANY, "Scaling is available for decimal 16/32-bit integer registers.");
    root->Add(m_notice, 0, wxALL, 5);
    m_enable->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { UpdateEnableState(); });
    root->Add(CreateStdDialogButtonSizer(wxAPPLY | wxCLOSE), 0, wxALIGN_RIGHT | wxALL, 8);
    SetSizerAndFit(root);
}

void ModbusScalingDialog::UpdateEnableState()
{
    const bool allowed = IsModbusScalingSupported(m_type) && m_format == MVF_DEC;
    m_enable->Enable(allowed);
    const bool enabled = allowed && m_enable->GetValue();
    const std::array<wxWindow*, 5> controls = { m_x1, m_y1, m_x2, m_y2, m_precision };
    for(wxWindow* control : controls)
        control->Enable(enabled);
    m_notice->Show(!allowed);
    Layout();
}

void ModbusScalingDialog::ShowDialog(const ModbusValueScaling& scaling, ModbusBitfieldType type,
    ModbusValueFormat format)
{
    m_scaling = scaling;
    m_type = type;
    m_format = format;
    m_enable->SetValue(scaling.enabled);
    m_x1->SetValue(scaling.x1); m_y1->SetValue(scaling.y1);
    m_x2->SetValue(scaling.x2); m_y2->SetValue(scaling.y2);
    m_precision->SetValue(scaling.precision);
    m_IsApplyClicked = false;
    UpdateEnableState();
    ShowModal();
}

void ModbusScalingDialog::OnApply(wxCommandEvent&)
{
    if(m_enable->GetValue() && std::abs(m_x1->GetValue() - m_x2->GetValue()) < 0.000001)
    {
        wxMessageBox("X1 and X2 must be different.", "Invalid scaling", wxOK | wxICON_ERROR, this);
        return;
    }
    m_scaling.enabled = m_enable->GetValue() && IsModbusScalingSupported(m_type) && m_format == MVF_DEC;
    m_scaling.x1 = m_x1->GetValue(); m_scaling.y1 = m_y1->GetValue();
    m_scaling.x2 = m_x2->GetValue(); m_scaling.y2 = m_y2->GetValue();
    m_scaling.precision = static_cast<uint8_t>(m_precision->GetValue());
    m_IsApplyClicked = true;
    Close();
}

ModbusBitEditorDialog::ModbusBitEditorDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "Bit editor", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    sizerTop = new wxBoxSizer(wxVERTICAL);
    sizerMsgs = new wxStaticBoxSizer(wxVERTICAL, this, "&Bit editor");

    wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);

    m_IsDecimal = new wxRadioButton(this, wxID_ANY, "Decimal");
    m_IsDecimal->Bind(wxEVT_RADIOBUTTON, &ModbusBitEditorDialog::OnRadioButtonClicked, this);
    h_sizer->Add(m_IsDecimal);
    m_IsHex = new wxRadioButton(this, wxID_ANY, "Hex");
    m_IsHex->Bind(wxEVT_RADIOBUTTON, &ModbusBitEditorDialog::OnRadioButtonClicked, this);
    h_sizer->Add(m_IsHex);
    m_IsBinary = new wxRadioButton(this, wxID_ANY, "Binary");
    m_IsBinary->Bind(wxEVT_RADIOBUTTON, &ModbusBitEditorDialog::OnRadioButtonClicked, this);
    h_sizer->Add(m_IsBinary);

    sizerMsgs->Add(h_sizer);
    sizerMsgs->AddSpacer(20);

    for (int i = 0; i != MAX_BITEDITOR_FIELDS; i++)
    {
        m_InputLabel[i] = new wxStaticText(this, wxID_ANY, "_");
        sizerMsgs->Add(m_InputLabel[i], 1, wxLEFT | wxEXPAND, 0);
        m_Input[i] = new wxTextCtrl(this, wxID_ANY, "_", wxDefaultPosition, wxSize(250, 25), 0);
        sizerMsgs->Add(m_Input[i], 1, wxLEFT | wxEXPAND, 0);
    }

    sizerTop->Add(sizerMsgs, wxSizerFlags(1).Expand().Border());

    // finally buttons to show the resulting message box and close this dialog
    sizerTop->Add(CreateStdDialogButtonSizer(wxAPPLY | wxCLOSE | wxOK), wxSizerFlags().Right().Border()); /* wxOK */

    sizerTop->SetMinSize(wxSize(200, 200));
    SetAutoLayout(true);
    SetSizer(sizerTop);
    sizerTop->Fit(this);
    //sizerTop->SetSizeHints(this);
    CentreOnScreen();
}

void ModbusBitEditorDialog::ShowDialog(ModbusBitfieldInfo& values)
{
    if (values.size() > MAX_BITEDITOR_FIELDS)
    {
        values.resize(MAX_BITEDITOR_FIELDS);
        //LOG(LogLevel::Warning, "Too much bitfields used for can frame mapping. FrameID: {:X}, Used: {}, Maximum supported: {}", frame_id, values.size(), MAX_BITEDITOR_FIELDS);
    }

    m_Id = 0;
    m_DataFormat = 0;
    m_BitfieldInfo = values;

    for (const auto& [label, value, frame] : values)
    {
        m_InputLabel[m_Id]->SetLabelText(label);

        m_InputLabel[m_Id]->SetForegroundColour(RGB_TO_WXCOLOR(frame->m_color));  /* input for red: 0x00FF0000, excepted input for wxColor 0x0000FF */
        m_InputLabel[m_Id]->SetBackgroundColour(RGB_TO_WXCOLOR(frame->m_bg_color));

        wxFont font;
        font.SetWeight(frame->m_is_bold ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL);
        font.Scale(1.0f);  /* Scale has to be set to default first */
        m_InputLabel[m_Id]->SetFont(font);
        font.Scale(frame->m_scale);
        font.SetFaceName("Segoe UI");
        m_InputLabel[m_Id]->SetFont(font);

        m_InputLabel[m_Id]->Show();
        m_InputLabel[m_Id]->SetToolTip(frame->m_Description);
        m_Input[m_Id]->SetValue(value);
        m_Input[m_Id]->Show();
        m_Id++;
    }

    for (int i = m_Id; i != MAX_BITEDITOR_FIELDS; i++)
    {
        m_InputLabel[i]->Hide();
        m_InputLabel[i]->SetToolTip("");
        m_Input[i]->Hide();
    }

    SetTitle(wxString::Format("Bit editor"));
    bit_sel = BitSelection::Decimal;
    m_IsDecimal->SetValue(true);
    m_IsHex->SetValue(false);
    m_IsBinary->SetValue(false);

    sizerTop->Layout();
    sizerTop->Fit(this);

    m_ClickType = ClickType::None;
    int ret = ShowModal();
    DBG("ShowModal ret: %d\n", ret);
}

std::vector<std::string> ModbusBitEditorDialog::GetOutput()
{
    std::vector<std::string> ret;
    for (int i = 0; i != m_Id; i++)
    {
        std::string input_ret = m_Input[i]->GetValue().ToStdString();
        switch (bit_sel)
        {
        case BitSelection::Hex:
        {
            try
            {
                input_ret = std::to_string(std::stoll(input_ret, nullptr, 16));
            }
            catch (...)
            {
                LOG(LogLevel::Error, "Exception with std::stoll, str: {}", input_ret);
            }
            break;
        }
        case BitSelection::Binary:
        {
            try
            {
                input_ret = std::to_string(std::stoll(input_ret, nullptr, 2));
            }
            catch (...)
            {
                LOG(LogLevel::Error, "Exception with std::to_string, str: {}", input_ret);
            }
            break;
        }
        }

        DBG("input_ret: %s\n", input_ret.c_str());
        ret.push_back(input_ret);
    }
    return ret;
}

void ModbusBitEditorDialog::OnApply(wxCommandEvent& WXUNUSED(event))
{
    DBG("OnApply %d\n", (int)m_ClickType)
        EndModal(wxID_APPLY);
    //Close();
    m_ClickType = ClickType::Apply;
}

void ModbusBitEditorDialog::OnOk(wxCommandEvent& event)
{
    DBG("OnOK %d\n", (int)m_ClickType);
    if (m_ClickType == ClickType::Close)
        return;
    EndModal(wxID_OK);
    //Close();
    m_ClickType = ClickType::Ok;
    event.Skip();
}

void ModbusBitEditorDialog::OnCancel(wxCommandEvent& WXUNUSED(event))
{
    DBG("OnCancel %d\n", (int)m_ClickType);
    EndModal(wxID_CLOSE);
    m_ClickType = ClickType::Close;
    //Close();
}

void ModbusBitEditorDialog::OnClose(wxCloseEvent& event)
{
    DBG("OnClose %d\n", (int)m_ClickType);
    m_ClickType = ClickType::Close;
    EndModal(wxID_CLOSE);
}

void ModbusBitEditorDialog::OnRadioButtonClicked(wxCommandEvent& event)
{
    if (event.GetEventObject() == dynamic_cast<wxObject*>(m_IsDecimal))
    {
        uint8_t cnt = 0;
        for (const auto& [label, value, frame] : m_BitfieldInfo)
        {
            m_Input[cnt]->SetValue(value);
            if (++cnt > m_Id)
                break;
        }
        bit_sel = BitSelection::Decimal;
    }
    else if (event.GetEventObject() == dynamic_cast<wxObject*>(m_IsHex))
    {
        uint8_t cnt = 0;
        for (const auto& [label, value, frame] : m_BitfieldInfo)
        {
            if (utils::is_number(value))
            {
                uint64_t decimal_val = std::stoll(value);
                std::string hex_str = std::format("{:X}", decimal_val);  /* std::to_chars gives lower case letters, I don't like it :/ */

                m_Input[cnt]->SetValue(hex_str);
                if (++cnt > m_Id)
                    break;
            }
        }
        bit_sel = BitSelection::Hex;
    }
    else if (event.GetEventObject() == dynamic_cast<wxObject*>(m_IsBinary))
    {
        uint8_t cnt = 0;
        for (const auto& [label, value, frame] : m_BitfieldInfo)
        {
            if (utils::is_number(value))
            {
                uint64_t decimal_val = std::stoll(value);
                std::string hex_str = std::format("{:b}", decimal_val);

                m_Input[cnt]->SetValue(hex_str);
                if (++cnt > m_Id)
                    break;
            }
        }
        bit_sel = BitSelection::Binary;
    }
}
