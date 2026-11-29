#pragma once

#include "TimeTrackerBilling.hpp"

#include <functional>
#include <wx/string.h>

class TimeTracker;
class wxBoxSizer;
class wxBookCtrlEvent;
class wxButton;
class wxCheckBox;
class wxChoice;
class wxListBox;
class wxNotebook;
class wxPanel;
class wxStaticText;
class wxString;
class wxTextCtrl;
class wxTreeListCtrl;
class wxTreeListItem;
class wxWindow;

class TimeTrackerWorkspace
{
public:
    TimeTrackerWorkspace(wxNotebook& book, TimeTracker& tracker, time_tracker_billing::Storage& storage,
        std::function<bool()> timer_running, std::function<void()> reload_time,
        wxString executable_path);
    ~TimeTrackerWorkspace();
    void AddTimerSelectors(wxWindow* page, wxBoxSizer* row);
    void EnableTimerSelectors(bool enable);
    [[nodiscard]] std::optional<int> TimerProject() const;
    [[nodiscard]] bool RequiresTimerProject() const;
    [[nodiscard]] wxString ProjectLabel(std::optional<int> project_id) const;
    void AddManualTime();
    void AssignTime(const std::vector<int>& entry_ids);
    void RefreshVisibleReport();
    void ResetReportPeriod();

private:
    using Company = time_tracker_billing::Company;
    using Project = time_tracker_billing::Project;
    using ReportEntry = time_tracker_billing::ReportEntry;
    using IssuedInvoice = time_tracker_billing::IssuedInvoice;

    void BuildManagement();
    void OnPageChanged(wxBookCtrlEvent& event);
    void BuildReports();
    void BuildInvoices();
    void ReloadCatalog();
    void RefreshManagement(int company_id = 0, int project_id = 0);
    void RefreshTimerProjects(int project_id = 0);
    void RefreshReportProjects(int project_id = 0);
    void EditCompany(bool create);
    void EditProject(bool create);
    void ToggleCompanyArchive();
    void ToggleProjectArchive();
    void EditSupplier();
    void RefreshReport(bool show_error = false);
    [[nodiscard]] std::optional<time_tracker_billing::ReportFilter> GetFilter() const;
    [[nodiscard]] std::vector<int> SelectedEntries() const;
    void EditReportEntry();
    void EditTime(const ReportEntry* entry);
    void CreateInvoice();
    void RefreshInvoices(int select_id = 0);
    [[nodiscard]] const IssuedInvoice* SelectedInvoice() const;
    void Error(const wxString& message) const;
    void StorageError() const;
    [[nodiscard]] bool CanEditTime() const;

    wxNotebook& m_book;
    TimeTracker& m_tracker;
    time_tracker_billing::Storage& m_storage;
    std::function<bool()> m_timerRunning;
    std::function<void()> m_reloadTime;
    wxString m_executablePath;
    std::vector<Company> m_companies;
    std::vector<Project> m_projects;
    std::vector<ReportEntry> m_entries;
    std::vector<IssuedInvoice> m_invoices;
    wxPanel* m_managementPage{};
    wxPanel* m_reportPage{};
    wxPanel* m_invoicePage{};
    wxListBox* m_manageCompany{};
    wxListBox* m_manageProject{};
    wxButton* m_archiveCompany{};
    wxButton* m_archiveProject{};
    wxButton* m_newProject{};
    wxButton* m_editCompany{};
    wxButton* m_editProject{};
    wxChoice* m_timerCompany{};
    wxChoice* m_timerProject{};
    wxChoice* m_reportCompany{};
    wxChoice* m_reportProject{};
    wxTextCtrl* m_reportFrom{};
    wxTextCtrl* m_reportThrough{};
    wxCheckBox* m_uninvoicedOnly{};
    wxTreeListCtrl* m_reportTree{};
    wxStaticText* m_total{};
    wxButton* m_createInvoice{};
    wxListBox* m_invoiceList{};
};
