#include "pch.hpp"
#include "ModbusConditionalColors.hpp"
#include "ModbusRegisterValueCodec.hpp"
#include "ModbusCustomCommand.hpp"
#include <wx/dcbuffer.h>
#include <cmath>
#include "MainFrameAccess.hpp"

wxBEGIN_EVENT_TABLE(ModbusDataPanel, wxPanel)
EVT_GRID_CELL_CHANGED(ModbusDataPanel::OnCellValueChanged)
EVT_SIZE(ModbusDataPanel::OnSize)
EVT_GRID_CELL_RIGHT_CLICK(ModbusDataPanel::OnCellRightClick)
EVT_GRID_LABEL_LEFT_CLICK(ModbusDataPanel::OnGridLabelLeftClick)
EVT_GRID_LABEL_RIGHT_CLICK(ModbusDataPanel::OnGridLabelRightClick)
EVT_CHAR_HOOK(ModbusDataPanel::OnKeyDown)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusLogPanel, wxPanel)
EVT_SIZE(ModbusLogPanel::OnSize)
EVT_CHAR_HOOK(ModbusLogPanel::OnKeyDown)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusSpecialRegisterPanel, wxPanel)
EVT_SIZE(ModbusSpecialRegisterPanel::OnSize)
EVT_CHAR_HOOK(ModbusSpecialRegisterPanel::OnKeyDown)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusMasterPanel, wxPanel)
EVT_SIZE(ModbusMasterPanel::OnSize)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusDataEditDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, ModbusDataEditDialog::OnApply)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusConditionalColorsDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, ModbusConditionalColorsDialog::OnApply)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusScalingDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, ModbusScalingDialog::OnApply)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ModbusBitEditorDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, ModbusBitEditorDialog::OnApply)
EVT_BUTTON(wxID_OK, ModbusBitEditorDialog::OnOk)
EVT_BUTTON(wxID_CLOSE, ModbusBitEditorDialog::OnCancel)
EVT_CLOSE(ModbusBitEditorDialog::OnClose)
wxEND_EVENT_TABLE()

namespace
{
std::optional<size_t> GetItemIndexForGridRow(ModbusItemPanel* panel, const ModbusItemType& items, int row)
{
    if(!panel || row < 0)
        return {};
    const auto entry = panel->grid_to_entry.find(static_cast<uint16_t>(row));
    if(entry == panel->grid_to_entry.end())
        return {};
    for(size_t index = 0; index < items.size(); ++index)
        if(items[index].get() == entry->second)
            return index;
    return {};
}

ModbusRegisterByteOrder ByteOrderFromMenuId(int id)
{
    switch(id)
    {
        case ID_ModbusByteOrderBigEndian: return ModbusRegisterByteOrder::BigEndian;
        case ID_ModbusByteOrderLittleEndian: return ModbusRegisterByteOrder::LittleEndian;
        case ID_ModbusByteOrderBigEndianByteSwap: return ModbusRegisterByteOrder::BigEndianByteSwap;
        case ID_ModbusByteOrderLittleEndianByteSwap: return ModbusRegisterByteOrder::LittleEndianByteSwap;
        default: return ModbusRegisterByteOrder::Default;
    }
}

ModbusBitfieldType TypeFromMenuId(int id)
{
    switch(id)
    {
        case ID_ModbusTypeUInt16: return MBT_UI16;
        case ID_ModbusTypeInt16: return MBT_I16;
        case ID_ModbusTypeUInt32: return MBT_UI32;
        case ID_ModbusTypeInt32: return MBT_I32;
        case ID_ModbusTypeUInt64: return MBT_UI64;
        case ID_ModbusTypeInt64: return MBT_I64;
        case ID_ModbusTypeFloat: return MBT_FLOAT;
        case ID_ModbusTypeDouble: return MBT_DOUBLE;
        default: return MBT_INVALID;
    }
}


}

ModbusItemPanel::ModbusItemPanel(wxWindow* parent, const wxString& header_name, ModbusItemType& items, bool is_read_only)
    : m_items(items), m_isReadOnly(is_read_only)
{
	static_box = new wxStaticBoxSizer(wxVERTICAL, parent, header_name);
    static_box->GetStaticBox()->SetFont(static_box->GetStaticBox()->GetFont().Bold());
    static_box->GetStaticBox()->SetForegroundColour(wxColor(235, 52, 204));

    m_grid = new wxGrid(parent, wxID_ANY, wxDefaultPosition, wxSize(250, 700), 0);

    // Grid
    m_grid->CreateGrid(0, ModbusGridCol::Modbus_Max);
    m_grid->EnableEditing(true);
    m_grid->EnableGridLines(true);
    m_grid->EnableDragGridSize(false);
    m_grid->SetMargins(0, 0);

    m_grid->SetColLabelValue(ModbusGridCol::Modbus_Name, "Name");
    m_grid->SetColLabelValue(ModbusGridCol::Modbus_Value, "Value");

    m_grid->SetColSize(ModbusGridCol::Modbus_Name, 130);

    // Columns
    m_grid->EnableDragColMove(true);
    m_grid->EnableDragColSize(true);

    m_grid->SetColLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    m_grid->SetSelectionMode(wxGrid::wxGridSelectionModes::wxGridSelectCells);

    // Rows
    m_grid->EnableDragRowSize(true);
    m_grid->SetRowLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);


    // Label Appearance

    // Cell Defaults
    m_grid->SetDefaultCellAlignment(wxALIGN_LEFT, wxALIGN_TOP);
    m_grid->SetRowLabelSize(60);

    //m_grid->HideRowLabels();
    static_box->Add(m_grid);

    UpdatePanel();
}

void ModbusItemPanel::AddItem(std::unique_ptr<ModbusItem>& e)
{
    m_grid->AppendRows(1);
    int num_row = m_grid->GetNumberRows() - 1;
    if (e->GetSize() == 1)
        m_grid->SetRowLabelValue(num_row, wxString::Format("%lld", e->m_Offset));
    else
        m_grid->SetRowLabelValue(num_row, wxString::Format("%lld - %lld", e->m_Offset, e->m_Offset + (e->GetSize() - 1)));

    grid_to_entry[num_row] = e.get();

    m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Name), e->m_Name);
    m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Value), wxString::Format("%lld", e->m_Value.Integer()));

    if (e->m_color)
    {
        for (uint8_t i = 0; i != ModbusGridCol::Modbus_Max; i++)
            m_grid->SetCellTextColour(num_row, i, RGB_TO_WXCOLOR(*e->m_color));
    }

    if (e->m_bg_color)  /* Set custom color if it's given */
    {
        for (uint8_t i = 0; i != ModbusGridCol::Modbus_Max; i++)
            m_grid->SetCellBackgroundColour(num_row, i, RGB_TO_WXCOLOR(*e->m_bg_color));
    }
    else  /* Otherway use two colors alternately for all of the lines */
    {
        for (uint8_t i = 0; i != ModbusGridCol::Modbus_Max; i++)
            m_grid->SetCellBackgroundColour(num_row, i, (num_row & 1) ? 0xE6E6E6 : 0xFFFFFF);
    }

    if (e->m_is_bold || e->m_scale != 1.0 || !e->m_font_face.empty())
    {
        wxFont font;
        font.SetWeight(e->m_is_bold ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL);
        font.Scale(1.0f);  /* Scale has to be set to default first */

        for (uint8_t i = 0; i != ModbusGridCol::Modbus_Max; i++)
            m_grid->SetCellFont(num_row, i, font);

        font.Scale(e->m_scale);

        if (!e->m_font_face.empty())
            font.SetFaceName(e->m_font_face);

        for (uint8_t i = 0; i != ModbusGridCol::Modbus_Max; i++)
            m_grid->SetCellFont(num_row, i, font);
    }

    if (m_isReadOnly)
        m_grid->SetReadOnly(num_row, ModbusGridCol::Modbus_Value, true);
}

void ModbusItemPanel::UpdatePanel()
{
    if(m_grid->GetNumberRows())
        m_grid->DeleteRows(0, m_grid->GetNumberRows());

    grid_to_entry.clear();

    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    uint8_t default_fav_level = modbus_handler->GetFavouriteLevel();
    
    if (search_pattern.empty())
    {
        for (auto& e : m_items)
        {
            if (default_fav_level <= e->m_FavLevel)
            {
                AddItem(e);
            }
        }
    }
    else
    {
        for (auto& e : m_items)
        {
            if (default_fav_level <= e->m_FavLevel)
            {
                if (boost::icontains(e->m_Name, search_pattern))
                    AddItem(e);
            }
        }
    }
}

void ModbusItemPanel::ApplyPendingChanges()
{
    const auto changed_rows = m_pendingChanges.Take();
    for(uint8_t index : changed_rows)
    {
        if(index >= m_items.size())
            continue;
        ModbusItem* changed = m_items[index].get();
        const auto row = std::ranges::find_if(grid_to_entry, [changed](const auto& entry)
            { return entry.second == changed; });
        if(row != grid_to_entry.end())
            UpdateItem(index, row->first, changed);
    }
}

void ModbusItemPanel::RefreshItemValues(bool is_clear)
{
    int num_rows = m_grid->GetNumberRows();
    for (int i = 0; i != num_rows; i++)
    {
        auto& item = grid_to_entry[i];
        if (item)
        {
            UpdateItem(is_clear ? 0xFF : 0, i, item);
        }
    }
}

void ModbusItemPanel::UpdateItem(int has_value, int num_row, ModbusItem* item)
{
    if (has_value != 0xFF)  /* Update value */
    {
        //m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Name), m_items[i]->m_Name);

        wxString display;
        if(IsModbusScalingActive(*item))
        {
            display = wxString::Format("%.*f", static_cast<int>(item->m_ValueScaling.precision),
                GetModbusItemDisplayNumericValue(*item));
        }
        else if (item->m_Type == ModbusBitfieldType::MBT_FLOAT)
        {
            display = wxString::Format("%.*f", static_cast<int>(item->m_FloatPrecision), item->m_Value.Float());
        }
        else if(item->m_Type == ModbusBitfieldType::MBT_DOUBLE)
        {
            display = wxString::Format("%.*f", static_cast<int>(item->m_FloatPrecision), item->m_Value.Double());
        }
        else
        {
            if (item->m_Format == ModbusValueFormat::MVF_DEC)
            {
                if(item->m_Type == MBT_I16)
                    display = wxString::Format("%d", static_cast<int>(static_cast<int16_t>(item->m_Value.Integer())));
                else if(item->m_Type == MBT_I32)
                    display = wxString::Format("%d", static_cast<int32_t>(item->m_Value.Integer()));
                else if(item->m_Type == MBT_I64)
                    display = wxString::Format("%lld", static_cast<int64_t>(item->m_Value.Integer()));
                else
                    display = wxString::Format("%llu", item->m_Value.Integer());
            }
            else if (item->m_Format == ModbusValueFormat::MVF_HEX)
            {
                display = wxString::Format("%llX", item->m_Value.Integer());
            }
            else if (item->m_Format == ModbusValueFormat::MVF_BIN)
            {
                std::string binary = std::bitset<64>(item->m_Value.Integer()).to_string();
                const auto first = binary.find('1');
                display = first == std::string::npos ? "0" : binary.substr(first);
            }
        }
        m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Value), display);

        const auto* conditional = FindMatchingModbusConditionalColorRule(*item);
        for(int column = 0; column < ModbusGridCol::Modbus_Max; ++column)
        {
            const auto color = conditional && conditional->color ? conditional->color : item->m_color;
            const auto background = conditional && conditional->background_color
                ? conditional->background_color : item->m_bg_color;
            m_grid->SetCellTextColour(num_row, column, color ? RGB_TO_WXCOLOR(*color) : *wxBLACK);
            m_grid->SetCellBackgroundColour(num_row, column,
                background ? RGB_TO_WXCOLOR(*background) : wxColour((num_row & 1) ? 0xE6E6E6 : 0xFFFFFF));
        }

        m_grid->SetReadOnly(num_row, ModbusGridCol::Modbus_Value, m_isReadOnly);
    }
    else
    {
        m_grid->SetReadOnly(num_row, ModbusGridCol::Modbus_Name, true);
        m_grid->SetReadOnly(num_row, ModbusGridCol::Modbus_Value, true);

        //m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Name), "-");
        m_grid->SetCellValue(wxGridCellCoords(num_row, ModbusGridCol::Modbus_Value), "0");
    }
}

ModbusDataPanel::ModbusDataPanel(wxWindow* parent) :
    wxPanel(parent, wxID_ANY)
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    m_StyleEditDialog = new ModbusDataEditDialog(this);
    m_ConditionalColorsDialog = new ModbusConditionalColorsDialog(this);
    m_ScalingDialog = new ModbusScalingDialog(this);
    m_BitfieldEditor = new ModbusBitEditorDialog(this);

    m_coil = new ModbusItemPanel(this, wxString::Format("Coil Status - %lld", modbus_handler->m_numEntries.coils), modbus_handler->m_coils, false);
    m_input = new ModbusItemPanel(this, wxString::Format("Input Status - %lld", modbus_handler->m_numEntries.inputStatus), modbus_handler->m_inputStatus, true);
    m_holding = new ModbusItemPanel(this, wxString::Format("Holding Registers - %lld", modbus_handler->m_numEntries.holdingRegisters), modbus_handler->m_Holding, false);
    m_inputReg = new ModbusItemPanel(this, wxString::Format("Input Registers - %lld", modbus_handler->m_numEntries.inputRegisters), modbus_handler->m_Input, true);

    wxBoxSizer* v_sizer = new wxBoxSizer(wxVERTICAL);
    m_hSizer = new wxBoxSizer(wxHORIZONTAL);

    m_hSizer->Add(m_coil->static_box);
    m_hSizer->Add(m_input->static_box);
    m_hSizer->Add(m_holding->static_box);
    m_hSizer->Add(m_inputReg->static_box);

    v_sizer->Add(m_hSizer);

    wxBoxSizer* h_sizer2 = new wxBoxSizer(wxHORIZONTAL);
    m_StartButton = new wxButton(this, wxID_ANY, wxT("Start"), wxDefaultPosition, wxDefaultSize, 0);
    m_StartButton->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;

            wxString tcp_ip = m_TcpIp->GetValue();
            uint16_t tcp_port = m_TcpPort->GetValue();
            uint16_t com_port = m_ComPort->GetValue();
            bool is_tcp = m_UseTcp->IsChecked();
            wxString default_branch = m_DefaultBranch->GetValue();

            modbus_handler->GetSerial().SetTcpIp(tcp_ip.ToStdString());
            modbus_handler->GetSerial().SetTcpPort(tcp_port);
            modbus_handler->GetSerial().SetComPort(com_port);
            modbus_handler->GetSerial().SetTcp(is_tcp);
            modbus_handler->SetDefaultBranch(default_branch.ToStdString());
            modbus_handler->SetPollingStatus(true);
        });
    h_sizer2->Add(m_StartButton);

    m_StopButton = new wxButton(this, wxID_ANY, wxT("Stop"), wxDefaultPosition, wxDefaultSize, 0);
    m_StopButton->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->SetPollingStatus(false);

        });
    h_sizer2->Add(m_StopButton);

    m_SaveButton = new wxButton(this, wxID_ANY, wxT("Save"), wxDefaultPosition, wxDefaultSize, 0);
    m_SaveButton->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->Save();
        });
    h_sizer2->Add(m_SaveButton);

    h_sizer2->AddSpacer(10);
    h_sizer2->Add(new wxStaticText(this, wxID_ANY, "Polling rate [ms]: "));
    h_sizer2->AddSpacer(5);
    m_PollingRate = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 50, 10000, modbus_handler->GetPollingRate());
    m_PollingRate->Bind(wxEVT_COMMAND_SPINCTRL_UPDATED, [this](wxSpinEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            int new_value = event.GetValue();
            modbus_handler->SetPollingRate(new_value);
        });

    h_sizer2->Add(m_PollingRate);

    h_sizer2->AddSpacer(10);
    h_sizer2->Add(new wxStaticText(this, wxID_ANY, "Slave ID:"), 0, wxALIGN_CENTER_VERTICAL);
    m_SlaveId = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
        wxSP_ARROW_KEYS, 0, 247, modbus_handler->GetSlaveId());
    m_SlaveId->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent& event)
        { wxGetApp().modbus_handler->SetSlaveId(static_cast<uint8_t>(event.GetValue())); });
    h_sizer2->Add(m_SlaveId);

    h_sizer2->AddSpacer(10);
    h_sizer2->Add(new wxStaticText(this, wxID_ANY, "Response timeout [ms]: "));
    h_sizer2->AddSpacer(5);
    m_ResponseTimeout = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 50, 10000, modbus_handler->GetSerial().m_ResponseTimeout);
    m_ResponseTimeout->Bind(wxEVT_COMMAND_SPINCTRL_UPDATED, [this](wxSpinEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            int new_value = event.GetValue();
            modbus_handler->GetSerial().m_ResponseTimeout = new_value;
        });
    h_sizer2->Add(m_ResponseTimeout);
    h_sizer2->AddSpacer(30);

    m_Clear = new wxButton(this, wxID_ANY, wxT("Clear"), wxDefaultPosition, wxDefaultSize, 0);
    m_Clear->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ClearValues();

            if (m_coil)
                m_coil->RefreshItemValues(true);
            if (m_input)
                m_input->RefreshItemValues(true);
            if (m_holding)
                m_holding->RefreshItemValues(true);
            if (m_inputReg)
                m_inputReg->RefreshItemValues(true);
        });
    h_sizer2->Add(m_Clear);

    v_sizer->Add(h_sizer2);
    v_sizer->AddSpacer(5);

    wxBoxSizer* h_sizer3 = new wxBoxSizer(wxHORIZONTAL);
    h_sizer3->AddSpacer(235);
    h_sizer3->Add(new wxStaticText(this, wxID_ANY, "TCP IP:"));
    h_sizer3->AddSpacer(5);
    m_TcpIp = new wxTextCtrl(this, wxID_ANY, "");
    m_TcpIp->SetLabelText(modbus_handler->GetSerial().GetTcpIp());
    h_sizer3->Add(m_TcpIp);

    h_sizer3->AddSpacer(10);
    h_sizer3->Add(new wxStaticText(this, wxID_ANY, "TCP Port:"));
    h_sizer3->AddSpacer(5);
    m_TcpPort = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 65535, modbus_handler->GetSerial().GetTcpPort());
    h_sizer3->Add(m_TcpPort);

    h_sizer3->AddSpacer(10);
    h_sizer3->Add(new wxStaticText(this, wxID_ANY, "COM Port:"));
    h_sizer3->AddSpacer(5);
    m_ComPort = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 65535, modbus_handler->GetSerial().GetComPort());
    h_sizer3->Add(m_ComPort);

    h_sizer3->AddSpacer(10);
    h_sizer3->Add(new wxStaticText(this, wxID_ANY, "Use TCP?"));
    h_sizer3->AddSpacer(5);
    m_UseTcp = new wxCheckBox(this, wxID_ANY, "");
    m_UseTcp->SetValue(modbus_handler->GetSerial().IsTcp());
    h_sizer3->Add(m_UseTcp);

    v_sizer->Add(h_sizer3);

    wxBoxSizer* h_sizer3_2 = new wxBoxSizer(wxHORIZONTAL);
    h_sizer3_2->Add(new wxStaticText(this, wxID_ANY, "Branch:"));
    h_sizer3_2->AddSpacer(5);
    m_DefaultBranch = new wxTextCtrl(this, wxID_ANY, "");
    m_DefaultBranch->SetLabelText(modbus_handler->GetDefaultBranch());
    h_sizer3_2->Add(m_DefaultBranch);

    const auto devices = modbus_handler->GetAvailableDevices();
    if(!devices.empty())
    {
        h_sizer3_2->AddSpacer(10);
        h_sizer3_2->Add(new wxStaticText(this, wxID_ANY, "Device:"), 0, wxALIGN_CENTER_VERTICAL);
        wxArrayString choices;
        for(const auto& device : devices)
            choices.Add(device);
        m_DeviceChoice = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, choices);
        const int selected = m_DeviceChoice->FindString(modbus_handler->GetSelectedDevice());
        m_DeviceChoice->SetSelection(selected == wxNOT_FOUND ? 0 : selected);
        m_DeviceChoice->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event)
        {
            if(!ChangeDevice(event.GetString().ToStdString()))
                wxMessageBox("Failed to load the selected Modbus device.", "Modbus", wxOK | wxICON_ERROR, this);
        });
        h_sizer3_2->Add(m_DeviceChoice);
    }

    h_sizer3_2->AddSpacer(10);
    m_ExportButton = new wxButton(this, wxID_ANY, wxT("Export"), wxDefaultPosition, wxDefaultSize, 0);
    m_ExportButton->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            wxFileDialog saveFileDialog(this, "Export to file", "", "",
                "Text files (*.txt)|*.txt|All files (*.*)|*.*", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);

            if (saveFileDialog.ShowModal() == wxID_CANCEL)
                return;

            wxString path = saveFileDialog.GetPath();
            std::filesystem::path file_path = path.ToStdString();
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ExportValues(file_path);
        });
    h_sizer3_2->Add(m_ExportButton);

    m_ImportButton = new wxButton(this, wxID_ANY, wxT("Import"), wxDefaultPosition, wxDefaultSize, 0);
    m_ImportButton->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            wxFileDialog openFileDialog(this, "Import from file", "", "",
                "Text files (*.txt)|*.txt|All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);

            if (openFileDialog.ShowModal() == wxID_CANCEL)
                return;

            wxString path = openFileDialog.GetPath();
            std::filesystem::path file_path = path.ToStdString();
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ImportValues(file_path);
        });
    h_sizer3_2->Add(m_ImportButton);

    auto make_edit_button = [&](const wxString& text, const wxString& tooltip, ModbusRegisterEditAction action)
    {
        auto* button = new wxButton(this, wxID_ANY, text, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        button->SetToolTip(tooltip);
        button->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) { HandleRegisterEdit(action); });
        h_sizer3_2->Add(button);
        return button;
    };
    m_RegisterMoveUpButton = make_edit_button("Up", "Move the selected holding register up", ModbusRegisterEditAction::MoveUp);
    m_RegisterMoveDownButton = make_edit_button("Down", "Move the selected holding register down", ModbusRegisterEditAction::MoveDown);
    m_RegisterInsertButton = make_edit_button("Insert", "Insert a register after the selected row", ModbusRegisterEditAction::InsertAfter);
    m_RegisterDeleteButton = make_edit_button("Delete", "Delete the selected holding register", ModbusRegisterEditAction::Delete);

    m_GraphButton = new wxButton(this, wxID_ANY, "Graph");
    m_GraphButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
    {
        if(!m_GraphFrame)
            m_GraphFrame = new ModbusGraphFrame(this);
        m_GraphFrame->Show();
        m_GraphFrame->Raise();
    });
    h_sizer3_2->Add(m_GraphButton);

    auto* custom = new wxButton(this, wxID_ANY, "Custom frame");
    custom->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
    {
        wxTextEntryDialog dialog(this, "Enter hexadecimal Modbus frame bytes", "Custom Modbus frame");
        if(dialog.ShowModal() != wxID_OK)
            return;
        auto bytes = modbus_custom_command::ParseHexBytes(dialog.GetValue().ToStdString());
        if(!bytes)
        {
            wxMessageBox(bytes.error(), "Invalid frame", wxOK | wxICON_ERROR, this);
            return;
        }
        auto& serial = wxGetApp().modbus_handler->GetSerial();
        if(!serial.IsTcp())
            modbus_custom_command::AppendCheck(*bytes, modbus_custom_command::CheckType::Crc);
        const auto result = serial.SendCustomCommand(*bytes);
        wxMessageBox(result.response.empty() ? "No response" : modbus_custom_command::FormatHexBytes(result.response),
            result.Ok() ? "Modbus response" : "Modbus error", wxOK | (result.Ok() ? wxICON_INFORMATION : wxICON_ERROR), this);
    });
    h_sizer3_2->Add(custom);

    v_sizer->Add(h_sizer3_2);

    wxBoxSizer* h_sizer4 = new wxBoxSizer(wxHORIZONTAL);
    m_ConnectionStatus = new wxStaticText(this, wxID_ANY, "Status: N/A");
    h_sizer4->Add(m_ConnectionStatus);
    v_sizer->Add(h_sizer4);

    SetSizer(v_sizer);
    Show();
}

bool ModbusDataPanel::ChangeDevice(const std::string& device)
{
    if(m_GraphFrame)
    {
        m_GraphFrame->Destroy();
        m_GraphFrame = nullptr;
    }
    if(!wxGetApp().modbus_handler->ChangeDevice(device))
        return false;
    m_SlaveId->SetValue(wxGetApp().modbus_handler->GetSlaveId());
    RefreshDevicePanels();
    return true;
}

void ModbusDataPanel::RefreshDevicePanels()
{
    auto& handler = wxGetApp().modbus_handler;
    m_coil->static_box->GetStaticBox()->SetLabelText(wxString::Format("Coil Status - %zu", handler->m_numEntries.coils));
    m_input->static_box->GetStaticBox()->SetLabelText(wxString::Format("Input Status - %zu", handler->m_numEntries.inputStatus));
    m_holding->static_box->GetStaticBox()->SetLabelText(wxString::Format("Holding Registers - %zu", handler->m_numEntries.holdingRegisters));
    m_inputReg->static_box->GetStaticBox()->SetLabelText(wxString::Format("Input Registers - %zu", handler->m_numEntries.inputRegisters));
    for(ModbusItemPanel* panel : { m_coil, m_input, m_holding, m_inputReg })
        panel->UpdatePanel();
    Layout();
}

void ModbusDataPanel::HandleRegisterEdit(ModbusRegisterEditAction action)
{
    if(!m_holding || m_holding->m_grid->GetGridCursorRow() < 0)
        return;
    auto& items = wxGetApp().modbus_handler->m_Holding;
    const auto index = GetItemIndexForGridRow(m_holding, items, m_holding->m_grid->GetGridCursorRow());
    if(!index)
        return;
    const auto result = EditModbusRegisterLayout(items, *index, action);
    if(!result.success)
    {
        wxMessageBox(result.error, "Register layout", wxOK | wxICON_WARNING, this);
        return;
    }
    wxGetApp().modbus_handler->m_numEntries.holdingRegisters = GetModbusRegisterCount(items);
    m_holding->UpdatePanel();
    if(result.selected_index < items.size())
    {
        const auto row = std::ranges::find_if(m_holding->grid_to_entry, [&](const auto& entry)
            { return entry.second == items[result.selected_index].get(); });
        if(row != m_holding->grid_to_entry.end())
            m_holding->m_grid->SetGridCursor(row->first, ModbusGridCol::Modbus_Name);
    }
}

void ModbusDataPanel::OnCellValueChanged(wxGridEvent& ev)
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    int row = ev.GetRow(), col = ev.GetCol();
    if (row == -1 || col == -1)  /* Header */
        return;

    if(m_coil && ev.GetEventObject() == dynamic_cast<wxObject*>(m_coil->m_grid))
    {
        const auto index = GetItemIndexForGridRow(m_coil, modbus_handler->m_coils, row);
        if(!index) return;
        wxString new_value = m_coil->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case ModbusGridCol::Modbus_Name:
            {
                modbus_handler->m_coils[*index]->m_Name = new_value.ToStdString();
                break;
            }
            case ModbusGridCol::Modbus_Value:
            {
                bool is_set = std::stoi(new_value.ToStdString()) != 0;

                modbus_handler->EditCoil(*index, is_set);
                break;
            }
        }
    }
    else if(m_input && ev.GetEventObject() == dynamic_cast<wxObject*>(m_input->m_grid))
    {
        const auto index = GetItemIndexForGridRow(m_input, modbus_handler->m_inputStatus, row);
        if(!index) return;
        wxString new_value = m_input->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case ModbusGridCol::Modbus_Name:
            {
                modbus_handler->m_inputStatus[*index]->m_Name = new_value.ToStdString();
                break;
            }
        }
    }
    else if(m_holding && ev.GetEventObject() == dynamic_cast<wxObject*>(m_holding->m_grid))
    {
        const auto index = GetItemIndexForGridRow(m_holding, modbus_handler->m_Holding, row);
        if(!index) return;
        ModbusItem& item = *modbus_handler->m_Holding[*index];
        wxString new_value = m_holding->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case ModbusGridCol::Modbus_Name:
            {
                item.m_Name = new_value.ToStdString();
                break;
            }
            case ModbusGridCol::Modbus_Value:
            {
                try
                {
                    if(item.m_Type == MBT_FLOAT)
                        modbus_handler->EditHoldingFloat(*index, std::stof(new_value.ToStdString()));
                    else if(item.m_Type == MBT_DOUBLE)
                        modbus_handler->EditHoldingDouble(*index, std::stod(new_value.ToStdString()));
                    else
                    {
                        double display = std::stod(new_value.ToStdString());
                        double raw = display;
                        if(IsModbusScalingActive(item))
                        {
                            const auto& scaling = item.m_ValueScaling;
                            const double slope = (scaling.y2 - scaling.y1) / (scaling.x2 - scaling.x1);
                            raw = ((display - scaling.y1) / slope) + scaling.x1;
                        }
                        const int base = item.m_Format == MVF_HEX ? 16 : item.m_Format == MVF_BIN ? 2 : 10;
                        const uint64_t value = IsModbusScalingActive(item)
                            ? static_cast<uint64_t>(std::llround(raw))
                            : std::stoull(new_value.ToStdString(), nullptr, base);
                        modbus_handler->EditHolding(*index, value);
                    }
                }
                catch(const std::exception&)
                {
                    m_holding->UpdateItem(0, row, &item);
                    wxMessageBox("The entered value is not valid for this register type.", "Modbus value",
                        wxOK | wxICON_ERROR, this);
                }
                break;
            }

        }
    }
    else if(m_inputReg && ev.GetEventObject() == dynamic_cast<wxObject*>(m_inputReg->m_grid))
    {
        const auto index = GetItemIndexForGridRow(m_inputReg, modbus_handler->m_Input, row);
        if(!index) return;
        wxString new_value = m_inputReg->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case ModbusGridCol::Modbus_Name:
            {
                modbus_handler->m_Input[*index]->m_Name = new_value.ToStdString();
                break;
            }
        }
    }
}

void ModbusDataPanel::OnCellRightClick(wxGridEvent& ev)
{
    int row = ev.GetRow(), col = ev.GetCol();
    if (row == -1 || col == -1)  /* Header */
        return;

    ModbusItemPanel* item_panel = nullptr;
    ModbusItemType* item_list = nullptr;
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    if (m_coil && ev.GetEventObject() == dynamic_cast<wxObject*>(m_coil->m_grid))
    {
        item_panel = m_coil;
        item_list = &modbus_handler->m_coils;
    }
    else if (m_input && ev.GetEventObject() == dynamic_cast<wxObject*>(m_input->m_grid))
    {
        item_panel = m_input;
        item_list = &modbus_handler->m_inputStatus;
    }
    else if (m_holding && ev.GetEventObject() == dynamic_cast<wxObject*>(m_holding->m_grid))
    {
        item_panel = m_holding;
        item_list = &modbus_handler->m_Holding;
    }
    else if (m_inputReg && ev.GetEventObject() == dynamic_cast<wxObject*>(m_inputReg->m_grid))
    {
        item_panel = m_inputReg;
        item_list = &modbus_handler->m_Input;
    }

    if (item_panel != nullptr && item_list != nullptr)
    {
        const auto item_index = GetItemIndexForGridRow(item_panel, *item_list, row);
        if(!item_index)
            return;
        auto& selected_item = item_list->at(*item_index);
        wxMenu menu;
        if(item_panel == m_inputReg || item_panel == m_holding)
            menu.Append(ID_ModbusShowBits, "&Show Bits")->SetBitmap(wxArtProvider::GetBitmap(wxART_QUESTION, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_ModbusDataEdit, "&Edit")->SetBitmap(wxArtProvider::GetBitmap(wxART_EDIT, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_ModbusConditionalColors, "Conditional colors...");
        if(item_panel == m_holding || item_panel == m_inputReg)
        {
            auto* byte_order = new wxMenu;
            byte_order->AppendRadioItem(ID_ModbusByteOrderBigEndian, "Big endian");
            byte_order->AppendRadioItem(ID_ModbusByteOrderLittleEndian, "Little endian");
            byte_order->AppendRadioItem(ID_ModbusByteOrderBigEndianByteSwap, "Big endian, byte swapped");
            byte_order->AppendRadioItem(ID_ModbusByteOrderLittleEndianByteSwap, "Little endian, byte swapped");
            menu.AppendSubMenu(byte_order, "Byte/word order");
            auto* type = new wxMenu;
            type->AppendRadioItem(ID_ModbusTypeUInt16, "uint16_t"); type->AppendRadioItem(ID_ModbusTypeInt16, "int16_t");
            type->AppendRadioItem(ID_ModbusTypeUInt32, "uint32_t"); type->AppendRadioItem(ID_ModbusTypeInt32, "int32_t");
            type->AppendRadioItem(ID_ModbusTypeUInt64, "uint64_t"); type->AppendRadioItem(ID_ModbusTypeInt64, "int64_t");
            type->AppendRadioItem(ID_ModbusTypeFloat, "float"); type->AppendRadioItem(ID_ModbusTypeDouble, "double");
            menu.AppendSubMenu(type, "Register type");
            menu.Append(ID_ModbusScaling, "Value scaling...");
            menu.Append(ID_ModbusWatchGraph, "Watch in graph");
        }
        menu.Append(ID_ModbusDataDec, "&Dec")->SetBitmap(wxArtProvider::GetBitmap(wxART_PLUS, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_ModbusDataHex, "&Hex")->SetBitmap(wxArtProvider::GetBitmap(wxART_PLUS, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_ModbusDataBin, "&Bin")->SetBitmap(wxArtProvider::GetBitmap(wxART_PLUS, wxART_OTHER, FromDIP(wxSize(14, 14))));
        int ret = GetPopupMenuSelectionFromUser(menu);
        switch (ret)
        {
            case ID_ModbusShowBits:
            {
                bool to_exit = false;
                while (!to_exit)
                {
                    bool is_holding = item_panel == m_holding;
                    ModbusBitfieldInfo info = modbus_handler->GetMapForHolding(*item_index, is_holding);
                    if (info.size() == 0)
                    {
                        wxMessageDialog(this, "There are no mapping found for selected CAN Frame", "Error", wxOK).ShowModal();
                        return;
                    }

                    m_BitfieldEditor->ShowDialog(info);
                    if (!is_holding)
                        break;

                    if ((m_BitfieldEditor->GetClickType() == ModbusBitEditorDialog::ClickType::Apply || m_BitfieldEditor->GetClickType() == ModbusBitEditorDialog::ClickType::Ok))
                    {
                        std::vector<std::string> ret = m_BitfieldEditor->GetOutput();
                        modbus_handler->ApplyEditingOnHolding(*item_index, ret);
                        /*
                        std::string hex;
                        utils::ConvertHexBufferToString(can_grid_tx->grid_to_entry[row]->data, hex);
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Data), wxString(hex));
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_DataSize),
                            wxString::Format("%lld", can_grid_tx->grid_to_entry[row]->data.size()));*/
                    }

                    if (m_BitfieldEditor->GetClickType() != ModbusBitEditorDialog::ClickType::Apply)
                    {
                        to_exit = true;
                        break;
                    }
                }
                break;
            }
            case ID_ModbusDataEdit:
            {
                std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
                auto& item = selected_item;
                m_StyleEditDialog->ShowDialog(item->m_color, item->m_bg_color, item->m_is_bold,
                    item->m_font_face, item->m_scale, item->m_Type, item->m_FloatPrecision);
                if (m_StyleEditDialog->IsApplyClicked())
                {
                    item->m_color = m_StyleEditDialog->GetTextColor();
                    item->m_bg_color = m_StyleEditDialog->GetBgColor();
                    item->m_is_bold = m_StyleEditDialog->IsBold();
                    item->m_scale = m_StyleEditDialog->GetScale();
                    item->m_font_face = m_StyleEditDialog->GetFontFace();
                    item->m_FloatPrecision = m_StyleEditDialog->GetFloatPrecision();

                    item_panel->UpdatePanel();
                }
                break;
            }
            case ID_ModbusConditionalColors:
                m_ConditionalColorsDialog->ShowDialog(selected_item->m_ConditionalColors);
                if(m_ConditionalColorsDialog->IsApplyClicked())
                {
                    selected_item->m_ConditionalColors = m_ConditionalColorsDialog->GetRules();
                    item_panel->UpdatePanel();
                }
                break;
            case ID_ModbusByteOrderBigEndian:
            case ID_ModbusByteOrderLittleEndian:
            case ID_ModbusByteOrderBigEndianByteSwap:
            case ID_ModbusByteOrderLittleEndianByteSwap:
                selected_item->m_NetworkByteOrder = ByteOrderFromMenuId(ret);
                break;
            case ID_ModbusTypeUInt16:
            case ID_ModbusTypeInt16:
            case ID_ModbusTypeUInt32:
            case ID_ModbusTypeInt32:
            case ID_ModbusTypeUInt64:
            case ID_ModbusTypeInt64:
            case ID_ModbusTypeFloat:
            case ID_ModbusTypeDouble:
            {
                const auto result = ChangeModbusRegisterType(*item_list, *item_index, TypeFromMenuId(ret));
                if(!result.success)
                    wxMessageBox(result.error, "Register type", wxOK | wxICON_WARNING, this);
                else
                {
                    if(item_panel == m_holding)
                        modbus_handler->m_numEntries.holdingRegisters = GetModbusRegisterCount(*item_list);
                    else
                        modbus_handler->m_numEntries.inputRegisters = GetModbusRegisterCount(*item_list);
                    item_panel->UpdatePanel();
                }
                break;
            }
            case ID_ModbusScaling:
                m_ScalingDialog->ShowDialog(selected_item->m_ValueScaling, selected_item->m_Type, selected_item->m_Format);
                if(m_ScalingDialog->IsApplyClicked())
                {
                    selected_item->m_ValueScaling = m_ScalingDialog->GetScaling();
                    item_panel->UpdatePanel();
                }
                break;
            case ID_ModbusWatchGraph:
                if(!m_GraphFrame)
                    m_GraphFrame = new ModbusGraphFrame(this);
                if(!m_GraphFrame->AddItem(selected_item.get()))
                    wxMessageBox("This item is already watched or the graph is full.", "Modbus graph", wxOK | wxICON_INFORMATION, this);
                m_GraphFrame->Show();
                m_GraphFrame->Raise();
                break;
            case ID_ModbusDataDec:
            {
                std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
                auto& item = selected_item;

                item->m_Format = ModbusValueFormat::MVF_DEC;
                item_panel->UpdatePanel();
                break;
            }
            case ID_ModbusDataHex:
            {
                std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
                auto& item = selected_item;

                item->m_Format = ModbusValueFormat::MVF_HEX;
                item_panel->UpdatePanel();
                break;
            }
            case ID_ModbusDataBin:
            {
                std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
                auto& item = selected_item;

                item->m_Format = ModbusValueFormat::MVF_BIN;
                item_panel->UpdatePanel();
                break;
            }
        }
    }
}

void ModbusDataPanel::OnGridLabelLeftClick(wxGridEvent& ev)
{
    int row = ev.GetRow(), col = ev.GetCol();
    if (row == -1 || col == -1)  /* Header */
        return;

    wxGrid* grid = nullptr;
    ModbusItemType* item_list = nullptr;
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    if (m_coil && ev.GetEventObject() == dynamic_cast<wxObject*>(m_coil->m_grid))
    {
        grid = m_coil->m_grid;
        item_list = &modbus_handler->m_coils;
    }
    else if (m_input && ev.GetEventObject() == dynamic_cast<wxObject*>(m_input->m_grid))
    {
        grid = m_input->m_grid;
        item_list = &modbus_handler->m_inputStatus;
    }
    else if (m_holding && ev.GetEventObject() == dynamic_cast<wxObject*>(m_holding->m_grid))
    {
        grid = m_holding->m_grid;
        item_list = &modbus_handler->m_Holding;
    }
    else if (m_inputReg && ev.GetEventObject() == dynamic_cast<wxObject*>(m_inputReg->m_grid))
    {
        grid = m_inputReg->m_grid;
        item_list = &modbus_handler->m_Input;
    }

    if(grid != nullptr && item_list != nullptr)
    {
        wxPoint pos = wxGetMousePosition();
        wxWindow* w = wxFindWindowAtPoint(pos);
        const auto index = GetItemIndexForGridRow(grid == m_coil->m_grid ? m_coil :
            grid == m_input->m_grid ? m_input : grid == m_holding->m_grid ? m_holding : m_inputReg,
            *item_list, row);
        if(!index)
            return;
        auto& item = item_list->at(*index);

        wxRect size(wxSize(100, 100));
        if (!item->m_Desc.empty())
        {
            tip = new wxTipWindow(grid, item->m_Desc, 100, &tip, &size);
            tip->Show();
        }
    }
    ev.Skip();
}

void ModbusDataPanel::OnGridLabelRightClick(wxGridEvent& ev)
{
    if (ev.GetEventObject() == dynamic_cast<wxObject*>(m_holding->m_grid))
    {
        wxMenu menu;
        menu.Append(ID_ModbusEditFavourites, "&Edit favourites")->SetBitmap(wxArtProvider::GetBitmap(wxART_FOLDER, wxART_OTHER, FromDIP(wxSize(14, 14))));
        int ret = GetPopupMenuSelectionFromUser(menu);
        switch (ret)
        {
            case ID_ModbusEditFavourites:
            {
                std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
                wxTextEntryDialog d(this, "Enter default favourite level for modbus list", "Default favourite level");
                d.SetValue(std::to_string(modbus_handler->GetFavouriteLevel()));
                int ret = d.ShowModal();
                if (ret == wxID_OK)
                {
                    uint8_t favourite_level = 0;
                    try
                    {
                        favourite_level = std::stoi(d.GetValue().ToStdString());
                    }
                    catch (const std::exception& e)
                    {
                        LOG(LogLevel::Warning, "stoi exception: {}", e.what());
                    }
                    modbus_handler->SetFavouriteLevel(favourite_level);

                    m_holding->UpdatePanel();
                }
                break;
            }
        }
    }
    ev.Skip();
}

void ModbusDataPanel::OnKeyDown(wxKeyEvent& evt)
{
    if (evt.ControlDown())
    {
        switch (evt.GetKeyCode())
        {
            case 'F':
            {
                wxWindow* focus = wxWindow::FindFocus();
                if (focus == m_holding->m_grid)
                {
                    wxTextEntryDialog d(this, "Enter field name for what you want to filter", "Search for frame");
                    d.SetValue(m_holding->search_pattern);
                    int ret = d.ShowModal();
                    if (ret == wxID_OK)
                    {
                        m_holding->search_pattern = d.GetValue().ToStdString();
                        m_holding->UpdatePanel();
                    }
                    return;
                }
            }
        }
    }
    evt.Skip();
}

void ModbusDataPanel::OnSize(wxSizeEvent& event)
{
    event.Skip(true);
}

void ModbusDataPanel::On10MsTimer()
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    if (modbus_handler->IsEnabled())
    {
        const auto connection_state = modbus_handler->GetSerial().GetConnectionState();
        if (connection_state == SerialPortConnectionState::Connected)
        {
            m_ConnectionStatus->SetLabelText("Status: Connected");
            m_ConnectionStatus->SetForegroundColour(*wxGREEN);
        }
        else
        {
            if (connection_state == SerialPortConnectionState::Connecting)
            {
                m_ConnectionStatus->SetLabelText("Status: Connecting");
                m_ConnectionStatus->SetForegroundColour(wxColour(220, 140, 0));
            }
            else if (connection_state == SerialPortConnectionState::Error)
            {
                m_ConnectionStatus->SetLabelText("Status: Error");
                m_ConnectionStatus->SetForegroundColour(*wxRED);
            }
            else
            {
                m_ConnectionStatus->SetLabelText("Status: Disconnected");
                m_ConnectionStatus->SetForegroundColour(*wxBLACK);
            }
        }
    }

    for(ModbusItemPanel* panel : { m_coil, m_input, m_holding, m_inputReg })
        if(panel)
            panel->ApplyPendingChanges();

    if(m_GraphFrame && m_GraphFrame->IsShown())
    {
        static auto last_sample = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if(now - last_sample >= 100ms)
        {
            m_GraphFrame->RecordSamples(modbus_handler->m_Holding);
            last_sample = now;
        }
    }
}

ModbusLogPanel::ModbusLogPanel(wxWindow* parent) :
    wxPanel(parent, wxID_ANY)
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    modbus_handler->SetValueObserver(this);

    wxBoxSizer* v_sizer = new wxBoxSizer(wxVERTICAL);

    wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);
    m_RecordingStart = new wxButton(this, wxID_ANY, "Record", wxDefaultPosition, wxDefaultSize);
    m_RecordingStart->SetToolTip("Start recording for received & sent Modbus frames");
    m_RecordingStart->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(true, false);
        });
    h_sizer->Add(m_RecordingStart);

    m_RecordingPause = new wxButton(this, wxID_ANY, "Pause", wxDefaultPosition, wxDefaultSize);
    m_RecordingPause->SetToolTip("Suspend recording for received & sent Modbus frames");
    m_RecordingPause->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(false, true);
        });
    h_sizer->Add(m_RecordingPause);

    m_RecordingStop = new wxButton(this, wxID_ANY, "Stop", wxDefaultPosition, wxDefaultSize);
    m_RecordingStop->SetToolTip("Suspend recording for received & sent Modbus frames, clear everything");
    m_RecordingStop->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>&modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(false, false);
            inserted_until = 0;
        });
    h_sizer->Add(m_RecordingStop);

    m_RecordingClear = new wxButton(this, wxID_ANY, "Clear", wxDefaultPosition, wxDefaultSize);
    m_RecordingClear->SetToolTip("Clear recording and reset frame counters");
    m_RecordingClear->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            ClearRecordingsFromGrid();

            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ClearRecording();
        });
    h_sizer->Add(m_RecordingClear);

    m_AutoScrollBtn = new wxButton(this, wxID_ANY, wxT("Toggle auto-scroll"), wxDefaultPosition, wxDefaultSize, 0);
    m_AutoScrollBtn->SetToolTip("Toggle auto-scroll");
    m_AutoScrollBtn->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            m_AutoScroll ^= 1;
            if(m_AutoScroll)
                m_AutoScrollBtn->SetBackgroundColour(wxNullColour);
            else
                m_AutoScrollBtn->SetBackgroundColour(*wxRED);
        });
    h_sizer->AddSpacer(35);
    h_sizer->Add(m_AutoScrollBtn);

    v_sizer->Add(h_sizer);

    wxBoxSizer* h_sizer2 = new wxBoxSizer(wxHORIZONTAL);
    m_RecordingSave = new wxButton(this, wxID_ANY, "Save log", wxDefaultPosition, wxDefaultSize);
    m_RecordingSave->SetToolTip("Save recording to file");
    m_RecordingSave->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
#ifdef _WIN32
            const auto now = std::chrono::current_zone()->to_local(std::chrono::system_clock::now());

            if(!std::filesystem::exists("Modbus"))
                std::filesystem::create_directory("Modbus");
            std::string log_format = std::format("Modbus/ModbusLog_{:%Y.%m.%d_%H_%M_%OS}.csv", now);
            std::filesystem::path p(log_format);

            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->SaveRecordingToFile(p);
#endif
        });
    h_sizer2->Add(m_RecordingSave);

    v_sizer->Add(h_sizer2);

    static_box = new wxStaticBoxSizer(wxHORIZONTAL, this, "&Log :: TX: 0, RX: 0, Err: 0 - Total: 0");
    static_box->GetStaticBox()->SetFont(static_box->GetStaticBox()->GetFont().Bold());
    static_box->GetStaticBox()->SetForegroundColour(*wxBLUE);

    m_grid = new wxGrid(this, wxID_ANY, wxDefaultPosition, wxSize(800, 600), 0);

    // Grid
    m_grid->CreateGrid(1, ModbusLogGridCol::ModbusLog_Max);
    m_grid->EnableEditing(true);
    m_grid->EnableGridLines(true);
    m_grid->EnableDragGridSize(false);
    m_grid->SetMargins(0, 0);

    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_Time, "Time");
    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_Direction, "Dir");
    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_FCode, "FC");
    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_DataSize, "Size");
    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_ErrorType, "Err");
    m_grid->SetColLabelValue(ModbusLogGridCol::ModbusLog_Data, "Data");

    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_Time, 50);
    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_Direction, 30);
    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_FCode, 20);
    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_DataSize, 30);
    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_ErrorType, 70);
    m_grid->SetColSize(ModbusLogGridCol::ModbusLog_Data, 550);

    // Columns
    m_grid->EnableDragColMove(true);
    m_grid->EnableDragColSize(true);
    m_grid->SetColLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    m_grid->SetSelectionMode(wxGrid::wxGridSelectionModes::wxGridSelectRows);

    // Rows
    m_grid->EnableDragRowSize(true);
    m_grid->SetRowLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);
    m_grid->SetRowLabelSize(40);

    static_box->Add(m_grid);
    v_sizer->Add(static_box, wxSizerFlags(1).Top().Expand());

    SetSizer(v_sizer);
    Show();
}

ModbusLogPanel::~ModbusLogPanel()
{
    if(wxGetApp().modbus_handler)
        wxGetApp().modbus_handler->SetValueObserver(nullptr);
}

ModbusSpecialRegisterPanel::ModbusSpecialRegisterPanel(wxWindow* parent) :
    wxPanel(parent, wxID_ANY)
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    //modbus_handler->SetValueObserver(this);

    wxBoxSizer* v_sizer = new wxBoxSizer(wxVERTICAL);
    wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);
    m_RecordingStart = new wxButton(this, wxID_ANY, "Record", wxDefaultPosition, wxDefaultSize);
    m_RecordingStart->SetToolTip("Start recording for received & sent Modbus frames");
    m_RecordingStart->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(true, false);
        });
    h_sizer->Add(m_RecordingStart);

    m_RecordingPause = new wxButton(this, wxID_ANY, "Pause", wxDefaultPosition, wxDefaultSize);
    m_RecordingPause->SetToolTip("Suspend recording for received & sent Modbus frames");
    m_RecordingPause->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(false, true);
        });
    h_sizer->Add(m_RecordingPause);

    m_RecordingStop = new wxButton(this, wxID_ANY, "Stop", wxDefaultPosition, wxDefaultSize);
    m_RecordingStop->SetToolTip("Suspend recording for received & sent Modbus frames, clear everything");
    m_RecordingStop->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ToggleRecording(false, false);
            inserted_until = 0;
        });
    h_sizer->Add(m_RecordingStop);

    m_RecordingClear = new wxButton(this, wxID_ANY, "Clear", wxDefaultPosition, wxDefaultSize);
    m_RecordingClear->SetToolTip("Clear recording and reset frame counters");
    m_RecordingClear->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            ClearRecordingsFromGrid();

            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->ClearRecording();
        });
    h_sizer->Add(m_RecordingClear);

    m_AutoScrollBtn = new wxButton(this, wxID_ANY, wxT("Toggle auto-scroll"), wxDefaultPosition, wxDefaultSize, 0);
    m_AutoScrollBtn->SetToolTip("Toggle auto-scroll");
    m_AutoScrollBtn->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event)
        {
            m_AutoScroll ^= 1;
            if(m_AutoScroll)
                m_AutoScrollBtn->SetBackgroundColour(wxNullColour);
            else
                m_AutoScrollBtn->SetBackgroundColour(*wxRED);
        });
    h_sizer->AddSpacer(35);
    h_sizer->Add(m_AutoScrollBtn);

    v_sizer->Add(h_sizer);

    wxBoxSizer* h_sizer2 = new wxBoxSizer(wxHORIZONTAL);
    m_RecordingSave = new wxButton(this, wxID_ANY, "Save log", wxDefaultPosition, wxDefaultSize);
    m_RecordingSave->SetToolTip("Save special recording to file");
    m_RecordingSave->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
#ifdef _WIN32
            const auto now = std::chrono::current_zone()->to_local(std::chrono::system_clock::now());

            if(!std::filesystem::exists("Modbus"))
                std::filesystem::create_directory("Modbus");
            std::string log_format = std::format("Modbus/ModbusSpecialLog_{:%Y.%m.%d_%H_%M_%OS}.csv", now);
            std::filesystem::path p(log_format);

            std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
            modbus_handler->SaveSpecialRecordingToFile(p);
#endif
        });
    h_sizer2->Add(m_RecordingSave);

    v_sizer->Add(h_sizer2);

    static_box = new wxStaticBoxSizer(wxHORIZONTAL, this, "&Log :: TX: 0, RX: 0, Err: 0 - Total: 0");
    static_box->GetStaticBox()->SetFont(static_box->GetStaticBox()->GetFont().Bold());
    static_box->GetStaticBox()->SetForegroundColour(*wxBLUE);

    m_grid = new wxGrid(this, wxID_ANY, wxDefaultPosition, wxSize(800, 600), 0);

    // Grid
    m_grid->CreateGrid(1, ModbusSpecialRegisterCol::ModbusSpec_Max);
    m_grid->EnableEditing(true);
    m_grid->EnableGridLines(true);
    m_grid->EnableDragGridSize(false);
    m_grid->SetMargins(0, 0);

    m_grid->SetColLabelValue(ModbusSpecialRegisterCol::ModbusSpec_Time, "Time");
    m_grid->SetColLabelValue(ModbusSpecialRegisterCol::ModbusSpec_DataHex, "Hex");
    m_grid->SetColLabelValue(ModbusSpecialRegisterCol::ModbusSpec_Data, "Data");

    m_grid->SetColSize(ModbusSpecialRegisterCol::ModbusSpec_Time, 50);
    m_grid->SetColSize(ModbusSpecialRegisterCol::ModbusSpec_DataHex, 300);
    m_grid->SetColSize(ModbusSpecialRegisterCol::ModbusSpec_Data, 300);

    // Columns
    m_grid->EnableDragColMove(true);
    m_grid->EnableDragColSize(true);
    m_grid->SetColLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    m_grid->SetSelectionMode(wxGrid::wxGridSelectionModes::wxGridSelectRows);

    // Rows
    m_grid->EnableDragRowSize(true);
    m_grid->SetRowLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);
    m_grid->SetRowLabelSize(40);
    m_grid->GetGridWindow()->SetDoubleBuffered(true);

    static_box->Add(m_grid);
    v_sizer->Add(static_box, wxSizerFlags(1).Top().Expand());

    SetSizer(v_sizer);
    Show();
}

void ModbusSpecialRegisterPanel::On10MsTimer()
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    if(!modbus_handler->FrameLog().Events().empty())
    {
        if(m_grid->GetNumberRows() > modbus_handler->FrameLog().Events().size())
        {
            ClearRecordingsFromGrid();
        }

        if(!is_something_inserted)
            inserted_until = 0;

        auto it = modbus_handler->FrameLog().Events().begin();
        std::advance(it, inserted_until);
        if(it == modbus_handler->FrameLog().Events().end())
        {
            //DBG("shit happend");
            return;
        }

        if(it != modbus_handler->FrameLog().Events().end())
        {
            for(; it != modbus_handler->FrameLog().Events().end(); ++it)
            {
                AppendLog((*it)->last_execution, (*it)->data);
                inserted_until++;
            }
            //inserted_until = std::distance(can_handler->m_LogEntries.begin(), it);
            is_something_inserted = true;
        }
    }

}

void ModbusSpecialRegisterPanel::OnKeyDown(wxKeyEvent& evt)
{

}

void ModbusSpecialRegisterPanel::AppendLog(std::chrono::steady_clock::time_point t1, const std::vector<uint16_t>& data)
{
    int num_rows = m_grid->GetNumberRows();
    if(num_rows <= cnt)
        m_grid->AppendRows(1);

    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    uint64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - modbus_handler->GetStartTime()).count();
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusSpecialRegisterCol::ModbusSpec_Time), wxString::Format("%.3lf", static_cast<double>(elapsed) / 1000.0));

    std::string hex;
    utils::ConvertHexBufferToString(data, hex);
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusSpecialRegisterCol::ModbusSpec_DataHex), hex);

    uint16_t error_id = data[8];
    std::string data_str;
    uint32_t time_time = data[1] | data[0] << 16;
    uint32_t time_date = data[3] | data[2] << 16;

    int hour = time_time / 10000;
    int minute = (time_time / 100) % 100;
    int second = time_time % 100;

    int year = time_date % 100;
    int month = (time_date / 100) % 100;
    int day = time_date / 10000;

    data_str += std::format("{:04}.{:02}.{:02} {:02}:{:02}:{:02} - ", 2000 + year, month, day, hour, minute, second);
    switch(error_id)
    {
        case 100:
        {
            data_str += std::format("SpecialError1");
            break;
        }
        default:
        {
            data_str += std::format("Error: {} - {}, {}, {}, {}", error_id, data[4], data[5], data[6], data[7]);
            break;
        }
    }
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusSpecialRegisterCol::ModbusSpec_Data), data_str);

    for(uint8_t i = 0; i != ModbusSpecialRegisterCol::ModbusSpec_Max; i++)
    {
        m_grid->SetCellBackgroundColour(cnt, i, (cnt % 2) == 0 ? 0xE6E6E6 : 0xFFFFFF);
    }

    m_grid->Update();

    if(m_AutoScroll)
        m_grid->ScrollLines(num_rows);

    cnt++;
}

void ModbusSpecialRegisterPanel::ClearRecordingsFromGrid()
{
    int num_rows = m_grid->GetNumberRows();
    if(num_rows)
        m_grid->DeleteRows(0, num_rows);
    cnt = 0;

    is_something_inserted = false;
    inserted_until = 0;
}

void ModbusSpecialRegisterPanel::OnSize(wxSizeEvent& event)
{
    event.Skip(true);
}

void ModbusLogPanel::AppendLog(std::chrono::steady_clock::time_point& t1, uint8_t direction, uint8_t fcode, uint8_t error, const std::vector<uint8_t>& data)
{
    int num_rows = m_grid->GetNumberRows();
    if(num_rows <= cnt)
        m_grid->AppendRows(1);

    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    uint64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - modbus_handler->GetStartTime()).count();
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_Time), wxString::Format("%.3lf", static_cast<double>(elapsed) / 1000.0));

    std::string hex;
    utils::ConvertHexBufferToString(data, hex);
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_Direction), direction == CAN_LOG_DIR_TX ? "TX" : "RX");
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_FCode), wxString::Format("%X", fcode));

    wxString error_type;
    switch (error)
    {
        case ModbusErrorType::MB_ERR_CRC:
        {
            error_type = "CRC";
            break;
        }
        case ModbusErrorType::MB_ERR_TIMEOUT:
        {
            error_type = "TO";
            break;
        }
        case ModbusErrorType::MB_ERR_ILLEGAL_FUNCTION:
        {
            error_type = "MB_ERR_ILLEGAL_FUNCTION";
            break;
        }
        case ModbusErrorType::MB_ERR_ILLEGAL_DATA_ADDRESS:
        {
            error_type = "MB_ERR_ILLEGAL_DATA_ADDRESS";
            break;
        }
        case ModbusErrorType::MB_ERR_ILLEGAL_DATA_VALUE:
        {
            error_type = "MB_ERR_ILLEGAL_DATA_VALUE";
            break;
        }
        case ModbusErrorType::MB_ERR_SLAVE_DEVICE_FAILURE:
        {
            error_type = "MB_ERR_SLAVE_DEVICE_FAILURE";
            break;
        }
        case ModbusErrorType::MB_ERR_ACK:
        {
            error_type = "MB_ERR_ACK";
            break;
        }
        case ModbusErrorType::MB_ERR_SLAVE_DEVICE_BUSY:
        {
            error_type = "MB_ERR_SLAVE_DEVICE_BUSY";
            break;
        }
        case ModbusErrorType::MB_ERR_NAK:
        {
            error_type = "MB_ERR_NAK";
            break;
        }
        case ModbusErrorType::MB_ERR_MEMORY_PARITY_ERROR:
        {
            error_type = "MB_ERR_MEMORY_PARITY_ERROR";
            break;
        }
        case ModbusErrorType::MB_ERR_GATEWAY_UNAVAILABLE:
        {
            error_type = "MB_ERR_GATEWAY_UNAVAILABLE";
            break;
        }
        case ModbusErrorType::MB_ERR_GATEWAY_TARGET_FAILED:
        {
            error_type = "MB_ERR_GATEWAY_TARGET_FAILED";
            break;
        }
    }
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_Data), hex + " " + error_type);

    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_ErrorType), error_type);
    m_grid->SetCellValue(wxGridCellCoords(cnt, ModbusLogGridCol::ModbusLog_DataSize), wxString::Format("%lld", data.size()));

    if(m_AutoScroll)
        m_grid->ScrollLines(num_rows);

    for(uint8_t i = 0; i != ModbusLogGridCol::ModbusLog_Max; i++)
    {
        m_grid->SetReadOnly(cnt, i, true);

        if(error == MB_ERR_OK)
            m_grid->SetCellBackgroundColour(cnt, i, (direction == CAN_LOG_DIR_RX) ? 0xE6E6E6 : 0xFFFFFF);
        else
            m_grid->SetCellBackgroundColour(cnt, i, *wxRED);
    }

    cnt++;
}

void ModbusLogPanel::OnMaxEntriesReached()
{
    ClearRecordingsFromGrid();
}

void ModbusLogPanel::RefreshItems()
{
    if(!wxIsMainThread())
    {
        CallAfter(&ModbusLogPanel::RefreshItems);
        return;
    }

    auto& handler = wxGetApp().modbus_handler;
    if (!handler) return;

    std::scoped_lock state_lock(handler->m);

    ModbusMasterPanel* parent = dynamic_cast<ModbusMasterPanel*>(GetParent());
    if (!parent || !parent->data_panel) return;

    auto refreshPanel = [](ModbusItemPanel* panel, const ModbusItemType& items)
    {
        if (!panel) return;
        for (const auto& item : items)
        {
            for (int j = 0; j < (int)panel->m_items.size(); j++)
            {
                if (panel->m_items[j]->m_Name == item->m_Name)
                {
                    panel->UpdateItem(0, j, item.get());
                    break;
                }
            }
        }
    };

    refreshPanel(parent->data_panel->m_holding, handler->m_Holding);
    refreshPanel(parent->data_panel->m_coil, handler->m_coils);
}

void ModbusLogPanel::QueueValueChanges(IModbusValueObserver::Table table, const std::vector<uint8_t>& rows)
{
    m_pendingValueChanges[static_cast<size_t>(table)].Add(rows);
}

void ModbusLogPanel::ClearRecordingsFromGrid()
{
    int num_rows = m_grid->GetNumberRows();
    if(num_rows)
        m_grid->DeleteRows(0, num_rows);
    cnt = 0;

    is_something_inserted = false;
    inserted_until = 0;
}

void ModbusLogPanel::On10MsTimer()
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;

    if(auto* parent = dynamic_cast<ModbusMasterPanel*>(GetParent()); parent && parent->data_panel)
    {
        const std::array<ModbusItemPanel*, 4> panels = {
            parent->data_panel->m_coil, parent->data_panel->m_input,
            parent->data_panel->m_holding, parent->data_panel->m_inputReg
        };
        for(size_t index = 0; index < panels.size(); ++index)
            if(panels[index])
                panels[index]->QueueChanges(m_pendingValueChanges[index].Take());
    }

    static uint64_t last_tx_cnt = 0, last_rx_cnt = 0, last_err_cnt = 0;
    if(last_tx_cnt != modbus_handler->GetTxFrameCount() || last_rx_cnt != modbus_handler->GetRxFrameCount() || last_err_cnt != modbus_handler->GetErrFrameCount())
    {
        static_box->GetStaticBox()->SetLabelText(wxString::Format("Log :: TX: %lld, RX: %lld, ERR: %lld, Total: %lld", modbus_handler->GetTxFrameCount(), modbus_handler->GetRxFrameCount(),
            modbus_handler->GetErrFrameCount(), modbus_handler->GetTxFrameCount() + modbus_handler->GetRxFrameCount()));
    }

    last_tx_cnt = modbus_handler->GetTxFrameCount();
    last_rx_cnt = modbus_handler->GetRxFrameCount();
    last_err_cnt = modbus_handler->GetErrFrameCount();

    if(!modbus_handler->FrameLog().Frames().empty())
    {
        if (m_grid->GetNumberRows() > modbus_handler->FrameLog().Frames().size())
        {
            ClearRecordingsFromGrid();
        }

        if(!is_something_inserted)
            inserted_until = 0;

        auto it = modbus_handler->FrameLog().Frames().begin();
        std::advance(it, inserted_until);
        if(it == modbus_handler->FrameLog().Frames().end())
        {
            //DBG("shit happend");
            return;
        }


        if(it != modbus_handler->FrameLog().Frames().end())
        {
            for(; it != modbus_handler->FrameLog().Frames().end(); ++it)
            {
                AppendLog((*it)->last_execution, (*it)->direction, (*it)->fcode, static_cast<uint8_t>((*it)->error_type), (*it)->data);
                inserted_until++;
            }
            //inserted_until = std::distance(can_handler->m_LogEntries.begin(), it);
            is_something_inserted = true;
        }
    }
}

void ModbusLogPanel::OnSize(wxSizeEvent& event)
{
    event.Skip(true);
}

void ModbusLogPanel::OnKeyDown(wxKeyEvent& evt)
{
    if (evt.ControlDown())
    {
        switch (evt.GetKeyCode())
        {
            case 'C':
            {
                wxWindow* focus = wxWindow::FindFocus();
                if (focus == m_grid)
                {
                    wxArrayInt rows = m_grid->GetSelectedRows();
                    if (rows.empty()) return;

                    wxString str_to_copy;
                    for (auto& row : rows)
                    {
                        for (uint8_t col = 0; col < ModbusLogGridCol::ModbusLog_Max; col++)
                        {
                            str_to_copy += m_grid->GetCellValue(row, col);
                            str_to_copy += '\t';
                        }
                        str_to_copy += '\n';
                    }
                    if (str_to_copy.Last() == '\n')
                        str_to_copy.RemoveLast();

                    if (wxTheClipboard->Open())
                    {
                        wxTheClipboard->SetData(new wxTextDataObject(str_to_copy));
                        wxTheClipboard->Close();
                        MyFrame* frame = TryGetMainFrame();
                        frame->PostNotification(SimpleNotification{SimpleNotificationKind::SelectedLogsCopied});
                    }
                }
                break;
            }
        }
    }
}

ModbusMasterPanel::ModbusMasterPanel(wxWindow* parent)
	: wxPanel(parent, wxID_ANY)
{
    wxSize client_size = GetClientSize();

    m_mgr.SetManagedWindow(this);
	m_notebook = new wxAuiNotebook(this, wxID_ANY, wxPoint(0, 0), wxSize(Settings::Get()->window_size.width - 50, Settings::Get()->window_size.height - 50), wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE | wxAUI_NB_SCROLL_BUTTONS | wxAUI_NB_MIDDLE_CLICK_CLOSE | wxAUI_NB_TAB_EXTERNAL_MOVE | wxNO_BORDER);

    data_panel = new ModbusDataPanel(this);
    log_panel = new ModbusLogPanel(this);
    special_panel = new ModbusSpecialRegisterPanel(this);

    m_notebook->Freeze();
    m_notebook->AddPage(data_panel, "Data", false, wxArtProvider::GetBitmap(wxART_HELP_BOOK, wxART_OTHER, FromDIP(wxSize(16, 16))));
    m_notebook->AddPage(log_panel, "Log", false, wxArtProvider::GetBitmap(wxART_HELP_SETTINGS, wxART_OTHER, FromDIP(wxSize(16, 16))));
    m_notebook->AddPage(special_panel, "Special", false, wxArtProvider::GetBitmap(wxART_HELP_SETTINGS, wxART_OTHER, FromDIP(wxSize(16, 16))));
	m_notebook->Connect(wxEVT_COMMAND_AUINOTEBOOK_PAGE_CHANGED, wxAuiNotebookEventHandler(ModbusMasterPanel::Changeing), NULL, this);
    m_notebook->Split(0, wxLEFT);
    //m_notebook->Split(1, wxDOWN);
    //m_notebook->Split(2, wxDOWN);
    m_notebook->Thaw();
}

ModbusMasterPanel::~ModbusMasterPanel()
{
    m_mgr.UnInit();
}

void ModbusMasterPanel::UpdateSubpanels()
{

}

void ModbusMasterPanel::On10MsTimer()
{
    std::unique_ptr<ModbusEntryHandler>& modbus_handler = wxGetApp().modbus_handler;
    std::scoped_lock lock{ modbus_handler->m };

    if(data_panel)
        data_panel->On10MsTimer();
    if(log_panel)
        log_panel->On10MsTimer();
    if(special_panel)
        special_panel->On10MsTimer();
}

void ModbusMasterPanel::OnSize(wxSizeEvent& event)
{
	event.Skip(true);
}

void ModbusMasterPanel::Changeing(wxAuiNotebookEvent& event)
{
	int sel = event.GetSelection();
	if(sel == 0)
	{
		//comtcp_panel->Update();
	}
}
