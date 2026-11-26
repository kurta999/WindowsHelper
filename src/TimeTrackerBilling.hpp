#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace time_tracker_billing
{
struct Company
{
    int id{};
    std::string name, address, email, vat_id;
    int rate_cents{};
    std::string currency{"EUR"};
    int payment_days{15};
    int vat_basis_points{};
    bool archived{};
    bool operator==(const Company&) const = default;
};

struct Project
{
    int id{}, company_id{};
    std::string name;
    std::optional<int> rate_cents;
    bool archived{};
};

struct Supplier
{
    std::string name, address, business_id, tax_id, vat_id, email, phone, bank, iban;
    bool operator==(const Supplier&) const = default;
};

struct ReportFilter
{
    std::int64_t from{}, through{}; // Inclusive bounds on the entry start.
    std::optional<int> company_id;  // Zero means unassigned.
    std::optional<int> project_id;
    bool uninvoiced_only{};
};

struct ReportEntry
{
    int id{}, company_id{}, project_id{};
    std::int64_t start{}, end{};
    std::string company, project, comment, invoice_number;
    int rate_cents{};
    bool overlap{};

    [[nodiscard]] std::int64_t BillableSeconds() const { return !overlap && end > start ? end - start : 0; }
    bool operator==(const ReportEntry&) const = default;
};

struct InvoiceDetails
{
    std::string number, invoice_date, supply_date, due_date;
};

struct InvoiceLine
{
    std::string project;
    std::int64_t hundredths_of_hour{}, subtotal_cents{}, vat_cents{};
    int rate_cents{};
};

struct Invoice
{
    Company company;
    Supplier supplier;
    InvoiceDetails details;
    std::vector<ReportEntry> entries;
    std::vector<InvoiceLine> lines;
    std::int64_t subtotal_cents{}, vat_cents{};
};

struct IssuedInvoice
{
    int id{}, company_id{};
    std::string number, company, invoice_date, supply_date, due_date, html;
};

[[nodiscard]] std::optional<int> ParseDecimal(const std::string& text);
[[nodiscard]] std::string FormatDecimal(std::int64_t hundredths, bool trim_zeros = false);
[[nodiscard]] std::optional<Invoice> MakeInvoice(const Company& company, const Supplier& supplier,
    const InvoiceDetails& details, const std::vector<ReportEntry>& entries);
[[nodiscard]] std::string RenderInvoice(const Invoice& invoice);
[[nodiscard]] std::string RenderIssuedInvoice(const std::string& snapshot);

class Storage
{
public:
    virtual ~Storage() = default;
    [[nodiscard]] virtual const std::string& LastError() const = 0;
    [[nodiscard]] virtual std::optional<std::vector<Company>> Companies() = 0;
    [[nodiscard]] virtual std::optional<std::vector<Project>> Projects() = 0;
    [[nodiscard]] virtual bool SaveCompany(const Company& company) = 0;
    [[nodiscard]] virtual bool SaveProject(const Project& project) = 0;
    [[nodiscard]] virtual std::optional<Supplier> BillingSupplier() = 0;
    [[nodiscard]] virtual bool SaveSupplier(const Supplier& supplier) = 0;
    [[nodiscard]] virtual std::optional<std::vector<ReportEntry>> Report(const ReportFilter& filter) = 0;
    [[nodiscard]] virtual bool Update(int id, std::int64_t start, std::int64_t end, const std::string& comment) = 0;
    [[nodiscard]] virtual bool Assign(const std::vector<int>& entry_ids, std::optional<int> project_id) = 0;
    [[nodiscard]] virtual bool Issue(const Invoice& invoice) = 0;
    [[nodiscard]] virtual std::optional<std::vector<IssuedInvoice>> Invoices() = 0;
};
}
