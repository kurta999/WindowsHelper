#include "pch.hpp"
#include "GridBuilder.hpp"
#include "MenuCommand.hpp"
#include "ModbusConditionalColors.hpp"
#include "ModbusRegisterValueCodec.hpp"
#include "ModbusCustomCommand.hpp"
#include <wx/dcbuffer.h>
#include <cmath>
#include "MainFrameAccess.hpp"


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

    /* In ModbusLogGridCol order. */
    static constexpr gui::GridColumn kColumns[]{
        { "Time", 50 },  // ModbusLog_Time
        { "Dir", 30 },   // ModbusLog_Direction
        { "FC", 20 },    // ModbusLog_FCode
        { "Size", 30 },  // ModbusLog_DataSize
        { "Err", 70 },   // ModbusLog_ErrorType
        { "Data", 550 }, // ModbusLog_Data
    };
    static_assert(std::size(kColumns) == ModbusLogGridCol::ModbusLog_Max);

    m_grid = gui::BuildGrid(this, gui::GridSpec{
        .size = wxSize(800, 600),
        .initial_rows = 1,
        .columns = kColumns,
        .selection_mode = wxGrid::wxGridSelectRows,
        .default_cell_alignment = false,
        .row_label_width = 40,
    });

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

    /* In ModbusSpecialRegisterCol order. */
    static constexpr gui::GridColumn kColumns[]{
        { "Time", 50 },  // ModbusSpec_Time
        { "Hex", 300 },  // ModbusSpec_DataHex
        { "Data", 300 }, // ModbusSpec_Data
    };
    static_assert(std::size(kColumns) == ModbusSpecialRegisterCol::ModbusSpec_Max);

    m_grid = gui::BuildGrid(this, gui::GridSpec{
        .size = wxSize(800, 600),
        .initial_rows = 1,
        .columns = kColumns,
        .selection_mode = wxGrid::wxGridSelectRows,
        .default_cell_alignment = false,
        .row_label_width = 40,
        .double_buffered = true,
    });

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

    ModbusMasterPanel* parent = dynamic_cast<ModbusMasterPanel*>(GetParent());
    if (!parent || !parent->data_panel) return;

    /* This used to take the handler's model lock here and then match every item
       against every grid row by name - the only call site in the panel that
       remembered to lock at all. Each row now re-renders itself through the
       handler, which locks per read, so the quadratic name match is gone with
       the manual lock. */
    for(ModbusItemPanel* panel : { parent->data_panel->m_holding, parent->data_panel->m_coil })
    {
        if(panel)
            panel->RefreshItemValues(false);
    }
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
                        PostAppNotification(SimpleNotification{SimpleNotificationKind::SelectedLogsCopied});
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
    /* This used to hold the handler's model lock for the whole tick, which
       blocked the polling worker for the length of three panel repaints. Each
       read now takes the lock for exactly as long as it needs it. */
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

