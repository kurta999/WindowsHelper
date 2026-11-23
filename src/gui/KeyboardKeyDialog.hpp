#pragma once

#include "CorsairLightingEffects.hpp"
#include "CustomMacro.hpp"

#include <wx/dialog.h>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxColourPickerCtrl;
class wxListBox;
class wxSizer;
class wxStaticText;
class wxTextCtrl;

class KeyboardKeyDialog final : public wxDialog
{
public:
    KeyboardKeyDialog(wxWindow* parent, const std::string& key, MacroSettings* macros,
        std::optional<corsair_lighting::Rgb> effectColor, std::optional<corsair_lighting::Rgb> overrideColor,
        std::string_view displayName = {});
    [[nodiscard]] std::optional<corsair_lighting::Rgb> ColorOverride() const;
    [[nodiscard]] bool MacroSaved() const { return m_macroSaved; }

private:
    void BuildMacroEditor(wxSizer& root);
    void LoadProfile();
    void ShowActions(int selection);
    void ShowAction();
    void EditAction();
    void MoveAction(int offset);
    void Save(wxCommandEvent& event);

    std::string m_key;
    MacroSettings* m_macros;
    MacroBindingEdit m_edit;
    int m_profileIndex = 0;
    bool m_macroDirty = false;
    bool m_macroSaved = false;
    wxCheckBox* m_customColor = nullptr;
    wxColourPickerCtrl* m_color = nullptr;
    wxChoice* m_profile = nullptr;
    wxWindow* m_macroFields = nullptr;
    wxStaticText* m_profileStatus = nullptr;
    wxTextCtrl* m_name = nullptr;
    wxListBox* m_actions = nullptr;
    wxChoice* m_type = nullptr;
    wxTextCtrl* m_argument = nullptr;
    wxStaticText* m_help = nullptr;
    wxButton* m_remove = nullptr;
    wxButton* m_up = nullptr;
    wxButton* m_down = nullptr;
};
