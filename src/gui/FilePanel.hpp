#pragma once

#include <inttypes.h>
#include <wx/wx.h>
#include <wx/treelist.h>
#include <wx/timer.h>

#include <filesystem>
#include <map>
#include <memory>

class MyComparator : public wxTreeListItemComparator
{
public:
	virtual int Compare(wxTreeListCtrl* treelist, unsigned column, wxTreeListItem item1, wxTreeListItem item2) override;

private:
	int64_t GetSizeFromText(const wxString& text) const;
};

class FilePanel : public wxPanel
{
public:
	FilePanel(wxFrame* parent);
	~FilePanel();

	void OnSize(wxSizeEvent& evt);
	void OnItemActivated(wxTreeListEvent& evt);
	void GenerateTree();
	void ClearTree();

private:
	wxButton* m_OkButton = nullptr;
	wxTextCtrl* m_DirText = nullptr;
	wxStaticText* m_ProcessInfo = nullptr;
	wxButton* m_Generate = nullptr;
	wxButton* m_Clear = nullptr;
	wxTreeListCtrl* tree = nullptr;
	MyComparator m_comparator;

	struct Scan;
	struct Scanner;
	void ApplyScanBatch(wxTimerEvent&);

	wxTimer m_scanTimer;
	std::shared_ptr<Scan> m_scan;
	std::unique_ptr<Scanner> m_scanner;
	std::map<std::filesystem::path, wxTreeListItem> m_directories;
	wxDECLARE_EVENT_TABLE();
};
