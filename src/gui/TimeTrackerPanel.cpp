#include "pch.hpp"

wxBEGIN_EVENT_TABLE(TimeTrackerPanel, wxPanel)
EVT_GRID_CELL_CHANGED(TimeTrackerPanel::OnCellValueChanged)
EVT_GRID_CELL_RIGHT_CLICK(TimeTrackerPanel::OnCellRightClick)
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

    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Date, 70);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Start, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_End, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Comment, 400);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_Hours, 100);
    m_grid->SetColSize(TimeTrackerCol::TimeTracker_TotalWork, 135);
}

void TimeTrackerGrid::AddRow(TimeEntry* entry)
{
    static boost::gregorian::date lastSetDate; // Tracks the last set date
    static boost::posix_time::time_duration totalDurationForDay(0, 0, 0); // Tracks total duration for the current day
    static boost::posix_time::time_duration totalDuration(0, 0, 0); // Tracks total duration
    static bool isGray = true;

    int num_rows = m_grid->GetNumberRows();
    if (num_rows <= cnt)
        m_grid->AppendRows(1);

    // Extract the date from the entry's start time
    boost::gregorian::date currentDate = entry->start.date();

    // If the date changes, set the total hours for the previous day
    if (currentDate != lastSetDate)
    {
        if (cnt > 0) // Ensure we don't set total hours for the first row
        {
            wxString totalHoursStr = wxString::Format("%02lld:%02lld:%02lld",
                totalDurationForDay.hours(),
                totalDurationForDay.minutes(),
                totalDurationForDay.seconds());
            m_grid->SetCellValue(wxGridCellCoords(cnt - 1, TimeTrackerCol::TimeTracker_TotalWork), totalHoursStr);
        }

        // Reset the total duration for the new day
        totalDurationForDay = boost::posix_time::time_duration(0, 0, 0);

        // Alternate the row color
        isGray = !isGray;

        // Set the date for the new day
        wxString dateStr = wxString::Format("%04d-%02d-%02d",
            static_cast<int>(currentDate.year()),
            static_cast<int>(currentDate.month().as_number()),
            static_cast<int>(currentDate.day()));
        m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Date), dateStr);
        lastSetDate = currentDate; // Update the last set date
    }

    // Calculate the duration for the current entry and add it to the total duration for the day
    boost::posix_time::time_duration entryDuration = entry->end - entry->start;
    totalDurationForDay += entryDuration;
    totalDuration += entryDuration;

    // Set the start time
    boost::posix_time::time_duration startDuration = entry->start.time_of_day();
    wxString timeStartStr = wxString::Format("%02lld:%02lld", startDuration.hours(), startDuration.minutes());
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Start), timeStartStr);

    // Set the end time
    boost::posix_time::time_duration endDuration = entry->end.time_of_day();
    wxString timeEndStr = wxString::Format("%02lld:%02lld", endDuration.hours(), endDuration.minutes());
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_End), timeEndStr);

    // Set the time difference (duration) in the TimeTracker_Hours column
	if (entryDuration.hours() < 0)
		entryDuration = boost::posix_time::time_duration(0, 0, 0);
    wxString timeDiffStr = wxString::Format("%02lld:%02lld", entryDuration.hours(), entryDuration.minutes());
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Hours), timeDiffStr);

    // Set the comment
    m_grid->SetCellValue(wxGridCellCoords(cnt, TimeTrackerCol::TimeTracker_Comment), entry->desc);

    // Apply the row color based on the current state of `isGray`
    wxColor rowColor = isGray ? wxColor(230, 230, 230) : wxColor(255, 255, 255);
    for (int col = 0; col < TimeTrackerCol::TimeTracker_Max; ++col)
    {
        m_grid->SetCellBackgroundColour(cnt, col, rowColor);
    }

    if (totalDuration.hours() < 0)
		totalDuration = boost::posix_time::time_duration(0, 0, 0);

    std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;
    m_grid->SetColLabelValue(TimeTrackerCol::TimeTracker_TotalWork,
        wxString::Format("%lld [h] / %lld€", totalDuration.hours(), totalDuration.hours() * time_tracker->GetHourlyRate()));

    // Map the entry to the grid row
    grid_to_entry[cnt] = entry;
    cnt++;
}

void TimeTrackerGrid::ClearRows()
{
	m_grid->ClearGrid();
	m_grid->DeleteRows(0, m_grid->GetNumberRows());
	grid_to_entry.clear();
	cnt = 0;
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
    wxBoxSizer* v_sizer = new wxBoxSizer(wxHORIZONTAL);
    m_StartButton = new wxButton(this, wxID_ANY, "Start", wxDefaultPosition, wxDefaultSize);
    m_StartButton->SetToolTip("Start working hours calculation)");
    m_StartButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent& event)
        {
            std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;

            static TimeEntry* lastTimeEntry = nullptr;
            if (!is_working)
            {
                auto time = boost::posix_time::second_clock::local_time();
                TimeEntry* time_entry = time_tracker->AddEntry(time, time, "fasz");
                lastTimeEntry = time_entry;

                tracker_grid->AddRow(time_entry);

                m_StartButton->SetBackgroundColour(*wxRED);
                m_StartButton->SetLabelText("Stop");
                m_TimeCounter->Show();
            }
            else
            {
				time_tracker->EditEntry(lastTimeEntry, lastTimeEntry->start, boost::posix_time::second_clock::local_time(), lastTimeEntry->desc);

                m_StartButton->SetBackgroundColour(wxNullColour);
                m_StartButton->SetLabelText("Start");
				m_TimeCounter->Hide();

                lastTimeEntry = nullptr;
            }

            is_working = !is_working;
        });
    v_sizer->Add(m_StartButton);
    v_sizer->AddSpacer(10);

	m_TimeCounter = new wxStaticText(this, wxID_ANY, "00:00:00", wxDefaultPosition, wxSize(100, -1), 0);
	m_TimeCounter->SetFont(wxFont(18, wxFONTFAMILY_DEFAULT, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD, false, wxEmptyString));
	m_TimeCounter->SetForegroundColour(*wxGREEN);
	m_TimeCounter->SetToolTip("Elapsed time since the last entry");
    v_sizer->Add(m_TimeCounter);
    h_sizer->Add(v_sizer);

    static_box_grid->Add(tracker_grid->m_grid, 0, wxALL, 5);
    bSizer1->Add(static_box_grid, wxSizerFlags(0).Top());
    bSizer1->Add(h_sizer);

    m_TimeCounter->Hide();
    SetSizer(bSizer1);
    Layout();
}

void TimeTrackerPanel::OnCellValueChanged(wxGridEvent& ev)
{
	if (tracker_grid->grid_to_entry.empty())
		return;
	auto it = tracker_grid->grid_to_entry.find(ev.GetRow());
	if (it == tracker_grid->grid_to_entry.end())
		return;
	auto entry = it->second;
	if (entry == nullptr)
		return;

    std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;
	switch (ev.GetCol())
	{
        case TimeTrackerCol::TimeTracker_Start:
        {
            std::string start_str = tracker_grid->m_grid->GetCellValue(wxGridCellCoords(ev.GetRow(), TimeTrackerCol::TimeTracker_Start)).ToStdString();
            entry->start = boost::posix_time::time_from_string(start_str);

            time_tracker->SaveEntry(it->second);
            RefreshPanel();
            break;
        }
        case TimeTrackerCol::TimeTracker_End:
        {
            std::string end_str = tracker_grid->m_grid->GetCellValue(wxGridCellCoords(ev.GetRow(), TimeTrackerCol::TimeTracker_End)).ToStdString();

            static const boost::regex hhmm_regex("^([0-1]?[0-9]|2[0-3]):([0-5][0-9])$");

            if (boost::regex_match(end_str, hhmm_regex)) 
            {
                try 
                {
                    // Extract hours and minutes
                    size_t colon_pos = end_str.find(':');
                    int hours = std::stoi(end_str.substr(0, colon_pos));
                    int minutes = std::stoi(end_str.substr(colon_pos + 1));

                    // Get the original date from entry->end
                    const boost::gregorian::date original_date = entry->end.date();

                    // Create a new time_duration (hh:mm:00)
                    boost::posix_time::time_duration new_time(hours, minutes, 0);

                    // Update entry->end with the original date + new time
                    entry->end = boost::posix_time::ptime(original_date, new_time);
                }
                catch (...) 
                {
                    // Silently ignore invalid entries (e.g., stoi fails)
                }
            }

            time_tracker->SaveEntry(it->second);
            RefreshPanel();
            break;
        }
        case TimeTrackerCol::TimeTracker_Comment:
        {
            std::string str_comment = tracker_grid->m_grid->GetCellValue(wxGridCellCoords(ev.GetRow(), TimeTrackerCol::TimeTracker_Comment)).ToStdString();
            it->second->desc = str_comment;

			time_tracker->SaveEntry(it->second);
            break;
        }
	    default:
		    break;
	}
}

void TimeTrackerPanel::OnCellRightClick(wxGridEvent& ev)
{
    if (ev.GetEventObject() == dynamic_cast<wxObject*>(tracker_grid->m_grid))
    {
        wxMenu menu;
        menu.Append(ID_TimesheetAdd, "&Add")->SetBitmap(wxArtProvider::GetBitmap(wxART_ADD_BOOKMARK, wxART_OTHER, FromDIP(wxSize(14, 14))));
        menu.Append(ID_TimesheetDelete, "&Delete")->SetBitmap(wxArtProvider::GetBitmap(wxART_DELETE, wxART_OTHER, FromDIP(wxSize(14, 14))));
        int ret = GetPopupMenuSelectionFromUser(menu);
        switch (ret)
        {
            case ID_TimesheetAdd:
            {
                int row = ev.GetRow();
                std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;

				time_tracker->AddEntry(boost::posix_time::second_clock::local_time(), boost::posix_time::second_clock::local_time(), "fasz");
                RefreshPanel();
                break;
            }
            case ID_TimesheetDelete:
            {
                int row = ev.GetRow();
                std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;

				time_tracker->RemoveEntry(tracker_grid->grid_to_entry[row]);
				RefreshPanel();
                break;
            }
        }
    }
}

void TimeTrackerPanel::RefreshPanel()
{
    tracker_grid->ClearRows();
    is_inited = false;
}

void TimeTrackerPanel::On10MsTimer()
{
	HandleElapsedTime();
    HandleInit();
}

void TimeTrackerPanel::HandleElapsedTime()
{
    if (tracker_grid->grid_to_entry.empty())
        return;

    // Get the last entry
    auto lastEntry = tracker_grid->grid_to_entry.rbegin()->second;

    // Calculate the time difference
    auto now = boost::posix_time::second_clock::local_time();
    auto duration = now - lastEntry->end;

    // Format the duration into hh:mm:ss
    int hours = duration.hours();
    int minutes = duration.minutes();
    int seconds = duration.seconds();
    wxString formattedTime = wxString::Format("%02d:%02d:%02d", hours, minutes, seconds);

    // Update the static text
    if (m_TimeCounter)
    {
        m_TimeCounter->SetLabel(formattedTime);
    }
}

void TimeTrackerPanel::HandleInit()
{
	if (is_inited)
		return;

    std::unique_ptr<TimeTracker>& time_tracker = wxGetApp().time_tracker;
	for (auto& [key, entry] : time_tracker->GetEntries())
	{
		for (auto& entry : entry->entries)
		{
			tracker_grid->AddRow(entry.get());
		}
	}
	is_inited = true;    
}