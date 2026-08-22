#include "pch.hpp"
#include "../MainFrameAccess.hpp"
#include "../GridBuilder.hpp"
#include "../MenuCommand.hpp"

wxBEGIN_EVENT_TABLE(CanSenderPanel, wxPanel)
EVT_SIZE(CanSenderPanel::OnSize)
EVT_GRID_CELL_CHANGED(CanSenderPanel::OnCellValueChanged)
/*
EVT_GRID_CELL_LEFT_CLICK(CanSenderPanel::OnCellLeftClick)
EVT_GRID_CELL_LEFT_DCLICK(CanSenderPanel::OnCellLeftDoubleClick)
*/
EVT_GRID_CELL_RIGHT_CLICK(CanSenderPanel::OnCellRightClick)
EVT_GRID_LABEL_RIGHT_CLICK(CanSenderPanel::OnGridLabelRightClick)
EVT_CHAR_HOOK(CanSenderPanel::OnKeyDown)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(CanSenderEditDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, CanSenderEditDialog::OnApply)
wxEND_EVENT_TABLE()

namespace
{
// !\brief The CAN frame ID held by a grid row, or nothing when that cell does
// not contain a hexadecimal number.
//
// This was `std::stoi(grid->GetCellValue(row, Sender_Id).ToStdString(), nullptr, 16)`
// written out at thirteen call sites. The ID column is user-editable and
// std::stoi throws on input it cannot parse, so each of those thirteen could
// take a std::invalid_argument straight out of a wxWidgets event handler. It
// also stopped at the first bad character, so "12G" silently became 0x12 and
// the operation ran against the wrong frame.
[[nodiscard]] std::optional<uint32_t> FrameIdAt(wxGrid* grid, int row)
{
    if(grid == nullptr || row < 0 || row >= grid->GetNumberRows())
        return std::nullopt;

    std::string text = grid->GetCellValue(row, CanSenderGridCol::Sender_Id).ToStdString();
    boost::algorithm::trim(text);

    std::string_view digits{ text };
    if(digits.starts_with("0x") || digits.starts_with("0X"))
        digits.remove_prefix(2);
    if(digits.empty())
        return std::nullopt;

    uint32_t frame_id = 0;
    const char* const end = digits.data() + digits.size();
    const auto result = std::from_chars(digits.data(), end, frame_id, 16);
    if(result.ec != std::errc{} || result.ptr != end)
        return std::nullopt;

    return frame_id;
}
}

CanSenderPanel::CanSenderPanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY)
{
    wxBoxSizer* bSizer1 = new wxBoxSizer(wxVERTICAL);

    m_BitfieldEditor = new BitEditorDialog(this);
    m_LogForFrame = new CanLogForFrameDialog(this);
    m_UdsRawDialog = new CanUdsRawDialog(this);
    m_StyleEditDialog = new CanSenderEditDialog(this);

    {
        static_box_rx = new wxStaticBoxSizer(wxHORIZONTAL, this, "&Receive");
        static_box_rx->GetStaticBox()->SetFont(static_box_rx->GetStaticBox()->GetFont().Bold());
        static_box_rx->GetStaticBox()->SetForegroundColour(*wxBLUE);

        can_grid_rx = new CanGridRx(this);

        can_grid_rx->m_grid->DeleteRows(0, can_grid_rx->m_grid->GetNumberRows());
        can_grid_rx->cnt = 0;

        static_box_rx->Add(can_grid_rx->m_grid, 0, wxALL, 5);
        bSizer1->Add(static_box_rx, wxSizerFlags(0).Top());
    }

    {
        static_box_tx = new wxStaticBoxSizer(wxHORIZONTAL, this, "&Transmit");
        static_box_tx->GetStaticBox()->SetFont(static_box_tx->GetStaticBox()->GetFont().Bold());
        static_box_tx->GetStaticBox()->SetForegroundColour(*wxBLUE);

        can_grid_tx = new CanGrid(this);
        RefreshTx();

        Bind(wxEVT_CHAR_HOOK, &CanSenderPanel::OnKeyDown, this);

        static_box_tx->Add(can_grid_tx->m_grid, 0, wxALL, 5);
        bSizer1->Add(static_box_tx, 0, wxALL, 5);

        wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);
        m_SingleShot = new wxButton(this, wxID_ANY, "One Shot", wxDefaultPosition, wxDefaultSize);
        m_SingleShot->SetToolTip("Single shot mode for selected CAN frame (or force sending if it's sent periodically)");
        m_SingleShot->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                for(auto& i : rows)
                {
                    CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    entry->single_shot = true;
                    //m_grid->SetCellBackgroundColour(i, 0, *wxGREEN);
                }
            });
        h_sizer->Add(m_SingleShot);

        m_SendSelected = new wxButton(this, wxID_ANY, "Send selected", wxDefaultPosition, wxDefaultSize);
        m_SendSelected->SetToolTip("Start sending selected CAN frames (which period isn't 0)");
        m_SendSelected->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                for(auto& i : rows)
                {
                    CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    entry->single_shot = false;
                    entry->send = true;
                }
            });
        h_sizer->Add(m_SendSelected);

        m_StopSelected = new wxButton(this, wxID_ANY, "Stop selected", wxDefaultPosition, wxDefaultSize);
        m_StopSelected->SetToolTip("Stop sending selected CAN frames (which period isn't 0)");
        m_StopSelected->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                for(auto& i : rows)
                {
                    CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    entry->single_shot = false;
                    entry->send = false;
                }
            });
        h_sizer->Add(m_StopSelected);

        m_SendAll = new wxButton(this, wxID_ANY, "Send All", wxDefaultPosition, wxDefaultSize);
        m_SendAll->SetToolTip("Start send all CAN frame (which period isn't 0)");
        m_SendAll->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                wxGrid* m_grid = can_grid_tx->m_grid;

                for(auto& i : can_grid_tx->grid_to_entry)
                {
                    i.second->single_shot = false;
                    i.second->send = true;
                }
            });
        h_sizer->Add(m_SendAll);

        m_StopAll = new wxButton(this, wxID_ANY, "Stop All", wxDefaultPosition, wxDefaultSize);
        m_StopAll->SetToolTip("Stop all CAN frame");
        m_StopAll->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                wxGrid* m_grid = can_grid_tx->m_grid;

                for(auto& i : can_grid_tx->grid_to_entry)
                {
                    i.second->single_shot = false;
                    i.second->send = false;
                }
            });
        h_sizer->Add(m_StopAll);

        m_Add = new wxButton(this, wxID_ANY, "Add", wxDefaultPosition, wxDefaultSize);
        m_Add->SetToolTip("Add CAN frame below selection");
        m_Add->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty() || rows.size() > 1) return;

                std::unique_ptr<CanTxEntry> entry = std::make_unique<CanTxEntry>();
                entry->data = { 0, 0, 0, 0, 0, 0, 0, 0 };
                entry->id = 0x123;

                /* Choosing a free frame ID and inserting under it has to be one
                   critical section: the search used to run unlocked, so two
                   frames could be handed the same ID. */
                can_handler->WithModel([&](CanEntryHandler::Model& model)
                {
                    while(std::ranges::any_of(model.tx_entries,
                        [frame_id = entry->id](const auto& item) { return item && item->id == frame_id; }))
                    {
                        entry->id++;
                    }
                    can_grid_tx->AddRow(entry);
                    model.tx_entries.insert(model.tx_entries.begin() + (rows[0] + 1), std::move(entry));
                });

                RefreshTx();
                m_grid->SelectRow(rows[0] + 1);
            });
        h_sizer->Add(m_Add);

        m_Copy = new wxButton(this, wxID_ANY, "Copy", wxDefaultPosition, wxDefaultSize);
        m_Copy->SetToolTip("Copy selected CAN frame(s) to the end of TX list");
        m_Copy->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                for(auto& i : rows)
                {
                    const CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    std::unique_ptr<CanTxEntry> new_entry = std::make_unique<CanTxEntry>(entry->Duplicate());
                    can_grid_tx->AddRow(new_entry);
                    can_handler->WithModel([&](CanEntryHandler::Model& model)
                        { model.tx_entries.push_back(std::move(new_entry)); });
                }
                m_grid->SelectRow(m_grid->GetNumberRows() - 1);
            });
        h_sizer->Add(m_Copy);

        wxSize ret_size = m_Copy->GetSize();
        m_MoveUp = new wxButton(this, wxID_ANY, "Move Up", wxDefaultPosition, wxDefaultSize);
        //m_MoveUp = new wxBitmapButton(this, wxID_ANY, wxArtProvider::GetBitmap(wxART_GO_UP, wxART_OTHER, FromDIP(wxSize(75, 16))));
        m_MoveUp->SetToolTip("Move Up selected TX entry");
        m_MoveUp->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                int selection = m_grid->GetNumberRows() - 1;
                for(auto& i : rows)
                {
                    uint32_t frame_id = std::stoi(can_grid_tx->m_grid->GetCellValue(wxGridCellCoords(i, CanSenderGridCol::Sender_Id)).ToStdString(), nullptr, 16);
                    const CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    can_handler->WithModel([&](CanEntryHandler::Model& model)
                    {
                        auto& tx = model.tx_entries;
                        if(tx.empty())
                            return;

                        if(tx.front()->id == frame_id)
                        {
                            std::rotate(tx.begin(), tx.begin() + 1, tx.end());
                        }
                        else
                        {
                            uint32_t frame_id_new = std::stoi(can_grid_tx->m_grid->GetCellValue(wxGridCellCoords(i - 1, CanSenderGridCol::Sender_Id)).ToStdString(), nullptr, 16);
                            auto this_entry = std::ranges::find_if(tx, [&frame_id](const auto& item) { return item->id == frame_id; });
                            auto new_entry = std::ranges::find_if(tx, [&frame_id_new](const auto& item) { return item->id == frame_id_new; });
                            if(this_entry == tx.end() || new_entry == tx.end())
                                return;

                            std::iter_swap(this_entry, new_entry);
                            selection = std::distance(tx.begin(), new_entry);
                        }
                    });
                }

                RefreshTx();
                m_grid->SelectRow(selection);
            });
        h_sizer->Add(m_MoveUp);

        m_MoveDown = new wxButton(this, wxID_ANY, "Move Down", wxDefaultPosition, wxDefaultSize);
        m_MoveDown->SetToolTip("Move Down selected TX entry");
        m_MoveDown->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                int selection = 0;
                for(auto& i : rows)
                {
                    uint32_t frame_id = std::stoi(can_grid_tx->m_grid->GetCellValue(wxGridCellCoords(i, CanSenderGridCol::Sender_Id)).ToStdString(), nullptr, 16);
                    const CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    can_handler->WithModel([&](CanEntryHandler::Model& model)
                    {
                        auto& tx = model.tx_entries;
                        if(tx.empty())
                            return;

                        if(tx.back()->id == frame_id)
                        {
                            std::rotate(tx.rbegin(), tx.rbegin() + 1, tx.rend());
                        }
                        else
                        {
                            uint32_t frame_id_new = std::stoi(can_grid_tx->m_grid->GetCellValue(wxGridCellCoords(i + 1, CanSenderGridCol::Sender_Id)).ToStdString(), nullptr, 16);
                            auto this_entry = std::ranges::find_if(tx, [&frame_id](const auto& item) { return item->id == frame_id; });
                            auto new_entry = std::ranges::find_if(tx, [&frame_id_new](const auto& item) { return item->id == frame_id_new; });
                            if(this_entry == tx.end() || new_entry == tx.end())
                                return;

                            std::iter_swap(this_entry, new_entry);
                            selection = std::distance(tx.begin(), new_entry);
                        }
                    });
                }

                RefreshTx();
                m_grid->SelectRow(selection);
            });
        h_sizer->Add(m_MoveDown);

        m_Delete = new wxButton(this, wxID_ANY, "Delete", wxDefaultPosition, wxDefaultSize);
        m_Delete->SetToolTip("Delete selected CAN frame(s) from TX list");
        m_Delete->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxGrid* m_grid = can_grid_tx->m_grid;

                wxArrayInt rows = m_grid->GetSelectedRows();
                if(rows.empty()) return;

                for(auto& i : rows)
                {
                    uint32_t frame_id = std::stoi(can_grid_tx->m_grid->GetCellValue(wxGridCellCoords(i, CanSenderGridCol::Sender_Id)).ToStdString(), nullptr, 16);
                    const CanTxEntry* entry = can_grid_tx->grid_to_entry[i];
                    {
                        can_handler->WithModel([frame_id](CanEntryHandler::Model& model)
                            { std::erase_if(model.tx_entries, [frame_id](auto& item) { return item->id == frame_id; }); });
                    }
                }

                RefreshTx();
            });
        h_sizer->Add(m_Delete);

        RefreshGuiIconsBasedOnSettings();

        bSizer1->Add(h_sizer);
        bSizer1->AddSpacer(1);

        wxBoxSizer* h_sizer_2 = new wxBoxSizer(wxHORIZONTAL);

        m_SendDataFrame = new wxButton(this, wxID_ANY, "Send Data Frame", wxDefaultPosition, wxDefaultSize);
        m_SendDataFrame->SetToolTip("Send custom Data Frame without adding it to the list");
        m_SendDataFrame->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxTextEntryDialog d(this, "Enter data to send\nExample: [FrameID] [Byte1] [Byte2] [ByteX] ...", "Send Data Frame");
                if(!m_LastDataInput.empty())
                    d.SetValue(m_LastDataInput);
                int ret = d.ShowModal();
                if(ret == wxID_OK)
                {
                    m_LastDataInput = d.GetValue().ToStdString();

                    uint32_t frame_id = 0;
                    char hex[MAX_ISOTP_FRAME_LEN] = {};
                    int ret = sscanf(m_LastDataInput.c_str(), "%x%*c%4095[^\n]", &frame_id, hex);
                    if(ret == 2)
                    {
                        std::string hex_str(hex);
                        char byte_array[MAX_ISOTP_FRAME_LEN] = {};

                        boost::algorithm::erase_all(hex_str, " ");
                        const auto decoded = utils::ConvertHexStringToBuffer(hex_str, std::span{ byte_array });
                        if(!decoded)
                        {
                            LOG(LogLevel::Error, "Not sending Data Frame: '{}' is not valid hex", hex_str);
                            return;
                        }

                        /* Length comes from the decoded byte count, never from the
                           input string - otherwise a failed decode would put
                           uninitialised stack bytes on the bus. */
                        const uint16_t len = static_cast<uint16_t>(*decoded);
                        can_handler->SendDataFrame(frame_id,
                            std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(byte_array), len});
                        LOG(LogLevel::Notification, "Sending Data Frame, ID: {:X}, Len: {}", frame_id, len);
                    }
                    else
                    {
                        LOG(LogLevel::Notification, "Invalid data format for Data Frame");
                    }

                }
            });

        h_sizer_2->Add(m_SendDataFrame);
        //h_sizer_2->AddSpacer(100);

        m_SendIsoTp = new wxButton(this, wxID_ANY, "Send ISO-TP", wxDefaultPosition, wxDefaultSize);
        m_SendIsoTp->SetToolTip("Send ISO-TP data frame");
        m_SendIsoTp->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                m_UdsRawDialog->ShowDialog();
            });
        h_sizer_2->Add(m_SendIsoTp);

        bSizer1->Add(h_sizer_2);

        wxBoxSizer* h_sizer_3 = new wxBoxSizer(wxHORIZONTAL);
        m_ClearRx = new wxButton(this, wxID_ANY, "Clear RX", wxDefaultPosition, wxDefaultSize);
        m_ClearRx->SetToolTip("Clear RX grid");
        m_ClearRx->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                can_handler->WithModel([](CanEntryHandler::Model& model) { model.rx_data.clear(); });
                can_grid_rx->ClearGrid();
            });
        h_sizer_3->Add(m_ClearRx);
        bSizer1->AddSpacer(35);
        bSizer1->Add(h_sizer_3);
    }

    SetSizer(bSizer1);
    Show();
}

void CanSenderPanel::On10MsTimer()
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;

    /* Snapshot the received frames under the lock, then draw.
       This used to iterate m_rxData directly - a map the CAN receive thread
       inserts into - and hand a live unique_ptr to the grid, while also
       recording raw CanRxData pointers that "Clear RX" invalidated. */
    std::vector<CanGridRx::RxRow> rows;
    can_handler->WithModel([&](CanEntryHandler::Model& model)
    {
        rows.reserve(model.rx_data.size());
        for(const auto& [frame_id, data] : model.rx_data)
        {
            if(!data)
                continue;

            CanGridRx::RxRow row;
            row.frame_id = frame_id;
            row.data = data->data;
            row.period = data->period;
            row.count = data->count;
            row.log_level = data->log_level;
            row.favourite_level = data->favourite_level;

            const auto comment_it = model.rx_comments.find(frame_id);
            if(comment_it != model.rx_comments.end())
                row.comment = comment_it->second;

            rows.push_back(std::move(row));
        }
    });

    for(const auto& row : rows)
    {
        if(!search_pattern_rx.empty() && !boost::icontains(row.comment, search_pattern_rx))
            continue;

        const auto existing = std::ranges::find_if(can_grid_rx->rx_grid_to_entry,
            [&row](const auto& entry) { return entry.second == row.frame_id; });

        if(existing != can_grid_rx->rx_grid_to_entry.end())
            can_grid_rx->UpdateRow(existing->first, row);
        else
            can_grid_rx->AddRow(row);
    }
}

void CanSenderPanel::RefreshSubpanels()
{
    RefreshTx();
    RefreshRx();
    RefreshGuiIconsBasedOnSettings();
}

void CanSenderPanel::RefreshTx()
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    if(can_grid_tx->m_grid->GetNumberRows())
        can_grid_tx->m_grid->DeleteRows(0, can_grid_tx->m_grid->GetNumberRows());
    can_grid_tx->cnt = 0;
    can_grid_tx->grid_to_entry.clear();

    const uint8_t default_favourite_level = can_handler->GetFavouriteLevel();
    can_handler->WithModel([&](CanEntryHandler::Model& model)
    {
        for(auto& i : model.tx_entries)
        {
            if(!i || default_favourite_level > i->favourite_level)
                continue;
            if(!search_pattern_tx.empty() && !boost::icontains(i->comment, search_pattern_tx))
                continue;
            can_grid_tx->AddRow(i);
        }
    });
}

void CanSenderPanel::RefreshRx()
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;

    /* Collect the comments first so the grid is filled with the lock released. */
    std::vector<std::pair<int, std::string>> comments;
    can_handler->WithModel([&](CanEntryHandler::Model& model)
    {
        for(int i = 0; i != can_grid_rx->m_grid->GetNumberRows(); i++)
        {
            const auto frame_id = FrameIdAt(can_grid_rx->m_grid, i);
            if(!frame_id)
                continue;
            const auto it = model.rx_comments.find(*frame_id);
            comments.emplace_back(i, it != model.rx_comments.end() ? it->second : std::string{});
        }
    });

    for(const auto& [row, comment] : comments)
        can_grid_rx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Comment), comment);
}

void CanSenderPanel::RefreshGuiIconsBasedOnSettings()
{
    m_SingleShot->Enable(CanSerialPort::Get()->IsEnabled());
    m_SendAll->Enable(CanSerialPort::Get()->IsEnabled());
    m_StopAll->Enable(CanSerialPort::Get()->IsEnabled());
}

void CanSenderPanel::OnCellValueChanged(wxGridEvent& ev)
{
    int row = ev.GetRow(), col = ev.GetCol();
    if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_rx->m_grid))
    {
        wxString new_value = can_grid_rx->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case CanSenderGridCol::Sender_LogLevel:
            {
                const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_rx->m_grid, row);
                if(!parsed_id)
                    break;
                const uint32_t frame_id = *parsed_id;

                wxString log_str = can_grid_rx->m_grid->GetCellValue(row, CanSenderGridCol::Sender_LogLevel);
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                uint8_t log_level = 0;
                bool parsed = true;
                try
                {
                    log_level = static_cast<uint8_t>(std::stoi(log_str.ToStdString()));
                }
                catch(const std::exception& e)
                {
                    LOG(LogLevel::Error, "stoi exception: {}", e.what());
                    parsed = false;
                }

                /* m_rxData[frame_id] used to be indexed with operator[], which
                   inserts a null unique_ptr for a frame that was never received
                   and then dereferences it. */
                uint8_t current = 0;
                can_handler->WithModel([&](CanEntryHandler::Model& model)
                {
                    const auto it = model.rx_data.find(frame_id);
                    if(it == model.rx_data.end() || !it->second)
                        return;
                    if(parsed)
                    {
                        it->second->log_level = log_level;
                        model.rx_log_levels[frame_id] = log_level;
                    }
                    current = it->second->log_level;
                });

                if(!parsed)
                    can_grid_rx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_LogLevel), wxString::Format("%d", current));
                break;
            }
            case CanSenderGridCol::Sender_FavouriteLevel:
            {
                const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_rx->m_grid, row);
                if(!parsed_id)
                    break;
                const uint32_t frame_id = *parsed_id;

                wxString fav_str = can_grid_rx->m_grid->GetCellValue(row, CanSenderGridCol::Sender_FavouriteLevel);
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                uint8_t fav_level = 0;
                bool parsed = true;
                try
                {
                    fav_level = static_cast<uint8_t>(std::stoi(fav_str.ToStdString()));
                }
                catch(const std::exception& e)
                {
                    LOG(LogLevel::Error, "stoi exception: {}", e.what());
                    parsed = false;
                }

                uint8_t current = 0;
                can_handler->WithModel([&](CanEntryHandler::Model& model)
                {
                    const auto it = model.rx_data.find(frame_id);
                    if(it == model.rx_data.end() || !it->second)
                        return;
                    if(parsed)
                        it->second->favourite_level = fav_level;
                    current = it->second->favourite_level;
                });

                if(!parsed)
                    can_grid_rx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_FavouriteLevel), wxString::Format("%d", current));
                break;
            }
            case CanSenderGridCol::Sender_Comment:
            {
                const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_rx->m_grid, row);
                if(!parsed_id)
                    break;
                const uint32_t frame_id = *parsed_id;

                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                can_handler->WithModel([&](CanEntryHandler::Model& model)
                    { model.rx_comments[frame_id] = new_value.ToStdString(); });
                break;
            }
        }
    }
    else if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_tx->m_grid))
    {
        wxString new_value = can_grid_tx->m_grid->GetCellValue(row, col);
        switch(col)
        {
            case CanSenderGridCol::Sender_Id:
            {
                const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_tx->m_grid, row);
                if(!parsed_id)
                    break;
                const uint32_t frame_id = *parsed_id;
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;

                /* Check for a clash and renumber in one critical section; the
                   dialog is shown afterwards, with the lock released. The
                   entry itself is excluded from the check, so re-entering a
                   frame's existing ID is not reported as a duplicate. */
                bool duplicate = false;
                uint32_t previous_id = 0;
                can_handler->WithModel([&](CanEntryHandler::Model& model)
                {
                    CanTxEntry* target = can_grid_tx->grid_to_entry[row];
                    if(!target)
                        return;
                    previous_id = target->id;
                    duplicate = std::ranges::any_of(model.tx_entries, [&](const auto& i)
                        { return i && i.get() != target && i->id == frame_id; });
                    if(!duplicate)
                        target->id = frame_id;
                });

                if(duplicate)
                {
                    wxMessageDialog(this, "Given CAN Frame ID already added to the list!", "Error", wxOK).ShowModal();
                    can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Id),
                        wxString::Format("%X", previous_id));
                    return;
                }
                break;
            }
            case CanSenderGridCol::Sender_DataSize:
            {
                uint32_t new_size = std::stoi(new_value.ToStdString());
                if(new_size > 8)
                {
                    wxMessageDialog(this, "Max payload size is 8!", "Error", wxOK).ShowModal();
                    can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_DataSize), wxString::Format("%lld", can_grid_tx->grid_to_entry[row]->data.size()));
                    return;
                }

                can_grid_tx->grid_to_entry[row]->data.resize(new_size);

                std::string hex;
                utils::ConvertHexBufferToString(can_grid_tx->grid_to_entry[row]->data, hex);
                can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Data), wxString(hex));
                break;
            }
            case CanSenderGridCol::Sender_Data:
            {

                char bytes[128] = { 0 };
                std::string hex_str = new_value.ToStdString();
                boost::algorithm::erase_all(hex_str, " ");
                if(hex_str.length() > 16)
                    hex_str.erase(16, hex_str.length() - 16);
                const auto decoded = utils::ConvertHexStringToBuffer(hex_str, std::span{ bytes });
                if(!decoded)
                {
                    LOG(LogLevel::Error, "Rejecting frame data '{}': not valid hex", hex_str);
                    break;
                }
                can_grid_tx->grid_to_entry[row]->data.assign(bytes, bytes + *decoded);

                std::string hex;
                utils::ConvertHexBufferToString(can_grid_tx->grid_to_entry[row]->data, hex);
                can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, col), wxString(hex));
                can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_DataSize), wxString::Format("%lld", hex_str.length() / 2));
                break;
            }
            case CanSenderGridCol::Sender_Period:
            {
                if(new_value == "off")
                    new_value = "0";
                int period = std::stoi(new_value.ToStdString());
                if(period < 0)
                {
                    wxMessageDialog(this, "Period can't be negative!", "Error", wxOK).ShowModal();
                    can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Period), wxString::Format("%d", can_grid_tx->grid_to_entry[row]->period));
                    return;
                }
                can_grid_tx->grid_to_entry[row]->period = period;
                break;
            }
            case CanSenderGridCol::Sender_LogLevel:
            {
                try
                {
                    size_t log_level = static_cast<size_t>(std::stoi(new_value.ToStdString()));
                    if(log_level > std::numeric_limits<uint8_t>::max())
                    {
                        log_level = std::numeric_limits<uint8_t>::max();
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_LogLevel), wxString::Format("%d", std::numeric_limits<uint8_t>::max()));
                    }
                    can_grid_tx->grid_to_entry[row]->log_level = static_cast<uint8_t>(log_level);
                }
                catch(const std::exception& e)
                {
                    LOG(LogLevel::Error, "stoi exception: {}", e.what());
                    can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_LogLevel), wxString::Format("%d", can_grid_tx->grid_to_entry[row]->log_level));
                }
                break;
            }
            case CanSenderGridCol::Sender_FavouriteLevel:
            {
                try
                {
                    size_t fav_level = static_cast<size_t>(std::stoi(new_value.ToStdString()));
                    if(fav_level > std::numeric_limits<uint8_t>::max())
                    {
                        fav_level = std::numeric_limits<uint8_t>::max();
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_FavouriteLevel), wxString::Format("%d", std::numeric_limits<uint8_t>::max()));
                    }
                    can_grid_tx->grid_to_entry[row]->favourite_level = static_cast<uint8_t>(fav_level);
                }
                catch(const std::exception& e)
                {
                    LOG(LogLevel::Error, "stoi exception: {}", e.what());
                    can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_FavouriteLevel), wxString::Format("%d", can_grid_tx->grid_to_entry[row]->favourite_level));
                }
                break;
            }
            case CanSenderGridCol::Sender_Comment:
            {
                can_grid_tx->grid_to_entry[row]->comment = std::move(new_value.ToStdString());
                break;
            }
        }
    }
    ev.Skip();
}
/*
void CanSenderPanel::OnCellLeftClick(wxGridEvent& ev)
{
    DBG("left click");
    ev.Skip();
}

void CanSenderPanel::OnCellLeftDoubleClick(wxGridEvent& ev)
{
    DBG("left dclick");
    int row = ev.GetRow(), col = ev.GetCol();

    if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_tx->m_grid))
        can_grid_tx->m_grid->SetReadOnly(row, col, can_grid_tx->m_grid->IsReadOnly(row, col));
    ev.Skip();
}
*/
// !\brief Show the bit editor for a received frame.
void CanSenderPanel::ShowRxFrameBits(uint32_t frame_id)
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    CanBitfieldInfo info = can_handler->GetMapForFrameId(frame_id, true);
    if(info.empty())
    {
        wxMessageDialog(this, "There are no mapping found for selected CAN Frame", "Error", wxOK).ShowModal();
        return;
    }
    m_BitfieldEditor->ShowDialog(frame_id, true, info);
}

// !\brief Edit a transmitted frame's payload bit by bit, reapplying until the
// user stops pressing Apply.
void CanSenderPanel::EditTxFrameBits(uint32_t frame_id, int row)
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    for(;;)
    {
        CanBitfieldInfo info = can_handler->GetMapForFrameId(frame_id, false);
        if(info.empty())
        {
            wxMessageDialog(this, "There are no mapping found for selected CAN Frame", "Error", wxOK).ShowModal();
            return;
        }

        m_BitfieldEditor->ShowDialog(frame_id, false, info);
        const auto click = m_BitfieldEditor->GetClickType();
        if(click == BitEditorDialog::ClickType::Apply || click == BitEditorDialog::ClickType::Ok)
        {
            can_handler->ApplyEditingOnFrameId(frame_id, m_BitfieldEditor->GetOutput());

            const CanTxEntry* entry = can_grid_tx->grid_to_entry[row];
            if(entry)
            {
                std::string hex;
                utils::ConvertHexBufferToString(entry->data, hex);
                can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Data), wxString(hex));
                can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_DataSize),
                    wxString::Format("%lld", entry->data.size()));
            }
        }

        if(click != BitEditorDialog::ClickType::Apply)
            return;
    }
}

// !\brief Show the recorded traffic for one frame, or explain why there is none.
void CanSenderPanel::ShowLogForFrame(uint32_t frame_id, bool is_rx)
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    std::vector<std::string> logs;
    can_handler->GenerateLogForFrame(frame_id, is_rx, logs);

    if(logs.empty())
    {
        wxMessageDialog(this, "In order to see the logs for frames, enable Recording in Log panel",
            "Error", wxOK).ShowModal();
        return;
    }
    m_LogForFrame->ShowDialog(logs);
}

// !\brief Restyle one transmitted frame's row.
void CanSenderPanel::EditTxFrameStyle(uint32_t frame_id)
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    auto tx_entry_opt = can_handler->FindTxCanEntryByFrame(frame_id);
    if(!tx_entry_opt.has_value())
        return;

    CanTxEntry& tx_entry = tx_entry_opt->get();
    m_StyleEditDialog->ShowDialog(tx_entry.m_color, tx_entry.m_bg_color, tx_entry.m_is_bold,
        tx_entry.m_font_face, tx_entry.m_scale);
    if(!m_StyleEditDialog->IsApplyClicked())
        return;

    tx_entry.m_color = m_StyleEditDialog->GetTextColor();
    tx_entry.m_bg_color = m_StyleEditDialog->GetBgColor();
    tx_entry.m_is_bold = m_StyleEditDialog->IsBold();
    tx_entry.m_scale = m_StyleEditDialog->GetScale();
    tx_entry.m_font_face = m_StyleEditDialog->GetFontFace();
    RefreshTx();
}

// !\brief Stop showing a received frame.
void CanSenderPanel::RemoveRxFrame(uint32_t frame_id)
{
    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    can_handler->WithModel([frame_id](CanEntryHandler::Model& model)
        { model.rx_data.erase(frame_id); });
    can_grid_rx->ClearGrid();
}

void CanSenderPanel::OnCellRightClick(wxGridEvent& ev)
{
    const int row = ev.GetRow();

    if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_rx->m_grid))
    {
        const auto frame_id = FrameIdAt(can_grid_rx->m_grid, row);
        if(!frame_id)
            return;

        const gui::MenuEntry entries[]{
            gui::MenuCommand{ "&Show bits", [this, id = *frame_id] { ShowRxFrameBits(id); }, wxART_CDROM },
            gui::MenuCommand{ "&Log", [this, id = *frame_id] { ShowLogForFrame(id, true); }, wxART_FOLDER },
            gui::MenuCommand{ "&Remove", [this, id = *frame_id] { RemoveRxFrame(id); }, wxART_DELETE },
        };
        gui::RunContextMenu(this, entries);
        return;
    }

    if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_tx->m_grid))
    {
        const auto frame_id = FrameIdAt(can_grid_tx->m_grid, row);
        if(!frame_id)
            return;

        const gui::MenuEntry entries[]{
            gui::MenuCommand{ "&Edit bits", [this, id = *frame_id, row] { EditTxFrameBits(id, row); }, wxART_CDROM },
            gui::MenuCommand{ "&Edit style", [this, id = *frame_id] { EditTxFrameStyle(id); }, wxART_EDIT },
            gui::MenuCommand{ "&Log", [this, id = *frame_id] { ShowLogForFrame(id, false); }, wxART_FOLDER },
        };
        gui::RunContextMenu(this, entries);
    }
}


void CanSenderPanel::OnGridLabelRightClick(wxGridEvent& ev)
{
    if(ev.GetEventObject() == static_cast<wxObject*>(can_grid_rx->m_grid) || ev.GetEventObject() == static_cast<wxObject*>(can_grid_tx->m_grid))
    {
        wxMenu menu;
        menu.Append(ID_CanSenderEditLogLevel, "&Edit log level")->SetBitmap(wxArtProvider::GetBitmap(wxART_CDROM, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_CanSenderEditFavourites, "&Edit favourites")->SetBitmap(wxArtProvider::GetBitmap(wxART_FOLDER, wxART_OTHER, FromDIP(wxSize(14, 14))));
        int ret = GetPopupMenuSelectionFromUser(menu);
        switch(ret)
        {
            case ID_CanSenderEditLogLevel:
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxTextEntryDialog d(this, "Enter default log level for TX & RX list", "Default log level");
                d.SetValue(std::to_string(can_handler->GetRecordingLogLevel()));
                int ret = d.ShowModal();
                if(ret == wxID_OK)
                {
                    uint8_t loglevel = 0;
                    try
                    {
                        loglevel = std::stoi(d.GetValue().ToStdString());
                    }
                    catch(const std::exception& e)
                    {
                        LOG(LogLevel::Warning, "stoi exception: {}", e.what());
                    }
                    can_handler->SetRecordingLogLevel(loglevel);
                }
                break;
            }
            case ID_CanSenderEditFavourites:
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxTextEntryDialog d(this, "Enter default favourite level for TX & RX list", "Default favourite level");
                d.SetValue(std::to_string(can_handler->GetFavouriteLevel()));
                int ret = d.ShowModal();
                if(ret == wxID_OK)
                {
                    uint8_t favourite_level = 0;
                    try
                    {
                        favourite_level = std::stoi(d.GetValue().ToStdString());
                    }
                    catch(const std::exception& e)
                    {
                        LOG(LogLevel::Warning, "stoi exception: {}", e.what());
                    }
                    can_handler->SetFavouriteLevel(favourite_level);

                    RefreshTx();
                }

                break;
            }
        }
    }
}

void CanSenderPanel::OnSize(wxSizeEvent& evt)
{
    evt.Skip(true);
}

namespace
{
/* One description of a file the CAN panel can load or save. The six handlers
   below were six copies of the same eleven lines, differing only in these
   fields - including the wildcard string, which was spelled out six times. */
struct CanFileAction
{
    const char* title;
    bool (CanEntryHandler::*action)(std::filesystem::path&);
    SimpleNotificationKind ok;
    SimpleNotificationKind failed;
};

constexpr const char* kXmlWildcard = "XML files (*.xml)|*.xml";

// !\brief Ask for a file, run one CAN list operation on it and report the result.
//
// `remembered_path` is the panel's memory of what was last chosen for that list
// and is only updated once the user has actually picked something.
void RunCanFileAction(wxWindow* parent, bool is_save, const CanFileAction& file_action,
    wxString& remembered_path, const std::function<void()>& on_success)
{
    const long style = is_save ? (wxFD_SAVE | wxFD_OVERWRITE_PROMPT)
                               : (wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    wxFileDialog dialog(parent, wxString::FromUTF8(file_action.title), "", "", kXmlWildcard, style);
    if(dialog.ShowModal() == wxID_CANCEL)
        return;

    remembered_path = dialog.GetPath();
    std::filesystem::path path = remembered_path.ToStdString();

    std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
    const bool ok = ((*can_handler).*(file_action.action))(path);
    if(ok && on_success)
        on_success();

    PostAppNotification(SimpleNotification{ok ? file_action.ok : file_action.failed});
}
}

void CanSenderPanel::LoadTxList()
{
    static constexpr CanFileAction kAction{"Open TX XML file", &CanEntryHandler::LoadTxList,
        SimpleNotificationKind::TxListLoaded, SimpleNotificationKind::TxListLoadError};
    RunCanFileAction(this, false, kAction, file_path_tx, [this] { RefreshTx(); });
}

void CanSenderPanel::SaveTxList()
{
    static constexpr CanFileAction kAction{"Save TX XML file", &CanEntryHandler::SaveTxList,
        SimpleNotificationKind::TxListSaved, SimpleNotificationKind::TxListSaveError};
    RunCanFileAction(this, true, kAction, file_path_tx, nullptr);
}

void CanSenderPanel::LoadRxList()
{
    static constexpr CanFileAction kAction{"Open RX XML file", &CanEntryHandler::LoadRxList,
        SimpleNotificationKind::RxListLoaded, SimpleNotificationKind::RxListLoadError};
    RunCanFileAction(this, false, kAction, file_path_rx, [this] { RefreshRx(); });
}

void CanSenderPanel::SaveRxList()
{
    static constexpr CanFileAction kAction{"Save RX XML file", &CanEntryHandler::SaveRxList,
        SimpleNotificationKind::RxListSaved, SimpleNotificationKind::RxListSaveError};
    RunCanFileAction(this, true, kAction, file_path_rx, nullptr);
}

void CanSenderPanel::LoadMapping()
{
    static constexpr CanFileAction kAction{"Open FrameMapping XML file", &CanEntryHandler::LoadMapping,
        SimpleNotificationKind::FrameMappingLoaded, SimpleNotificationKind::FrameMappingLoadError};
    RunCanFileAction(this, false, kAction, file_path_mapping, nullptr);
}

void CanSenderPanel::SaveMapping()
{
    static constexpr CanFileAction kAction{"Save FrameMapping XML file", &CanEntryHandler::SaveMapping,
        SimpleNotificationKind::FrameMappingSaved, SimpleNotificationKind::FrameMappingSaveError};
    RunCanFileAction(this, true, kAction, file_path_mapping, nullptr);
}

void CanSenderPanel::OnKeyDown(wxKeyEvent& evt)
{
    if(evt.GetKeyCode() == WXK_F2)
    {
        DBG("f2");

        wxArrayInt rows = can_grid_tx->m_grid->GetSelectedRows();
        wxArrayInt cols = can_grid_tx->m_grid->GetSelectedCols();
        if(rows.empty() || rows.size() > 1 || cols.empty() || cols.size() > 1) return;

        int row = rows[0];
        int col = cols[0];

        can_grid_tx->m_grid->SetReadOnly(row, col, true);
    }

    if(evt.ControlDown())
    {
        switch(evt.GetKeyCode())
        {
            case 'F':
            {
                wxWindow* focus = wxWindow::FindFocus();
                if(focus == can_grid_tx->m_grid)
                {
                    wxTextEntryDialog d(this, "Enter TX frame name for what you want to filter", "Search for frame");
                    d.SetValue(search_pattern_tx);
                    int ret = d.ShowModal();
                    if(ret == wxID_OK)
                    {
                        search_pattern_tx = d.GetValue().ToStdString();
                        if(search_pattern_tx.empty())
                            static_box_tx->GetStaticBox()->SetLabelText("Transmit");
                        else
                            static_box_tx->GetStaticBox()->SetLabelText(wxString::Format("Transmit - Search filter: %s", search_pattern_tx));

                        RefreshTx();
                    }
                    return;
                }
                else if(focus == can_grid_rx->m_grid)
                {
                    wxTextEntryDialog d(this, "Enter RX frame name for what you want to filter", "Search for frame");
                    d.SetValue(search_pattern_rx);
                    int ret = d.ShowModal();
                    if(ret == wxID_OK)
                    {
                        search_pattern_rx = d.GetValue().ToStdString();
                        if(search_pattern_rx.empty())
                            static_box_rx->GetStaticBox()->SetLabelText("Receive");
                        else
                            static_box_rx->GetStaticBox()->SetLabelText(wxString::Format("Receive - Search filter: %s", search_pattern_rx));

                        if(can_grid_rx->m_grid->GetNumberRows())
                            can_grid_rx->m_grid->DeleteRows(0, can_grid_rx->m_grid->GetNumberRows());
                        can_grid_rx->cnt = 0;
                        can_grid_rx->rx_grid_to_entry.clear();
                        RefreshRx();
                    }
                    return;
                }
                break;
            }
            case 'B':  /* Show bits */
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxWindow* focus = wxWindow::FindFocus();
                if(focus == can_grid_rx->m_grid)
                {
                    wxArrayInt rows = can_grid_rx->m_grid->GetSelectedRows();
                    if(rows.empty() || rows.size() > 1) return;

                    const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_rx->m_grid, rows[0]);
                    if(!parsed_id)
                        return;
                    const uint32_t frame_id = *parsed_id;

                    CanBitfieldInfo info = can_handler->GetMapForFrameId(frame_id, true);
                    if(info.size() == 0)
                    {
                        wxMessageDialog(this, "There are no mapping found for selected CAN Frame", "Error", wxOK).ShowModal();
                        evt.Skip();
                        return;
                    }

                    m_BitfieldEditor->ShowDialog(frame_id, true, info);
                }
                else
                {
                    wxArrayInt rows = can_grid_tx->m_grid->GetSelectedRows();
                    if(rows.empty() || rows.size() > 1) return;

                    int row = rows[0];
                    const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_tx->m_grid, row);
                    if(!parsed_id)
                        return;
                    const uint32_t frame_id = *parsed_id;

                    CanBitfieldInfo info = can_handler->GetMapForFrameId(frame_id, false);
                    if(info.size() == 0)
                    {
                        wxMessageDialog(this, "There are no mapping found for selected CAN Frame", "Error", wxOK).ShowModal();
                        evt.Skip();
                        return;
                    }
                    /*
                    m_BitfieldEditor->ShowDialog(frame_id, false, info);
                    if(m_BitfieldEditor->IsApplyClicked())
                    {
                        std::vector<std::string> ret = m_BitfieldEditor->GetOutput();

                        can_handler->ApplyEditingOnFrameId(frame_id, ret);

                        std::string hex;
                        utils::ConvertHexBufferToString(can_grid_tx->grid_to_entry[row]->data, hex);
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_Data), wxString(hex));
                        can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(row, CanSenderGridCol::Sender_DataSize),
                            wxString::Format("%lld", can_grid_tx->grid_to_entry[row]->data.size()));
                    }*/

                }
                break;
            }
            case 'L':  /* Show log */
            {
                std::unique_ptr<CanEntryHandler>& can_handler = wxGetApp().can_entry;
                wxWindow* focus = wxWindow::FindFocus();
                if(focus == can_grid_rx->m_grid)
                {
                    wxArrayInt rows = can_grid_rx->m_grid->GetSelectedRows();
                    if(rows.empty() || rows.size() > 1) return;

                    const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_rx->m_grid, rows[0]);
                    if(!parsed_id)
                        return;
                    const uint32_t frame_id = *parsed_id;

                    std::vector<std::string> logs;
                    can_handler->GenerateLogForFrame(frame_id, true, logs);

                    if(logs.empty())
                    {
                        wxMessageDialog(this, "In order to see the logs for frames, enable Recording in Log panel", "Error", wxOK).ShowModal();
                    }
                    else
                        m_LogForFrame->ShowDialog(logs);
                }
                else
                {
                    wxArrayInt rows = can_grid_tx->m_grid->GetSelectedRows();
                    if(rows.empty() || rows.size() > 1) return;

                    const std::optional<uint32_t> parsed_id = FrameIdAt(can_grid_tx->m_grid, rows[0]);
                    if(!parsed_id)
                        return;
                    const uint32_t frame_id = *parsed_id;

                    std::vector<std::string> logs;
                    can_handler->GenerateLogForFrame(frame_id, false, logs);

                    if(logs.empty())
                    {
                        wxMessageDialog(this, "In order to see the logs for frames, enable Recording in Log panel", "Error", wxOK).ShowModal();
                        return;
                    }

                    m_LogForFrame->ShowDialog(logs);
                }
                break;
            }
        }
    }
    evt.Skip();
}

void CanSenderPanel::UpdateGridForTxFrame(uint32_t frame_id, std::span<const uint8_t> buffer)
{
    std::string hex_str;
    utils::ConvertHexBufferToString(reinterpret_cast<const char*>(buffer.data()), buffer.size(), hex_str);

    for(int i = 0; i != can_grid_tx->cnt; i++)
    {
        if(can_grid_tx->grid_to_entry[i]->id == frame_id)
        {
            can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(i, Sender_Data), wxString(hex_str));
            can_grid_tx->m_grid->SetCellValue(wxGridCellCoords(i, CanSenderGridCol::Sender_DataSize), wxString::Format("%lld", hex_str.length() / 2));
            //can_grid_tx->grid_to_entry[row]->data.assign(bytes, bytes + (hex_str.length() / 2));
            break;
        }
    }
}

CanSenderEditDialog::CanSenderEditDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "CAN Style editor", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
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

    sizerTop->Add(sizerMsgs, wxSizerFlags(1).Expand().Border());

    // finally buttons to show the resulting message box and close this dialog
    sizerTop->Add(CreateStdDialogButtonSizer(wxAPPLY | wxCLOSE), wxSizerFlags().Right().Border()); /* wxOK */

    SetSizerAndFit(sizerTop);
    CentreOnScreen();
}

void CanSenderEditDialog::ShowDialog(std::optional<uint32_t> color, std::optional<uint32_t> bg_color, bool is_bold, const wxString& font_face, float scale)
{
    uint32_t color_rgb = color.has_value() ? *color : 0xFFFFFF;
    uint32_t bg_color_rgb = bg_color.has_value() ? *bg_color : 0xFFFFFF;

    m_useCustomColor->SetValue(color.has_value());
    m_color->SetColour(RGB_TO_WXCOLOR(color_rgb));
    m_backgroundColor->SetColour(RGB_TO_WXCOLOR(bg_color_rgb));
    m_useCustomBackgroundColor->SetValue(bg_color.has_value());
    m_isBold->SetValue(is_bold);

    if(!font_face.empty())
    {
        wxFont f;
        f.SetFaceName(font_face);
        m_fontFace->SetSelectedFont(f);
    }
    m_scale->SetValue(static_cast<double>(scale));

    m_IsApplyClicked = false;
    ShowModal();
    DBG("isapply: %d", IsApplyClicked());
}

std::optional<uint32_t> CanSenderEditDialog::GetTextColor()
{
    std::optional<uint32_t> ret;
    if(m_useCustomColor->IsChecked())
    {
        uint32_t color = m_color->GetColour().GetRGB();
        ret = WXCOLOR_TO_RGB(color);
    }
    return ret;
}

std::optional<uint32_t> CanSenderEditDialog::GetBgColor()
{
    std::optional<uint32_t> ret;
    if(m_useCustomBackgroundColor->IsChecked())
    {
        uint32_t color = m_backgroundColor->GetColour().GetRGB();
        ret = WXCOLOR_TO_RGB(color);
    }
    return ret;
}

void CanSenderEditDialog::OnApply(wxCommandEvent& WXUNUSED(event))
{
    Close();
    m_IsApplyClicked = true;
}

