#pragma once

#include <wx/wx.h>
#include <semaphore>

#include "../TimeTracker.hpp"

enum TimeTrackerCol : int
{
    TimeTracker_Date,
    TimeTracker_Start,
    TimeTracker_End,
    TimeTracker_Comment,
    TimeTracker_Hours,
    TimeTracker_TotalWork,
    TimeTracker_Max
};

class TimeTrackerGrid
{
public:
    TimeTrackerGrid(wxWindow* parent);

    void AddRow(TimeEntry* entry);
    void ClearRows();

    wxGrid* m_grid = nullptr;

    std::map<uint16_t, TimeEntry*> grid_to_entry;  /* Helper map for storing an additional ID to CanTxEntry */
    std::map<uint16_t, uint16_t> did_to_row;  /* Helper map for storing an additional ID to CanTxEntry */

    size_t cnt = 0;
};

class TimeTrackerPanel : public wxPanel
{
public:
	TimeTrackerPanel(wxFrame* parent);
    TimeTrackerGrid* tracker_grid;

    wxStaticBoxSizer* static_box_grid = nullptr;

    wxButton* m_StartButton = nullptr;
    wxStaticText* m_TimeCounter = nullptr;

    void On10MsTimer();
    void RefreshPanel();

private:

    void HandleElapsedTime();
    void HandleInit();

    bool is_working{ false };
    bool is_inited{ false };

    void OnCellValueChanged(wxGridEvent& ev);
    void OnCellRightClick(wxGridEvent& ev);

	wxDECLARE_EVENT_TABLE();
};
