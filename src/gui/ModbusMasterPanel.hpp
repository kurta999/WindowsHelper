#pragma once

#include "IModbusEntry.hpp"
#include "PendingModbusRowUpdates.hpp"
#include "ModbusDialogs.hpp"
#include "ModbusGraphView.hpp"
#include "ModbusRegisterEditor.hpp"
#include <deque>
#include <wx/tipwin.h>

enum ModbusGridCol : int
{
    Modbus_Name,
    Modbus_Value,
	Modbus_Max
};

enum ModbusLogGridCol : int
{
	ModbusLog_Time,
	ModbusLog_Direction,
	ModbusLog_FCode,
	ModbusLog_DataSize,
	ModbusLog_ErrorType,
	ModbusLog_Data,
	ModbusLog_Max
};

enum ModbusSpecialRegisterCol : int
{
	ModbusSpec_Time,
	ModbusSpec_DataHex,
	ModbusSpec_Data,
	ModbusSpec_Max
};

class ModbusMap;
class ModbusConditionalColorsDialog;
class ModbusScalingDialog;
class ModbusGraphFrame;
using ModbusBitfieldInfo = std::vector<std::tuple<std::string, std::string, ModbusMap*>>;

class ModbusItemPanel
{
public:
	ModbusItemPanel(wxWindow* parent, const wxString& header_name, ModbusItemType& items, bool is_read_only);

	void AddItem(std::unique_ptr<ModbusItem>& e);
	void UpdatePanel();
	void QueueChanges(const std::vector<uint8_t>& changed_rows) { m_pendingChanges.Add(changed_rows); }
	void ApplyPendingChanges();
	void RefreshItemValues(bool is_clear);
	void UpdateItem(int has_value, int num_row, ModbusItem* item);

	wxGrid* m_grid = nullptr;
	wxStaticBoxSizer* static_box = nullptr;
	ModbusItemType& m_items;
	std::map<uint16_t, ModbusItem*> grid_to_entry;  /* Helper map for storing an additional ID to CanRxData */
	std::string search_pattern;
private:
	bool m_isReadOnly;
	PendingModbusRowUpdates m_pendingChanges;


	//void OnSize(wxSizeEvent& evt);

	//wxDECLARE_EVENT_TABLE();
};

class ModbusDataPanel : public wxPanel
{
public:
	ModbusDataPanel(wxWindow* parent);
	void On10MsTimer();
	bool ChangeDevice(const std::string& device);
	void RefreshDevicePanels();

	wxBoxSizer* m_hSizer = nullptr;

	ModbusDataEditDialog* m_StyleEditDialog = nullptr;
	ModbusConditionalColorsDialog* m_ConditionalColorsDialog = nullptr;
	ModbusScalingDialog* m_ScalingDialog = nullptr;
	ModbusBitEditorDialog* m_BitfieldEditor = nullptr;

	ModbusItemPanel* m_coil = nullptr;
	ModbusItemPanel* m_input = nullptr;
	ModbusItemPanel* m_holding = nullptr;
	ModbusItemPanel* m_inputReg = nullptr;

private:
	void OnCellValueChanged(wxGridEvent& ev);
	void OnCellRightClick(wxGridEvent& ev);
	void OnGridLabelLeftClick(wxGridEvent& ev);
	void OnGridLabelRightClick(wxGridEvent& ev);
	void OnKeyDown(wxKeyEvent& evt);
	void HandleRegisterEdit(ModbusRegisterEditAction action);

	void OnSize(wxSizeEvent& event);

	wxButton* m_SaveButton = nullptr;
	wxButton* m_StartButton = nullptr;
	wxButton* m_StopButton = nullptr;
	wxSpinCtrl* m_SlaveId = nullptr;
	wxSpinCtrl* m_PollingRate = nullptr;
	wxSpinCtrl* m_ResponseTimeout = nullptr;
	wxButton* m_Clear = nullptr;
	wxTextCtrl* m_TcpIp = nullptr;
	wxSpinCtrl* m_TcpPort = nullptr;
	wxSpinCtrl* m_ComPort = nullptr;
	wxCheckBox* m_UseTcp = nullptr;
	wxTextCtrl* m_DefaultBranch = nullptr;
	wxChoice* m_DeviceChoice = nullptr;
	wxButton* m_ExportButton = nullptr;
	wxButton* m_ImportButton = nullptr;
	wxButton* m_RegisterMoveUpButton = nullptr;
	wxButton* m_RegisterMoveDownButton = nullptr;
	wxButton* m_RegisterDeleteButton = nullptr;
	wxButton* m_RegisterInsertButton = nullptr;
	wxButton* m_GraphButton = nullptr;
	wxStaticText* m_ConnectionStatus = nullptr;
	wxStaticText* m_LastErrorText = nullptr;
	wxTipWindow* tip = nullptr;
	ModbusGraphFrame* m_GraphFrame = nullptr;


	wxDECLARE_EVENT_TABLE();
};

class ModbusLogPanel : public wxPanel, public IModbusValueObserver, public IModbusLogView
{
public:
	ModbusLogPanel(wxWindow* parent);
	~ModbusLogPanel() override;

	void AppendLog(std::chrono::steady_clock::time_point& t1, uint8_t direction, uint8_t fcode, uint8_t error, const std::vector<uint8_t>& data) override;
	void OnMaxEntriesReached() override;
	void RefreshItems() override;
	void QueueValueChanges(IModbusValueObserver::Table table, const std::vector<uint8_t>& rows) override;
	void ClearRecordingsFromGrid();
	void On10MsTimer();
	void OnKeyDown(wxKeyEvent& evt);

	wxListBox* m_DataLog = nullptr;
	wxStaticBoxSizer* static_box = nullptr;
	wxGrid* m_grid = nullptr;

private:
	void OnSize(wxSizeEvent& event);

	wxButton* m_RecordingStart = nullptr;
	wxButton* m_RecordingPause = nullptr;
	wxButton* m_RecordingStop = nullptr;
	wxButton* m_RecordingClear = nullptr;
	wxButton* m_AutoScrollBtn = nullptr;
	wxButton* m_RecordingSave = nullptr;

	bool m_AutoScroll = false;
	size_t cnt = 0;
	bool is_something_inserted = false;
	std::size_t inserted_until = 0;
	std::array<PendingModbusRowUpdates, 4> m_pendingValueChanges;

	wxDECLARE_EVENT_TABLE();
};

class ModbusSpecialRegisterPanel : public wxPanel
{
public:
	ModbusSpecialRegisterPanel(wxWindow* parent);
	~ModbusSpecialRegisterPanel() = default;

	void On10MsTimer();
	void OnKeyDown(wxKeyEvent& evt);
	void AppendLog(std::chrono::steady_clock::time_point t1, const std::vector<uint16_t>& data);
	void ClearRecordingsFromGrid();

	wxListBox* m_DataLog = nullptr;
	wxStaticBoxSizer* static_box = nullptr;
	wxGrid* m_grid = nullptr;

private:
	void OnSize(wxSizeEvent& event);

	wxButton* m_RecordingStart = nullptr;
	wxButton* m_RecordingPause = nullptr;
	wxButton* m_RecordingStop = nullptr;
	wxButton* m_RecordingClear = nullptr;
	wxButton* m_AutoScrollBtn = nullptr;
	wxButton* m_RecordingSave = nullptr;

	bool m_AutoScroll = true;
	size_t cnt = 0;
	bool is_something_inserted = false;
	std::size_t inserted_until = 0;

	wxDECLARE_EVENT_TABLE();
};

class ModbusMasterPanel : public wxPanel
{
public:
	ModbusMasterPanel(wxWindow* parent);
	~ModbusMasterPanel();

	void UpdateSubpanels();
	void On10MsTimer();

	wxAuiNotebook* m_notebook = nullptr;
	ModbusDataPanel* data_panel = nullptr;
	ModbusLogPanel* log_panel = nullptr;
	ModbusSpecialRegisterPanel* special_panel = nullptr;

private:
	void OnSize(wxSizeEvent& evt);
	void Changeing(wxAuiNotebookEvent& event);

	wxAuiManager m_mgr;

	wxDECLARE_EVENT_TABLE();
};


