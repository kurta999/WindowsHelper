#pragma once

// The modal editors the Modbus master panel opens: the bit editor, the value
// editor, the conditional-colour rules and the two-point scaling.
//
// These lived in ModbusMasterPanel.hpp together with the panels and the graph
// window - thirteen classes in one header, so touching any dialog recompiled
// the whole 2400-line panel translation unit.

#include "IModbusEntry.hpp"
#include "ModbusConditionalColors.hpp"
#include <wx/wx.h>
#include <wx/grid.h>
#include <wx/clrpicker.h>
#include <vector>
#include <string>
#include <tuple>

class ModbusMap;
using ModbusBitfieldInfo = std::vector<std::tuple<std::string, std::string, ModbusMap*>>;

// The rule comparison as the dialog's choice list numbers it. Shared with the
// data panel, which renders the same rules.
inline int ComparisonToChoice(ModbusConditionalColorComparison comparison)
{
    return comparison == ModbusConditionalColorComparison::EqualTo ? 1 :
        comparison == ModbusConditionalColorComparison::GreaterThan ? 2 :
        comparison == ModbusConditionalColorComparison::LessThan ? 3 :
        comparison == ModbusConditionalColorComparison::GreaterThanOrEqualTo ? 4 :
        comparison == ModbusConditionalColorComparison::LessThanOrEqualTo ? 5 : 0;
}

inline ModbusConditionalColorComparison ChoiceToComparison(int choice)
{
    switch(choice)
    {
        case 1: return ModbusConditionalColorComparison::EqualTo;
        case 2: return ModbusConditionalColorComparison::GreaterThan;
        case 3: return ModbusConditionalColorComparison::LessThan;
        case 4: return ModbusConditionalColorComparison::GreaterThanOrEqualTo;
        case 5: return ModbusConditionalColorComparison::LessThanOrEqualTo;
        default: return ModbusConditionalColorComparison::NotUsed;
    }
}


class ModbusBitEditorDialog : public wxDialog
{
public:
	ModbusBitEditorDialog(wxWindow* parent);

	// [label] = value
	void ShowDialog(ModbusBitfieldInfo& values);
	std::vector<std::string> GetOutput();

	enum class BitSelection
	{
		Decimal,
		Hex,
		Binary,
	};

	enum class ClickType
	{
		None,
		Ok,
		Close,
		Apply,
	};

	ClickType GetClickType() { return m_ClickType; }

protected:
	void OnApply(wxCommandEvent& event);
	void OnOk(wxCommandEvent& event);
	void OnCancel(wxCommandEvent& event);
	void OnClose(wxCloseEvent& event);
	void OnRadioButtonClicked(wxCommandEvent& event);
private:
	int m_Id = 0;
	uint8_t m_DataFormat = 0;
	wxRadioButton* m_IsDecimal = {};
	wxRadioButton* m_IsHex = {};
	wxRadioButton* m_IsBinary = {};
	wxStaticText* m_InputLabel[MAX_BITEDITOR_FIELDS] = {};
	wxTextCtrl* m_Input[MAX_BITEDITOR_FIELDS] = {};
	wxRadioButton* m_InputBit[MAX_BITEDITOR_FIELDS] = {};
	wxSizer* sizerTop = {};
	wxSizer* sizerMsgs = {};

	ClickType m_ClickType = ClickType::None;

	ModbusBitfieldInfo m_BitfieldInfo;
	BitSelection bit_sel = BitSelection::Decimal;

	wxDECLARE_EVENT_TABLE();
	wxDECLARE_NO_COPY_CLASS(ModbusBitEditorDialog);
};

class ModbusDataEditDialog : public wxDialog
{
public:
	ModbusDataEditDialog(wxWindow* parent);

	void ShowDialog(std::optional<uint32_t> color, std::optional<uint32_t> bg_color, bool is_bold,
		const wxString& font_face, float scale, ModbusBitfieldType type, uint8_t float_precision);

	std::optional<uint32_t> GetTextColor();
	std::optional<uint32_t> GetBgColor();

	bool IsBold() { return m_isBold->GetValue(); }
	wxString GetFontFace() { return m_fontFace->GetSelectedFont().GetFaceName(); }
	float GetScale() { return static_cast<float>(m_scale->GetValue()); }
	uint8_t GetFloatPrecision() const { return static_cast<uint8_t>(m_floatPrecision->GetValue()); }

	bool IsApplyClicked() { return m_IsApplyClicked; }
protected:
	void OnApply(wxCommandEvent& event);
	//void OnTimer(wxTimerEvent& event);
private:
	wxCheckBox* m_useCustomColor = nullptr;
	wxColourPickerCtrl* m_color = nullptr;
	wxCheckBox* m_useCustomBackgroundColor = nullptr;
	wxColourPickerCtrl* m_backgroundColor = nullptr;
	wxCheckBox* m_isBold = nullptr;
	wxFontPickerCtrl* m_fontFace = nullptr;
	wxSpinCtrlDouble* m_scale = nullptr;
	wxStaticText* m_floatPrecisionLabel = nullptr;
	wxSpinCtrl* m_floatPrecision = nullptr;

	wxStaticText* m_labelResult = nullptr;
	bool m_IsApplyClicked = false;
	wxTimer* m_timer = nullptr;

	wxDECLARE_EVENT_TABLE();
	wxDECLARE_NO_COPY_CLASS(ModbusDataEditDialog);
};


class ModbusConditionalColorsDialog : public wxDialog
{
public:
	explicit ModbusConditionalColorsDialog(wxWindow* parent);
	void ShowDialog(const std::array<ModbusConditionalColorRule, 2>& rules);
	const std::array<ModbusConditionalColorRule, 2>& GetRules() const { return m_rules; }
	bool IsApplyClicked() const { return m_IsApplyClicked; }
private:
	struct RuleControls
	{
		wxChoice* comparison = nullptr;
		wxSpinCtrlDouble* value = nullptr;
		wxCheckBox* useColor = nullptr;
		wxColourPickerCtrl* color = nullptr;
		wxCheckBox* useBackgroundColor = nullptr;
		wxColourPickerCtrl* backgroundColor = nullptr;
	};
	void OnApply(wxCommandEvent& event);
	void CreateRuleControls(wxSizer* parent, size_t index);
	std::array<RuleControls, 2> m_controls;
	std::array<ModbusConditionalColorRule, 2> m_rules;
	bool m_IsApplyClicked = false;
	wxDECLARE_EVENT_TABLE();
};

class ModbusScalingDialog : public wxDialog
{
public:
	explicit ModbusScalingDialog(wxWindow* parent);
	void ShowDialog(const ModbusValueScaling& scaling, ModbusBitfieldType type, ModbusValueFormat format);
	const ModbusValueScaling& GetScaling() const { return m_scaling; }
	bool IsApplyClicked() const { return m_IsApplyClicked; }
private:
	void OnApply(wxCommandEvent& event);
	void UpdateEnableState();
	wxSpinCtrlDouble* m_x1 = nullptr;
	wxSpinCtrlDouble* m_y1 = nullptr;
	wxSpinCtrlDouble* m_x2 = nullptr;
	wxSpinCtrlDouble* m_y2 = nullptr;
	wxSpinCtrl* m_precision = nullptr;
	wxCheckBox* m_enable = nullptr;
	wxStaticText* m_notice = nullptr;
	ModbusValueScaling m_scaling;
	ModbusBitfieldType m_type = MBT_INVALID;
	ModbusValueFormat m_format = MVF_DEC;
	bool m_IsApplyClicked = false;
	wxDECLARE_EVENT_TABLE();
};
