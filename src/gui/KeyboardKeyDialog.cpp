#include "pch.hpp"
#include "KeyboardKeyDialog.hpp"

#include <wx/clrpicker.h>
#include <wx/listbox.h>

namespace
{
wxString Display(std::string_view value)
{
    if(value.empty())
        return {};
    auto text = wxString::FromUTF8(value.data(), value.size());
    return text.empty() ? wxString(value.data(), wxConvLocal, value.size()) : text;
}

std::string ToUtf8(const wxString& text)
{
    const auto buffer = text.utf8_str();
    return buffer ? std::string(buffer.data(), buffer.length()) : std::string{};
}

wxString ActionLabel(const MacroActionEdit& action)
{
    const auto token = macro_keywords::kAll[action.keyword].token;
    return Display(token.substr(0, token.size() - 1)) + "   " + Display(action.argument);
}
}

KeyboardKeyDialog::KeyboardKeyDialog(wxWindow* parent, const std::string& key, MacroSettings* macros,
    std::optional<corsair_lighting::Rgb> effectColor, std::optional<corsair_lighting::Rgb> overrideColor,
    std::string_view displayName)
    : wxDialog(parent, wxID_ANY, Display(displayName.empty() ? std::string_view(key) : displayName) +
        (macros ? " settings" : " lighting"),
        wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      m_key(key), m_macros(macros)
{
    auto* root = new wxBoxSizer(wxVERTICAL);
    const int spacing = FromDIP(12);
    if(effectColor)
    {
        auto* box = new wxStaticBoxSizer(wxHORIZONTAL, this, "Lighting");
        auto* panel = box->GetStaticBox();
        m_customColor = new wxCheckBox(panel, wxID_ANY, "Override the effect color");
        m_customColor->SetValue(overrideColor.has_value());
        const auto initial = overrideColor.value_or(*effectColor);
        m_color = new wxColourPickerCtrl(panel, wxID_ANY, wxColour(initial.r, initial.g, initial.b),
            wxDefaultPosition, wxDefaultSize, wxCLRP_DEFAULT_STYLE | wxCLRP_SHOW_LABEL);
        m_color->Enable(overrideColor.has_value());
        m_customColor->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { m_color->Enable(m_customColor->GetValue()); });
        box->Add(m_customColor, 1, wxALIGN_CENTER_VERTICAL | wxALL, spacing);
        box->Add(m_color, 0, wxALIGN_CENTER_VERTICAL | wxALL, spacing);
        root->Add(box, 0, wxEXPAND | wxALL, spacing);
    }

    if(m_macros)
        BuildMacroEditor(*root);

    root->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, spacing);
    SetSizerAndFit(root);
    Bind(wxEVT_BUTTON, &KeyboardKeyDialog::Save, this, wxID_OK);
    if(auto* save = FindWindow(wxID_OK))
        save->SetLabel("Save");
    CentreOnParent();
}

void KeyboardKeyDialog::BuildMacroEditor(wxSizer& root)
{
    const int spacing = FromDIP(8);
    auto* box = new wxStaticBoxSizer(wxVERTICAL, this, "Macro");
    auto* parent = box->GetStaticBox();
    auto* profiles = new wxBoxSizer(wxHORIZONTAL);
    profiles->Add(new wxStaticText(parent, wxID_ANY, "Profile"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, spacing);
    m_profile = new wxChoice(parent, wxID_ANY);
    m_profile->SetName("Macro profile");
    const auto names = m_macros->ProfileNames();
    for(std::size_t profile = 0; profile < names.size(); ++profile)
        m_profile->Append(profile == 0 ? wxString("Global") : Display(names[profile]));
    if(!names.empty())
        m_profile->SetSelection(0);
    profiles->Add(m_profile, 1, wxEXPAND);
    box->Add(profiles, 0, wxEXPAND | wxALL, spacing);
    m_profileStatus = new wxStaticText(parent, wxID_ANY, wxEmptyString);
    box->Add(m_profileStatus, 0, wxEXPAND | wxLEFT | wxRIGHT, spacing);

    auto* fields = new wxPanel(parent);
    m_macroFields = fields;
    auto* editor = new wxBoxSizer(wxVERTICAL);
    auto* nameRow = new wxBoxSizer(wxHORIZONTAL);
    nameRow->Add(new wxStaticText(fields, wxID_ANY, "Macro name"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, spacing);
    m_name = new wxTextCtrl(fields, wxID_ANY);
    m_name->SetName("Macro name");
    nameRow->Add(m_name, 1, wxEXPAND);
    editor->Add(nameRow, 0, wxEXPAND | wxBOTTOM, spacing);

    m_actions = new wxListBox(fields, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(505, 130)));
    editor->Add(m_actions, 1, wxEXPAND | wxBOTTOM, spacing);
    auto* commands = new wxBoxSizer(wxHORIZONTAL);
    const auto button = [&](const wxString& label, auto handler)
    {
        auto* control = new wxButton(fields, wxID_ANY, label);
        control->Bind(wxEVT_BUTTON, handler);
        commands->Add(control, 0, wxRIGHT, spacing);
        return control;
    };
    button("Add action", [this](wxCommandEvent&)
    {
        m_macroDirty = true;
        m_edit.actions.push_back({ 1, {} });
        ShowActions(static_cast<int>(m_edit.actions.size() - 1));
        m_argument->SetFocus();
    });
    m_remove = button("Remove", [this](wxCommandEvent&)
    {
        const int selected = m_actions->GetSelection();
        if(selected == wxNOT_FOUND)
            return;
        m_edit.actions.erase(m_edit.actions.begin() + selected);
        m_macroDirty = true;
        ShowActions(std::min(selected, static_cast<int>(m_edit.actions.size()) - 1));
    });
    m_up = button("Move up", [this](wxCommandEvent&) { MoveAction(-1); });
    m_down = button("Move down", [this](wxCommandEvent&) { MoveAction(1); });
    editor->Add(commands, 0, wxBOTTOM, spacing);

    auto* actionRow = new wxBoxSizer(wxHORIZONTAL);
    m_type = new wxChoice(fields, wxID_ANY);
    m_type->SetName("Action type");
    for(std::size_t i = 1; i < macro_keywords::kAll.size(); ++i)
    {
        const auto token = macro_keywords::kAll[i].token;
        m_type->Append(Display(token.substr(0, token.size() - 1)));
    }
    m_argument = new wxTextCtrl(fields, wxID_ANY);
    m_argument->SetName("Action value");
    actionRow->Add(m_type, 0, wxRIGHT, spacing);
    actionRow->Add(m_argument, 1, wxEXPAND);
    editor->Add(actionRow, 0, wxEXPAND | wxBOTTOM, spacing);
    m_help = new wxStaticText(fields, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(505, 40)));
    editor->Add(m_help, 0, wxEXPAND);
    fields->SetSizer(editor);
    box->Add(fields, 1, wxEXPAND | wxALL, spacing);
    root.Add(box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, spacing);

    m_profile->Bind(wxEVT_CHOICE, [this](wxCommandEvent&)
    {
        if(m_macroDirty && wxMessageBox("Discard edits to the current macro profile?", "Switch profile",
            wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
        {
            m_profile->SetSelection(m_profileIndex);
            return;
        }
        m_profileIndex = m_profile->GetSelection();
        LoadProfile();
    });
    m_name->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { m_macroDirty = true; });
    m_actions->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { ShowAction(); });
    m_type->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { EditAction(); });
    m_argument->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { EditAction(); });
    LoadProfile();
}

void KeyboardKeyDialog::LoadProfile()
{
    m_edit = m_macros->Binding(static_cast<std::size_t>(m_profileIndex), m_key);
    m_macroDirty = false;
    m_name->ChangeValue(Display(m_edit.name));
    m_profileStatus->SetLabel(m_edit.alarm ? "This key is assigned to an alarm." :
        "Actions run in list order. Remove all actions to clear the binding.");
    m_macroFields->Enable(!m_edit.alarm && m_profile->GetCount() > 0);
    ShowActions(m_edit.actions.empty() ? wxNOT_FOUND : 0);
}

void KeyboardKeyDialog::ShowActions(int selection)
{
    m_actions->Clear();
    for(const auto& action : m_edit.actions)
        m_actions->Append(ActionLabel(action));
    m_actions->SetSelection(selection);
    ShowAction();
}

void KeyboardKeyDialog::ShowAction()
{
    const int selected = m_actions->GetSelection();
    const bool hasAction = selected != wxNOT_FOUND;
    m_type->Enable(hasAction);
    m_argument->Enable(hasAction);
    m_remove->Enable(hasAction);
    m_up->Enable(selected > 0);
    m_down->Enable(hasAction && selected + 1 < static_cast<int>(m_edit.actions.size()));
    m_type->SetSelection(hasAction ? static_cast<int>(m_edit.actions[selected].keyword) - 1 : wxNOT_FOUND);
    m_argument->ChangeValue(hasAction ? Display(m_edit.actions[selected].argument) : wxString{});
    m_help->SetLabel(hasAction ? Display(macro_keywords::kAll[m_edit.actions[selected].keyword].help) : wxString{});
    m_help->Wrap(FromDIP(505));
}

void KeyboardKeyDialog::EditAction()
{
    const int selected = m_actions->GetSelection();
    const int type = m_type->GetSelection();
    if(selected == wxNOT_FOUND || type == wxNOT_FOUND)
        return;
    auto& action = m_edit.actions[selected];
    action = { static_cast<std::size_t>(type + 1), ToUtf8(m_argument->GetValue()) };
    m_actions->SetString(static_cast<unsigned int>(selected), ActionLabel(action));
    m_actions->SetSelection(selected);
    m_help->SetLabel(Display(macro_keywords::kAll[action.keyword].help));
    m_help->Wrap(FromDIP(505));
    m_macroDirty = true;
}

void KeyboardKeyDialog::MoveAction(int offset)
{
    const int selected = m_actions->GetSelection();
    const int destination = selected + offset;
    if(selected == wxNOT_FOUND || destination < 0 || destination >= static_cast<int>(m_edit.actions.size()))
        return;
    std::swap(m_edit.actions[selected], m_edit.actions[destination]);
    m_macroDirty = true;
    ShowActions(destination);
}

void KeyboardKeyDialog::Save(wxCommandEvent&)
{
    if(m_macroDirty)
    {
        m_edit.name = ToUtf8(m_name->GetValue());
        std::string error;
        if(!m_macros->SaveBinding(static_cast<std::size_t>(m_profileIndex), m_key, m_edit, error))
        {
            wxMessageBox(Display(error), "Unable to save macro", wxOK | wxICON_ERROR, this);
            return;
        }
        m_macroSaved = true;
    }
    EndModal(wxID_OK);
}

std::optional<corsair_lighting::Rgb> KeyboardKeyDialog::ColorOverride() const
{
    if(!m_customColor || !m_customColor->GetValue())
        return std::nullopt;
    const auto color = m_color->GetColour();
    return corsair_lighting::Rgb{ color.Red(), color.Green(), color.Blue() };
}
