#pragma once

// The live value graph opened from the Modbus master panel.

#include <wx/wx.h>
#include <wx/checklst.h>
#include <deque>
#include <string>
#include <vector>

class ModbusItem;
class ModbusGraphFrame;

struct ModbusGraphPoint { double seconds = 0.0; double value = 0.0; };
struct ModbusGraphSeries
{
	ModbusItem* item = nullptr;
	wxString name;
	wxColour color;
	std::deque<ModbusGraphPoint> points;
};
class ModbusGraphCanvas : public wxPanel
{
public:
	explicit ModbusGraphCanvas(ModbusGraphFrame* parent);
private:
	void OnPaint(wxPaintEvent& event);
	ModbusGraphFrame* m_owner = nullptr;
};
class ModbusGraphFrame : public wxFrame
{
public:
	static constexpr size_t MaxItems = 10;
	static constexpr size_t MaxSamplesPerItem = 300;
	explicit ModbusGraphFrame(wxWindow* parent);
	bool AddItem(ModbusItem* item);
	void RemoveItem(ModbusItem* item);
	void RecordSamples(const ModbusItemType& items);
	std::vector<ModbusGraphSeries> GetSeriesSnapshot() const;
private:
	void OnRemoveSelected(wxCommandEvent& event);
	void OnClose(wxCloseEvent& event);
	void RefreshWatchedItems();
	ModbusGraphCanvas* m_canvas = nullptr;
	wxListBox* m_items = nullptr;
	wxButton* m_removeButton = nullptr;
	std::vector<ModbusGraphSeries> m_series;
	std::chrono::steady_clock::time_point m_startTime;
	mutable std::mutex m_seriesMutex;
};
