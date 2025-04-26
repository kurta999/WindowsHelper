#include "pch.hpp"

wxBEGIN_EVENT_TABLE(TimeTrackerPanel, wxPanel)
EVT_GRID_CELL_CHANGED(TimeTrackerPanel::OnCellValueChanged)
wxEND_EVENT_TABLE()

TimeTrackerGrid::TimeTrackerGrid(wxWindow* parent)
{
    m_grid = new wxGrid(parent, wxID_ANY, wxDefaultPosition, wxSize(1024, 600), 0);

    // Grid
    m_grid->CreateGrid(1, TimeTrackerCol::TimeTracker_Max);
    m_grid->EnableEditing(true);
    m_grid->EnableGridLines(true);
    m_grid->EnableDragGridSize(false);
    m_grid->SetMargins(0, 0);

    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_Date, "Time");
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_Start, "Start");
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_End, "End");
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_Comment, "Comment");
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_Hours, "Hours");
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_TotalWork, "Total Work");

    // Columns
    m_grid->EnableDragColMove(true);
    m_grid->EnableDragColSize(true);
    m_grid->SetColLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);

    m_grid->SetSelectionMode(wxGrid::wxGridSelectionModes::wxGridSelectRows);

    // Rows
    m_grid->EnableDragRowSize(true);
    m_grid->SetRowLabelAlignment(wxALIGN_CENTER, wxALIGN_CENTER);


    // Label Appearance

    // Cell Defaults
    m_grid->SetDefaultCellAlignment(wxALIGN_LEFT, wxALIGN_TOP);
    m_grid->HideRowLabels();

    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Date, 50);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Start, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_End, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Comment, 400);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Hours, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_TotalWork, 135);
}

void TimeTrackerGrid::AddRow(TimeEntry* entry)
{
    int num_rows = m_grid->GetNumberRows();
    if (num_rows <= cnt)
        m_grid->AppendRows(1);

    boost::posix_time::time_duration startDuration = entry->start.time_of_day();
    wxString timeStartStr = std::format("{:02}:{:02}", startDuration.hours(), startDuration.minutes());
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Start), timeStartStr);

    boost::posix_time::time_duration endDuration = entry->end.time_of_day();
    wxString timeEndStr = std::format("{:02}:{:02}", endDuration.hours(), endDuration.minutes());
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_End), timeEndStr);

    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Comment), entry->desc);
#if 0
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Date), wxString::Format("%X", entry->i));
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Start), wxString::Format("%s", XmlDidLoader::GetStringFromType(entry->type)));
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_End), entry->name);
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Comment), entry->value_str);
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Hours), wxString::Format("%lld", entry->len));
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_TotalWork), wxString::Format("%s", entry->min));

    wxString last_update_str;
    if (!entry->last_update.is_not_a_date_time())
    {
        last_update_str = boost::posix_time::to_iso_extended_string(entry->last_update);
    }

    if (!last_update_str.empty())
    {
        if (entry->nrc != 0)  /* TODO: create a function for this, because it's a duplicate */
        {
            switch (entry->nrc)
            {
            case 0x78:
            {
                m_grid->SetCellValue(wxGridCellCoords(cnt, DidGridCol::Did_Value), "Pending... NRC 78");
                m_grid->SetCellBackgroundColour(cnt, DidGridCol::Did_Value, *wxBLUE);
                break;
            }
            default:
            {
                m_grid->SetCellValue(wxGridCellCoords(cnt, DidGridCol::Did_Value), wxString::Format("NRC %X", entry->nrc));
                m_grid->SetCellBackgroundColour(cnt, DidGridCol::Did_Value, *wxRED);

                wxFont cell_font = m_grid->GetCellFont(cnt, Did_Name);
                cell_font.SetWeight(wxFONTWEIGHT_NORMAL);
                m_grid->SetCellFont(cnt, Did_Name, cell_font);
                break;
            }
            }
        }
        else
        {
            m_grid->SetCellValue(wxGridCellCoords(cnt, DidGridCol::Did_Value), entry->value_str);
            wxFont cell_font = m_grid->GetCellFont(cnt, Did_Name);
            cell_font.SetWeight(wxFONTWEIGHT_BOLD);
            m_grid->SetCellFont(cnt, Did_Name, cell_font);

            for (uint8_t i = 0; i != DidGridCol::Did_Max; i++)
                m_grid->SetCellBackgroundColour(cnt, i, (cnt & 1) ? 0xE6E6E6 : 0xFFFFFF);
        }
    }
    m_grid->SetCellValue(wxGridCellCoords(cnt, DidGridCol::Did_Timestamp), last_update_str);
    m_grid->SetReadOnly(cnt, DidGridCol::Did_Timestamp);
#endif
    grid_to_entry[cnt] = entry;
    //did_to_row[entry->id] = cnt;
    cnt++;

}

TimeTrackerPanel::TimeTrackerPanel(wxFrame* parent) :
    wxPanel(parent, wxID_ANY)
{
    wxBoxSizer* bSizer1 = new wxBoxSizer(wxVERTICAL);

    static_box_grid = new wxStaticBoxSizer(wxHORIZONTAL, this, "&Time Tracker");
    static_box_grid->GetStaticBox()->SetFont(static_box_grid->GetStaticBox()->GetFont().Bold());
    static_box_grid->GetStaticBox()->SetForegroundColour(*wxRED);

    tracker_grid = new TimeTrackerGrid(this);

    wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);
    m_StartButton = new wxButton(this, wxID_ANY, "Start", wxDefaultPosition, wxDefaultSize);
    m_StartButton->SetToolTip("Start working hours calculation)");
    m_StartButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;

            if (!is_working)
            {
                auto time = boost::posix_time::second_clock::local_time();
                TimeEntry* time_entry = time_tracker->AddEntry(time, "fasz");

                tracker_grid->AddRow(time_entry);

                m_StartButton->SetBackgroundColour(*wxRED);
            }
            else
            {
                m_StartButton->SetBackgroundColour(wxNullColour);
            }

            is_working = !is_working;
        });
    h_sizer->Add(m_StartButton);

    static_box_grid->Add(tracker_grid->m_grid, 0, wxALL, 5);
    bSizer1->Add(static_box_grid, wxSizerFlags(0).Top());
    bSizer1->Add(h_sizer);

    SetSizer(bSizer1);
    Layout();
}

void TimeTrackerPanel::OnCellValueChanged(wxGridEvent& ev)
{

}