#include "pch.hpp"
#include "TimeTrackerWorkspace.hpp"

#include "TimeTracker.hpp"
#include "TimeTrackerInvoiceExport.hpp"

#include <wx/checklst.h>
#include <wx/html/htmlwin.h>
#include <wx/listbox.h>
#include <wx/notebook.h>
#include <wx/treelist.h>

#include <boost/date_time/posix_time/posix_time.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace billing = time_tracker_billing;
namespace greg = boost::gregorian;
namespace posix = boost::posix_time;

namespace
{
const posix::ptime kEpoch(greg::date(1970, 1, 1));
constexpr int kAll = -1;

wxString Gui(const std::string& text) { return wxString::FromUTF8(text); }
std::string Utf8(const wxString& text) { return text.utf8_string(); }

template<class Item>
const Item* ById(const std::vector<Item>& items, int id)
{
    const auto match = std::ranges::find(items, id, &Item::id);
    return match == items.end() ? nullptr : &*match;
}

// IDs stay with the items even when an archived item is hidden or names change.
class ItemId : public wxClientData
{
public:
    explicit ItemId(int value) : value(value) {}
    int value;
};

void AddItem(wxItemContainer& control, const wxString& label, int id)
{
    control.Append(label, new ItemId(id));
}

int Selection(const wxItemContainer& control)
{
    const int selection = control.GetSelection();
    return selection == wxNOT_FOUND ? kAll : static_cast<ItemId*>(control.GetClientObject(selection))->value;
}

void Select(wxItemContainer& control, int id)
{
    for(unsigned i = 0; i < control.GetCount(); ++i)
    {
        if(static_cast<ItemId*>(control.GetClientObject(i))->value == id)
        {
            control.SetSelection(i);
            return;
        }
    }
    if(control.GetCount())
        control.SetSelection(0);
}

wxString Name(const std::string& name, bool archived)
{
    return Gui(name) + (archived ? " (archived)" : "");
}

template<class Handler>
wxButton* Button(wxWindow* parent, wxBoxSizer* row, const wxString& label, Handler handler)
{
    auto* button = new wxButton(parent, wxID_ANY, label);
    row->Add(button, 0, wxRIGHT, parent->FromDIP(6));
    button->Bind(wxEVT_BUTTON, [handler = std::move(handler)](wxCommandEvent&) { handler(); });
    return button;
}

class Form : public wxDialog
{
public:
    Form(wxWindow* parent, const wxString& title) : wxDialog(parent, wxID_ANY, title),
        body(new wxBoxSizer(wxVERTICAL)), fields(new wxFlexGridSizer(2, FromDIP(6), FromDIP(10)))
    {
        fields->AddGrowableCol(1);
        body->Add(fields, 1, wxALL | wxEXPAND, FromDIP(12));
    }

    void Add(const wxString& label, wxWindow* control)
    {
        fields->Add(new wxStaticText(this, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        fields->Add(control, 1, wxEXPAND);
    }

    wxTextCtrl* Text(const wxString& label, const wxString& value, bool multiline = false)
    {
        auto* control = new wxTextCtrl(this, wxID_ANY, value, wxDefaultPosition, FromDIP(wxSize(270, multiline ? 58 : -1)),
            multiline ? wxTE_MULTILINE : 0);
        Add(label, control);
        return control;
    }

    void Finish(const wxString& action)
    {
        auto* buttons = CreateStdDialogButtonSizer(wxOK | wxCANCEL);
        static_cast<wxButton*>(FindWindow(wxID_OK))->SetLabel(action);
        body->Add(buttons, 0, wxALL | wxEXPAND, FromDIP(12));
        SetSizerAndFit(body);
    }

private:
    wxBoxSizer* body;
    wxFlexGridSizer* fields;
};

std::string Value(const wxTextCtrl* field)
{
    return Utf8(field->GetValue().Trim().Trim(false));
}

std::optional<greg::date> Date(const std::string& text)
{
    if(text.size() != 10 || text[4] != '-' || text[7] != '-')
        return {};
    try
    {
        const auto date = greg::from_simple_string(text);
        if(greg::to_iso_extended_string(date) == text)
            return date;
    }
    catch(const std::exception&) {}
    return {};
}

std::optional<posix::ptime> Timestamp(const std::string& text)
{
    if(text.size() != 16 && text.size() != 19)
        return {};
    const auto day = Date(text.substr(0, 10));
    if(!day || text[10] != ' ')
        return {};
    try
    {
        const std::string clock = text.substr(11) + (text.size() == 16 ? ":00" : "");
        const auto time = posix::duration_from_string(clock);
        if(time.hours() < 24 && posix::to_simple_string(time) == clock)
            return posix::ptime(*day, time);
    }
    catch(const std::exception&) {}
    return {};
}

wxString TimestampLabel(const posix::ptime& time)
{
    return Gui(greg::to_iso_extended_string(time.date()) + " " + posix::to_simple_string(time.time_of_day()));
}

wxString Hours(std::int64_t seconds)
{
    return Gui(posix::to_simple_string(posix::seconds(seconds)));
}

void Preview(wxWindow* parent, const std::string& html, std::function<bool()> issue = {})
{
    wxDialog dialog(parent, wxID_ANY, issue ? "Invoice draft" : "Issued invoice", wxDefaultPosition,
        parent->FromDIP(wxSize(820, 660)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* page = new wxHtmlWindow(&dialog, wxID_ANY);
    page->SetFonts("Times New Roman", "Courier New");
    page->SetPage(Gui(html));
    layout->Add(page, 1, wxEXPAND | wxALL, dialog.FromDIP(8));
    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    if(issue)
    {
        Button(&dialog, actions, "Issue invoice", [&]
        {
            if(wxMessageBox("Issue this invoice and mark the included entries as invoiced?",
                "Issue invoice", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, &dialog) == wxYES && issue())
                dialog.EndModal(wxID_OK);
        });
    }
    Button(&dialog, actions, issue ? "Back" : "Close", [&] { dialog.EndModal(wxID_CANCEL); });
    layout->Add(actions, 0, wxALIGN_RIGHT | wxALL, dialog.FromDIP(8));
    dialog.SetSizer(layout);
    dialog.ShowModal();
}
}

TimeTrackerWorkspace::TimeTrackerWorkspace(wxNotebook& book, TimeTracker& tracker, billing::Storage& storage,
    std::function<bool()> timer_running, std::function<void()> reload_time, wxString executable_path)
    : m_book(book), m_tracker(tracker), m_storage(storage), m_timerRunning(std::move(timer_running)),
      m_reloadTime(std::move(reload_time)), m_executablePath(std::move(executable_path))
{
    BuildManagement();
    BuildReports();
    BuildInvoices();
    ResetReportPeriod();
    ReloadCatalog();
    m_book.Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, &TimeTrackerWorkspace::OnPageChanged, this);
}

TimeTrackerWorkspace::~TimeTrackerWorkspace()
{
    m_book.Unbind(wxEVT_NOTEBOOK_PAGE_CHANGED, &TimeTrackerWorkspace::OnPageChanged, this);
}

void TimeTrackerWorkspace::OnPageChanged(wxBookCtrlEvent& event)
{
    RefreshVisibleReport();
    if(m_book.GetCurrentPage() == m_invoicePage)
        RefreshInvoices(Selection(*m_invoiceList));
    event.Skip();
}

void TimeTrackerWorkspace::BuildManagement()
{
    m_managementPage = new wxPanel(&m_book);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* columns = new wxBoxSizer(wxHORIZONTAL);
    auto* companies = new wxStaticBoxSizer(wxVERTICAL, m_managementPage, "Companies");
    auto* projects = new wxStaticBoxSizer(wxVERTICAL, m_managementPage, "Projects");
    auto* company_box = companies->GetStaticBox();
    auto* project_box = projects->GetStaticBox();

    m_manageCompany = new wxListBox(company_box, wxID_ANY);
    m_manageProject = new wxListBox(project_box, wxID_ANY);
    auto* company_actions = new wxBoxSizer(wxHORIZONTAL);
    auto* project_actions = new wxBoxSizer(wxHORIZONTAL);
    Button(company_box, company_actions, "New company", [this] { EditCompany(true); });
    m_editCompany = Button(company_box, company_actions, "Edit", [this] { EditCompany(false); });
    m_archiveCompany = Button(company_box, company_actions, "Archive", [this] { ToggleCompanyArchive(); });
    m_newProject = Button(project_box, project_actions, "New project", [this] { EditProject(true); });
    m_editProject = Button(project_box, project_actions, "Edit", [this] { EditProject(false); });
    m_archiveProject = Button(project_box, project_actions, "Archive", [this] { ToggleProjectArchive(); });
    companies->Add(company_actions, 0, wxALL, m_book.FromDIP(5));
    projects->Add(project_actions, 0, wxALL, m_book.FromDIP(5));
    companies->Add(m_manageCompany, 1, wxEXPAND | wxALL, m_book.FromDIP(5));
    projects->Add(m_manageProject, 1, wxEXPAND | wxALL, m_book.FromDIP(5));
    columns->Add(companies, 1, wxEXPAND | wxRIGHT, m_book.FromDIP(8));
    columns->Add(projects, 1, wxEXPAND);
    auto* billing = new wxBoxSizer(wxHORIZONTAL);
    Button(m_managementPage, billing, "My billing details", [this] { EditSupplier(); });
    layout->Add(billing, 0, wxLEFT | wxTOP, m_book.FromDIP(8));
    layout->Add(columns, 1, wxEXPAND | wxALL, m_book.FromDIP(8));
    m_managementPage->SetSizer(layout);
    m_book.AddPage(m_managementPage, "Companies && Projects");

    m_manageCompany->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&) { RefreshManagement(Selection(*m_manageCompany)); });
    m_manageProject->Bind(wxEVT_LISTBOX, [this](wxCommandEvent&)
    {
        const auto* project = ById(m_projects, Selection(*m_manageProject));
        m_archiveProject->SetLabel(project && project->archived ? "Restore" : "Archive");
    });
    m_manageCompany->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) { EditCompany(false); });
    m_manageProject->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) { EditProject(false); });
}

void TimeTrackerWorkspace::BuildReports()
{
    m_reportPage = new wxPanel(&m_book);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* filters = new wxFlexGridSizer(4, m_book.FromDIP(5), m_book.FromDIP(8));
    filters->AddGrowableCol(1);
    filters->AddGrowableCol(3);
    const auto field = [&](const wxString& label, wxWindow* control)
    {
        filters->Add(new wxStaticText(m_reportPage, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        filters->Add(control, 1, wxEXPAND);
    };
    m_reportCompany = new wxChoice(m_reportPage, wxID_ANY);
    m_reportProject = new wxChoice(m_reportPage, wxID_ANY);
    m_reportFrom = new wxTextCtrl(m_reportPage, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    m_reportThrough = new wxTextCtrl(m_reportPage, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    field("Company", m_reportCompany);
    field("Project", m_reportProject);
    field("From (YYYY-MM-DD)", m_reportFrom);
    field("Through (YYYY-MM-DD)", m_reportThrough);
    m_reportFrom->SetToolTip("The date range filters by the start date of each entry.");
    m_reportThrough->SetToolTip("The end date is inclusive.");
    layout->Add(filters, 0, wxEXPAND | wxALL, m_book.FromDIP(8));

    auto* report_actions = new wxBoxSizer(wxHORIZONTAL);
    m_uninvoicedOnly = new wxCheckBox(m_reportPage, wxID_ANY, "Uninvoiced only");
    report_actions->Add(m_uninvoicedOnly, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, m_book.FromDIP(8));
    Button(m_reportPage, report_actions, "Apply", [this] { RefreshReport(true); });
    Button(m_reportPage, report_actions, "Timesheet month", [this] { ResetReportPeriod(); RefreshReport(true); });
    m_createInvoice = Button(m_reportPage, report_actions, "Create invoice", [this] { CreateInvoice(); });
    m_createInvoice->Disable();
    layout->Add(report_actions, 0, wxLEFT | wxBOTTOM, m_book.FromDIP(8));

    m_reportTree = new wxTreeListCtrl(m_reportPage, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTL_MULTIPLE);
    m_reportTree->AppendColumn("Company / Project / Entry date", m_book.FromDIP(235));
    m_reportTree->AppendColumn("Start", m_book.FromDIP(77));
    m_reportTree->AppendColumn("End", m_book.FromDIP(77));
    m_reportTree->AppendColumn("Hours", m_book.FromDIP(87));
    m_reportTree->AppendColumn("Note", m_book.FromDIP(225));
    m_reportTree->AppendColumn("Status", m_book.FromDIP(160));
    auto* entry_actions = new wxBoxSizer(wxHORIZONTAL);
    Button(m_reportPage, entry_actions, "Add time", [this] { AddManualTime(); });
    Button(m_reportPage, entry_actions, "Edit selected time", [this] { EditReportEntry(); });
    Button(m_reportPage, entry_actions, "Assign selected to project", [this] { AssignTime(SelectedEntries()); });
    layout->Add(entry_actions, 0, wxLEFT | wxBOTTOM, m_book.FromDIP(8));
    m_total = new wxStaticText(m_reportPage, wxID_ANY, "");
    layout->Add(m_total, 0, wxLEFT | wxBOTTOM, m_book.FromDIP(8));
    layout->Add(m_reportTree, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, m_book.FromDIP(8));
    m_reportPage->SetSizer(layout);
    m_book.AddPage(m_reportPage, "Reports");

    m_reportCompany->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { RefreshReportProjects(); RefreshReport(true); });
    m_reportProject->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { RefreshReport(true); });
    m_uninvoicedOnly->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { RefreshReport(true); });
    m_reportFrom->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { RefreshReport(true); });
    m_reportThrough->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { RefreshReport(true); });
}

void TimeTrackerWorkspace::BuildInvoices()
{
    m_invoicePage = new wxPanel(&m_book);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    m_invoiceList = new wxListBox(m_invoicePage, wxID_ANY);
    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    Button(m_invoicePage, actions, "Preview", [this]
    {
        if(const auto* invoice = SelectedInvoice())
            Preview(m_invoicePage, billing::RenderIssuedInvoice(invoice->html));
    });
    Button(m_invoicePage, actions, "Export DOC + PDF", [this]
    {
        if(const auto* invoice = SelectedInvoice())
            ExportTimeTrackerInvoice(m_invoicePage, *invoice, m_executablePath);
    });
    Button(m_invoicePage, actions, "My billing details", [this] { EditSupplier(); });
    layout->Add(actions, 0, wxLEFT | wxTOP, m_book.FromDIP(8));
    layout->Add(m_invoiceList, 1, wxEXPAND | wxALL, m_book.FromDIP(8));
    m_invoicePage->SetSizer(layout);
    m_book.AddPage(m_invoicePage, "Invoices");
}

void TimeTrackerWorkspace::AddTimerSelectors(wxWindow* page, wxBoxSizer* row)
{
    const auto field = [&](const wxString& label, wxChoice*& choice)
    {
        row->Add(new wxStaticText(page, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, page->FromDIP(5));
        choice = new wxChoice(page, wxID_ANY, wxDefaultPosition, page->FromDIP(wxSize(155, -1)));
        row->Add(choice, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, page->FromDIP(8));
    };
    field("Company", m_timerCompany);
    field("Project", m_timerProject);
    m_timerCompany->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { RefreshTimerProjects(); });
    ReloadCatalog();
}

void TimeTrackerWorkspace::EnableTimerSelectors(bool enable)
{
    m_timerCompany->Enable(enable);
    m_timerProject->Enable(enable && Selection(*m_timerCompany) > 0);
}

std::optional<int> TimeTrackerWorkspace::TimerProject() const
{
    const int id = Selection(*m_timerProject);
    return id > 0 ? std::optional{id} : std::nullopt;
}

bool TimeTrackerWorkspace::RequiresTimerProject() const
{
    return Selection(*m_timerCompany) > 0 && !TimerProject();
}

wxString TimeTrackerWorkspace::ProjectLabel(std::optional<int> project_id) const
{
    if(const auto* project = ById(m_projects, project_id.value_or(0)))
    {
        if(const auto* company = ById(m_companies, project->company_id))
            return Gui(company->name) + " / " + Gui(project->name);
    }
    return "Unassigned";
}

void TimeTrackerWorkspace::ReloadCatalog()
{
    auto companies = m_storage.Companies();
    auto projects = m_storage.Projects();
    if(!companies || !projects)
    {
        StorageError();
        return;
    }
    m_companies = std::move(*companies);
    m_projects = std::move(*projects);
    RefreshManagement(Selection(*m_manageCompany), Selection(*m_manageProject));

    const int company_id = Selection(*m_reportCompany);
    const int project_id = Selection(*m_reportProject);
    m_reportCompany->Clear();
    AddItem(*m_reportCompany, "All companies", kAll);
    AddItem(*m_reportCompany, "Unassigned", 0);
    for(const auto& company : m_companies)
        AddItem(*m_reportCompany, Name(company.name, company.archived), company.id);
    Select(*m_reportCompany, company_id);
    RefreshReportProjects(project_id);

    if(m_timerCompany)
    {
        const int timer_company = Selection(*m_timerCompany);
        const int timer_project = Selection(*m_timerProject);
        m_timerCompany->Clear();
        AddItem(*m_timerCompany, "Unassigned", 0);
        for(const auto& company : m_companies)
        {
            if(!company.archived)
                AddItem(*m_timerCompany, Gui(company.name), company.id);
        }
        Select(*m_timerCompany, timer_company);
        RefreshTimerProjects(timer_project);
    }
    RefreshVisibleReport();
}

void TimeTrackerWorkspace::RefreshManagement(int company_id, int project_id)
{
    m_manageCompany->Clear();
    for(const auto& company : m_companies)
        AddItem(*m_manageCompany, Name(company.name, company.archived), company.id);
    Select(*m_manageCompany, company_id);
    const auto* company = ById(m_companies, Selection(*m_manageCompany));
    m_manageProject->Clear();
    if(company)
    {
        for(const auto& project : m_projects)
        {
            if(project.company_id == company->id)
                AddItem(*m_manageProject, Name(project.name, project.archived), project.id);
        }
    }
    Select(*m_manageProject, project_id);
    const auto* project = ById(m_projects, Selection(*m_manageProject));
    m_editCompany->Enable(company != nullptr);
    m_archiveCompany->Enable(company != nullptr);
    m_archiveCompany->SetLabel(company && company->archived ? "Restore" : "Archive");
    m_newProject->Enable(company && !company->archived);
    m_editProject->Enable(project != nullptr);
    m_archiveProject->Enable(project != nullptr);
    m_archiveProject->SetLabel(project && project->archived ? "Restore" : "Archive");
}

void TimeTrackerWorkspace::RefreshTimerProjects(int project_id)
{
    const int company_id = Selection(*m_timerCompany);
    m_timerProject->Clear();
    AddItem(*m_timerProject, company_id > 0 ? "Choose project" : "Unassigned", 0);
    for(const auto& project : m_projects)
    {
        if(project.company_id == company_id && !project.archived)
            AddItem(*m_timerProject, Gui(project.name), project.id);
    }
    Select(*m_timerProject, project_id);
    EnableTimerSelectors(!m_timerRunning());
}

void TimeTrackerWorkspace::RefreshReportProjects(int project_id)
{
    const int company_id = Selection(*m_reportCompany);
    m_reportProject->Clear();
    AddItem(*m_reportProject, "All projects", kAll);
    for(const auto& project : m_projects)
    {
        if(project.company_id == company_id)
            AddItem(*m_reportProject, Name(project.name, project.archived), project.id);
    }
    Select(*m_reportProject, project_id);
    m_reportProject->Enable(company_id > 0);
}

void TimeTrackerWorkspace::EditCompany(bool create)
{
    auto company = Company{};
    if(create)
        company.rate_cents = std::clamp(m_tracker.GetHourlyRate(), 0, 999999) * 100;
    else if(const auto* selected = ById(m_companies, Selection(*m_manageCompany)))
        company = *selected;
    else
        return;

    Form form(m_managementPage, create ? "New company" : "Edit company");
    const auto name = form.Text("Company name", Gui(company.name));
    const auto address = form.Text("Billing address", Gui(company.address), true);
    const auto email = form.Text("Billing email", Gui(company.email));
    const auto vat_id = form.Text("VAT ID", Gui(company.vat_id));
    const auto rate = form.Text("Default hourly rate", Gui(billing::FormatDecimal(company.rate_cents)));
    const auto currency = form.Text("Currency (e.g. EUR)", Gui(company.currency));
    const auto terms = form.Text("Payment due after (days)", wxString::Format("%d", company.payment_days));
    const auto vat = form.Text("VAT (%)", Gui(billing::FormatDecimal(company.vat_basis_points, true)));
    form.Finish("Save company");
    while(form.ShowModal() == wxID_OK)
    {
        const auto rate_cents = billing::ParseDecimal(Value(rate));
        const auto vat_bp = billing::ParseDecimal(Value(vat));
        long days = 0;
        company.name = Value(name);
        company.currency = Utf8(currency->GetValue().Trim().Trim(false).Upper());
        if(company.name.empty() || !rate_cents || !vat_bp || *vat_bp > 10000 ||
           company.currency.size() != 3 || !std::ranges::all_of(company.currency, [](char c) { return c >= 'A' && c <= 'Z'; }) ||
           !terms->GetValue().ToLong(&days) || days < 0 || days > 365)
        {
            Error("Enter a name, a valid hourly rate, a three-letter currency code, payment terms from 0 to 365 days, and VAT from 0 to 100%.");
            continue;
        }
        company.address = Value(address);
        company.email = Value(email);
        company.vat_id = Value(vat_id);
        company.rate_cents = *rate_cents;
        company.payment_days = static_cast<int>(days);
        company.vat_basis_points = *vat_bp;
        if(!m_storage.SaveCompany(company))
        {
            StorageError();
            continue;
        }
        ReloadCatalog();
        const auto match = std::ranges::find(m_companies, company.name, &Company::name);
        if(match != m_companies.end())
            RefreshManagement(match->id);
        m_reloadTime();
        return;
    }
}

void TimeTrackerWorkspace::EditProject(bool create)
{
    const auto* company = ById(m_companies, Selection(*m_manageCompany));
    if(!company || (create && company->archived))
        return;
    Project project;
    project.company_id = company->id;
    if(!create)
    {
        const auto* selected = ById(m_projects, Selection(*m_manageProject));
        if(!selected)
            return;
        project = *selected;
    }

    Form form(m_managementPage, create ? "New project" : "Edit project");
    const auto name = form.Text("Project name", Gui(project.name));
    const auto rate = form.Text("Hourly rate (blank to inherit)",
        project.rate_cents ? Gui(billing::FormatDecimal(*project.rate_cents)) : wxString{});
    form.Finish("Save project");
    while(form.ShowModal() == wxID_OK)
    {
        project.name = Value(name);
        const auto rate_text = Value(rate);
        project.rate_cents = billing::ParseDecimal(rate_text);
        if(project.name.empty() || (!rate_text.empty() && !project.rate_cents))
        {
            Error("Enter a project name and a valid hourly rate, or leave the rate blank to use the company rate.");
            continue;
        }
        if(!m_storage.SaveProject(project))
        {
            StorageError();
            continue;
        }
        ReloadCatalog();
        const auto match = std::ranges::find_if(m_projects, [&](const Project& item)
        {
            return item.company_id == project.company_id && item.name == project.name;
        });
        if(match != m_projects.end())
            RefreshManagement(project.company_id, match->id);
        m_reloadTime();
        return;
    }
}

void TimeTrackerWorkspace::ToggleCompanyArchive()
{
    const auto* selected = ById(m_companies, Selection(*m_manageCompany));
    if(!selected)
        return;
    auto company = *selected;
    company.archived = !company.archived;
    if(m_storage.SaveCompany(company))
        ReloadCatalog();
    else
        StorageError();
}

void TimeTrackerWorkspace::ToggleProjectArchive()
{
    const auto* selected = ById(m_projects, Selection(*m_manageProject));
    if(!selected)
        return;
    auto project = *selected;
    project.archived = !project.archived;
    if(m_storage.SaveProject(project))
        ReloadCatalog();
    else
        StorageError();
}

void TimeTrackerWorkspace::EditSupplier()
{
    const auto supplier = m_storage.BillingSupplier();
    if(!supplier)
    {
        StorageError();
        return;
    }
    Form form(&m_book, "My billing details");
    const auto name = form.Text("Name or business name", Gui(supplier->name));
    const auto address = form.Text("Address", Gui(supplier->address), true);
    const auto business_id = form.Text("Business ID", Gui(supplier->business_id));
    const auto tax_id = form.Text("Tax ID", Gui(supplier->tax_id));
    const auto vat_id = form.Text("VAT ID", Gui(supplier->vat_id));
    const auto email = form.Text("Email", Gui(supplier->email));
    const auto phone = form.Text("Phone", Gui(supplier->phone));
    const auto bank = form.Text("Bank", Gui(supplier->bank));
    const auto iban = form.Text("IBAN", Gui(supplier->iban));
    form.Finish("Save billing details");
    while(form.ShowModal() == wxID_OK)
    {
        if(Value(name).empty())
        {
            Error("Enter your name or business name.");
            continue;
        }
        if(m_storage.SaveSupplier({Value(name), Value(address), Value(business_id), Value(tax_id),
                Value(vat_id), Value(email), Value(phone), Value(bank), Value(iban)}))
            return;
        StorageError();
    }
}

void TimeTrackerWorkspace::ResetReportPeriod()
{
    auto month = greg::day_clock::local_day();
    if(m_tracker.GetYear() >= 1400 && m_tracker.GetMonth() >= 1 && m_tracker.GetMonth() <= 12)
        month = greg::date(m_tracker.GetYear(), m_tracker.GetMonth(), 1);
    m_reportFrom->ChangeValue(Gui(greg::to_iso_extended_string(greg::date(month.year(), month.month(), 1))));
    m_reportThrough->ChangeValue(Gui(greg::to_iso_extended_string(month.end_of_month())));
}

std::optional<billing::ReportFilter> TimeTrackerWorkspace::GetFilter() const
{
    const auto from = Date(Value(m_reportFrom));
    const auto through = Date(Value(m_reportThrough));
    if(!from || !through || *from > *through)
        return {};
    const int company_id = Selection(*m_reportCompany);
    const int project_id = Selection(*m_reportProject);
    return billing::ReportFilter{(posix::ptime(*from) - kEpoch).total_seconds(),
        (posix::ptime(*through, posix::seconds(86399)) - kEpoch).total_seconds(),
        company_id == kAll ? std::nullopt : std::optional{company_id},
        project_id == kAll ? std::nullopt : std::optional{project_id}, m_uninvoicedOnly->GetValue()};
}

void TimeTrackerWorkspace::RefreshVisibleReport()
{
    if(m_book.GetCurrentPage() == m_reportPage)
        RefreshReport();
}

void TimeTrackerWorkspace::RefreshReport(bool show_error)
{
    const auto filter = GetFilter();
    m_reportTree->DeleteAllItems();
    m_entries.clear();
    m_total->SetLabel("");
    m_createInvoice->Enable(filter && filter->company_id.value_or(0) > 0);
    if(!filter)
    {
        m_total->SetLabel("Enter a valid date range.");
        return;
    }
    auto entries = m_storage.Report(*filter);
    if(!entries)
    {
        m_total->SetLabel("Report could not be loaded.");
        if(show_error)
            StorageError();
        return;
    }
    m_entries = std::move(*entries);
    struct Group { wxTreeListItem item; std::int64_t seconds{}; };
    std::map<int, Group> companies;
    std::map<int, Group> projects;
    std::int64_t total = 0;
    for(const auto& entry : m_entries)
    {
        auto& company = companies[entry.company_id];
        auto& project = projects[entry.project_id];
        if(!company.item.IsOk())
            company.item = m_reportTree->AppendItem(m_reportTree->GetRootItem(),
                entry.company_id ? Gui(entry.company) : wxString("Unassigned"));
        if(!project.item.IsOk())
            project.item = m_reportTree->AppendItem(company.item, entry.project_id ? Gui(entry.project) : wxString("No project"));
        const auto start = kEpoch + posix::seconds(entry.start);
        const auto end = kEpoch + posix::seconds(entry.end);
        const auto item = m_reportTree->AppendItem(project.item, Gui(greg::to_iso_extended_string(start.date())),
            -1, -1, new ItemId(entry.id));
        m_reportTree->SetItemText(item, 1, Gui(posix::to_simple_string(start.time_of_day())));
        m_reportTree->SetItemText(item, 2, start.date() == end.date() ? Gui(posix::to_simple_string(end.time_of_day()))
            : TimestampLabel(end));
        m_reportTree->SetItemText(item, 3, Hours(entry.BillableSeconds()));
        m_reportTree->SetItemText(item, 4, Gui(entry.comment));
        wxString status = entry.invoice_number.empty() ? wxString("Uninvoiced") : "Invoice " + Gui(entry.invoice_number);
        if(entry.overlap)
            status += " / Overlap";
        else if(entry.end <= entry.start)
            status += " / No positive duration";
        m_reportTree->SetItemText(item, 5, status);
        company.seconds += entry.BillableSeconds();
        project.seconds += entry.BillableSeconds();
        total += entry.BillableSeconds();
    }
    for(const auto& [id, group] : companies)
    {
        m_reportTree->SetItemText(group.item, 3, Hours(group.seconds));
        if(filter->company_id)
            m_reportTree->Expand(group.item);
    }
    for(const auto& [id, group] : projects)
    {
        m_reportTree->SetItemText(group.item, 3, Hours(group.seconds));
        if(filter->project_id || filter->company_id == 0)
            m_reportTree->Expand(group.item);
    }
    m_total->SetLabel(m_entries.empty() ? wxString("No time entries in this report.") :
        "Total hours: " + Hours(total) + wxString::Format("    Entries: %zu", m_entries.size()));
    m_reportPage->Layout();
}

std::vector<int> TimeTrackerWorkspace::SelectedEntries() const
{
    wxTreeListItems selected;
    m_reportTree->GetSelections(selected);
    std::set<int> ids;
    const auto collect = [&](const auto& self, wxTreeListItem item) -> void
    {
        if(const auto* data = static_cast<ItemId*>(m_reportTree->GetItemData(item)))
            ids.insert(data->value);
        for(auto child = m_reportTree->GetFirstChild(item); child.IsOk(); child = m_reportTree->GetNextSibling(child))
            self(self, child);
    };
    for(const auto& item : selected)
        collect(collect, item);
    return {ids.begin(), ids.end()};
}

void TimeTrackerWorkspace::AssignTime(const std::vector<int>& entry_ids)
{
    if(entry_ids.empty())
    {
        Error("Select at least one entry, project, or company in the report.");
        return;
    }
    if(!CanEditTime())
        return;
    Form form(&m_book, "Assign time to project");
    auto* choice = new wxChoice(&form, wxID_ANY);
    AddItem(*choice, "Unassigned", 0);
    for(const auto& company : m_companies)
    {
        if(company.archived)
            continue;
        for(const auto& project : m_projects)
        {
            if(!project.archived && project.company_id == company.id)
                AddItem(*choice, ProjectLabel(project.id), project.id);
        }
    }
    Select(*choice, TimerProject().value_or(0));
    form.Add(wxString::Format("Project for %zu entries", entry_ids.size()), choice);
    form.Finish("Assign");
    if(form.ShowModal() != wxID_OK || !CanEditTime())
        return;
    const int project_id = Selection(*choice);
    if(!m_storage.Assign(entry_ids, project_id > 0 ? std::optional{project_id} : std::nullopt))
    {
        StorageError();
        return;
    }
    m_reloadTime();
    RefreshVisibleReport();
}

void TimeTrackerWorkspace::AddManualTime() { EditTime(nullptr); }

void TimeTrackerWorkspace::EditReportEntry()
{
    const auto selected = SelectedEntries();
    if(selected.size() != 1)
    {
        Error("Select one time entry to edit.");
        return;
    }
    if(const auto* entry = ById(m_entries, selected.front()))
        EditTime(entry);
}

void TimeTrackerWorkspace::EditTime(const ReportEntry* entry)
{
    if(!CanEditTime())
        return;
    if(entry && !entry->invoice_number.empty())
    {
        Error("This entry is linked to an issued invoice.");
        return;
    }
    // A modal dialog can dispatch other events. Keep an owned copy of the selected row.
    const std::optional<ReportEntry> existing = entry ? std::optional{*entry} : std::nullopt;
    const auto now = posix::second_clock::local_time();
    Form form(&m_book, existing ? "Edit time" : "Add time");
    const auto from = form.Text("Start (YYYY-MM-DD HH:MM)", TimestampLabel(existing ? kEpoch + posix::seconds(existing->start) : now));
    const auto through = form.Text("End (YYYY-MM-DD HH:MM)", TimestampLabel(existing ? kEpoch + posix::seconds(existing->end) : now));
    const auto note = form.Text("Note", existing ? Gui(existing->comment) : wxString{}, true);
    wxChoice* project_choice = nullptr;
    if(!existing)
    {
        project_choice = new wxChoice(&form, wxID_ANY);
        AddItem(*project_choice, "Unassigned", 0);
        for(const auto& company : m_companies)
        {
            if(company.archived)
                continue;
            for(const auto& project : m_projects)
            {
                if(!project.archived && project.company_id == company.id)
                    AddItem(*project_choice, ProjectLabel(project.id), project.id);
            }
        }
        Select(*project_choice, TimerProject().value_or(0));
        form.Add("Project", project_choice);
    }
    form.Finish("Save time");
    while(form.ShowModal() == wxID_OK && CanEditTime())
    {
        const auto start = Timestamp(Value(from));
        const auto end = Timestamp(Value(through));
        if(!start || !end || *end <= *start)
        {
            Error("Enter a valid start and end date/time, with the end after the start.");
            continue;
        }
        const int project_id = project_choice ? Selection(*project_choice) : 0;
        const bool saved = existing
            ? m_storage.Update(existing->id, (*start - kEpoch).total_seconds(), (*end - kEpoch).total_seconds(), Value(note))
            : m_tracker.AddEntry(*start, *end, Value(note), 0, project_id > 0 ? std::optional{project_id} : std::nullopt) != nullptr;
        if(!saved)
        {
            StorageError();
            continue;
        }
        m_reloadTime();
        RefreshVisibleReport();
        return;
    }
}

void TimeTrackerWorkspace::CreateInvoice()
{
    if(!CanEditTime())
        return;
    auto filter = GetFilter();
    if(!filter || filter->company_id.value_or(0) <= 0)
    {
        Error("Select a company and a billing period.");
        return;
    }
    const auto companies = m_storage.Companies();
    const auto supplier = m_storage.BillingSupplier();
    const auto issued = m_storage.Invoices();
    if(!companies || !supplier || !issued)
    {
        StorageError();
        return;
    }
    const auto* company = ById(*companies, *filter->company_id);
    if(!company)
        return;
    if(supplier->name.empty())
    {
        Error("Save My billing details before creating an invoice.");
        EditSupplier();
        return;
    }
    filter->uninvoiced_only = true;
    auto candidates = m_storage.Report(*filter);
    if(!candidates)
    {
        StorageError();
        return;
    }
    const auto excluded = std::erase_if(*candidates, [](const ReportEntry& entry) { return !entry.BillableSeconds(); });
    if(candidates->empty())
    {
        Error("There are no valid uninvoiced entries in this selection. Check the report for overlaps or incomplete entries.");
        return;
    }

    const auto today = greg::day_clock::local_day();
    const auto prefix = greg::to_iso_string(today).substr(0, 6);
    std::string default_number;
    for(int suffix = 1; ; ++suffix)
    {
        default_number = prefix + Utf8(wxString::Format("-%03d", suffix));
        if(!std::ranges::contains(*issued, default_number, &IssuedInvoice::number))
            break;
    }
    Form form(m_reportPage, "Create invoice for " + Gui(company->name));
    const auto number = form.Text("Invoice number", Gui(default_number));
    const auto invoice_date = form.Text("Invoice date (YYYY-MM-DD)", Gui(greg::to_iso_extended_string(today)));
    const auto supply_date = form.Text("Supply date (YYYY-MM-DD)", m_reportThrough->GetValue());
    const auto due_date = form.Text("Due date (YYYY-MM-DD)",
        Gui(greg::to_iso_extended_string(today + greg::days(company->payment_days))));
    auto* list = new wxCheckListBox(&form, wxID_ANY, wxDefaultPosition, form.FromDIP(wxSize(540, 230)));
    for(const auto& entry : *candidates)
    {
        const auto item = list->Append(TimestampLabel(kEpoch + posix::seconds(entry.start)) + "  |  " +
            Gui(entry.project) + "  |  " + Hours(entry.BillableSeconds()) + "  |  " + Gui(entry.comment));
        list->Check(item);
    }
    if(excluded)
        form.Add("", new wxStaticText(&form, wxID_ANY,
            wxString::Format("%zu overlapping or incomplete entries excluded.", excluded)));
    form.Add("Entries to bill", list);
    form.Finish("Preview invoice");

    bool saved = false;
    while(!saved && form.ShowModal() == wxID_OK && CanEditTime())
    {
        std::vector<ReportEntry> entries;
        for(unsigned i = 0; i < list->GetCount(); ++i)
        {
            if(list->IsChecked(i))
                entries.push_back((*candidates)[i]);
        }
        const billing::InvoiceDetails details{Value(number), Value(invoice_date), Value(supply_date), Value(due_date)};
        const auto draft = billing::MakeInvoice(*company, *supplier, details, entries);
        if(!draft)
        {
            Error("Check the invoice number and dates, and select entries that total at least 0.01 hours per project.");
            continue;
        }
        Preview(m_reportPage, billing::RenderInvoice(*draft), [&]
        {
            if(!CanEditTime())
                return false;
            saved = m_storage.Issue(*draft);
            if(!saved)
                StorageError();
            return saved;
        });
        if(saved)
        {
            m_reloadTime();
            RefreshReport();
            m_book.SetSelection(m_book.FindPage(m_invoicePage));
            const auto match = std::ranges::find(m_invoices, details.number, &IssuedInvoice::number);
            if(match != m_invoices.end())
                Select(*m_invoiceList, match->id);
        }
    }
}

void TimeTrackerWorkspace::RefreshInvoices(int select_id)
{
    auto invoices = m_storage.Invoices();
    if(!invoices)
    {
        StorageError();
        return;
    }
    m_invoices = std::move(*invoices);
    m_invoiceList->Clear();
    for(const auto& invoice : m_invoices)
        AddItem(*m_invoiceList, Gui(invoice.number + "  |  " + invoice.company + "  |  " + invoice.invoice_date), invoice.id);
    Select(*m_invoiceList, select_id);
}

const TimeTrackerWorkspace::IssuedInvoice* TimeTrackerWorkspace::SelectedInvoice() const
{
    return ById(m_invoices, Selection(*m_invoiceList));
}

bool TimeTrackerWorkspace::CanEditTime() const
{
    if(!m_timerRunning())
        return true;
    Error("Stop the timer before changing time entries or issuing an invoice.");
    return false;
}

void TimeTrackerWorkspace::Error(const wxString& message) const
{
    wxMessageBox(message, "Timesheet", wxOK | wxICON_WARNING, &m_book);
}

void TimeTrackerWorkspace::StorageError() const { Error(Gui(m_storage.LastError())); }
