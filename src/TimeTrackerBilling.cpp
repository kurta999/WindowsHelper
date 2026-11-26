#include "TimeTrackerBilling.hpp"

#include <charconv>
#include <chrono>
#include <map>
#include <sstream>
#include <string_view>

namespace time_tracker_billing
{
namespace
{
std::optional<int> ParseDigits(std::string_view text)
{
    int value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if(error != std::errc() || end != text.data() + text.size() || value < 0 || text.front() == '-')
        return {};
    return value;
}

bool IsDate(const std::string& date)
{
    if(date.size() != 10 || date[4] != '-' || date[7] != '-')
        return false;
    const std::string_view value(date);
    const auto year = ParseDigits(value.substr(0, 4));
    const auto month = ParseDigits(value.substr(5, 2));
    const auto day = ParseDigits(value.substr(8, 2));
    return year && *year >= 1400 && month && day &&
        (std::chrono::year(*year) / std::chrono::month(*month) / std::chrono::day(*day)).ok();
}

std::string DisplayDate(const std::string& date)
{
    return date.substr(8, 2) + "." + date.substr(5, 2) + "." + date.substr(0, 4);
}

std::string Escape(std::string_view text)
{
    std::string result;
    for(char c : text)
    {
        switch(c)
        {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        case '\n': result += "<br>"; break;
        case '\r': break;
        default: result += c; break;
        }
    }
    return result;
}

void Field(std::ostream& out, const char* label, const std::string& value)
{
    if(!value.empty())
        out << label << Escape(value) << "<br>";
}
}

std::optional<int> ParseDecimal(const std::string& text)
{
    const std::string_view value(text);
    const auto separator = value.find_first_of(".,");
    const auto whole = ParseDigits(value.substr(0, separator));
    if(!whole || *whole > 999999)
        return {};
    if(separator == std::string_view::npos)
        return *whole * 100;
    const auto fraction = value.substr(separator + 1);
    const auto cents = ParseDigits(fraction);
    if(!cents || fraction.size() > 2)
        return {};
    return *whole * 100 + (fraction.size() == 1 ? *cents * 10 : *cents);
}

std::string FormatDecimal(std::int64_t hundredths, bool trim_zeros)
{
    auto result = std::to_string(hundredths / 100);
    const auto fraction = hundredths % 100;
    if(!trim_zeros || fraction)
    {
        result += fraction < 10 ? ",0" : ",";
        result += std::to_string(fraction);
    }
    return result;
}

std::optional<Invoice> MakeInvoice(const Company& company, const Supplier& supplier,
    const InvoiceDetails& details, const std::vector<ReportEntry>& entries)
{
    if(!company.id || company.name.empty() || supplier.name.empty() || details.number.empty() ||
       details.number.size() > 64 || !IsDate(details.invoice_date) || !IsDate(details.supply_date) ||
       !IsDate(details.due_date) || details.due_date < details.invoice_date ||
       company.vat_basis_points < 0 || company.vat_basis_points > 10000 || entries.empty())
        return {};

    Invoice invoice{.company = company, .supplier = supplier, .details = details, .entries = entries, .lines = {}};
    std::map<int, std::int64_t> project_seconds;
    std::map<int, InvoiceLine> project_lines;
    for(const auto& entry : entries)
    {
        if(entry.company_id != company.id || !entry.project_id || !entry.invoice_number.empty() ||
           entry.BillableSeconds() == 0 || entry.rate_cents < 0 || entry.rate_cents > 99999999)
            return {};
        auto& seconds = project_seconds[entry.project_id];
        seconds += entry.BillableSeconds();
        // Bound a single line to a century of continuous time to keep cent arithmetic in range.
        if(seconds > 3155760000LL)
            return {};
        auto& line = project_lines[entry.project_id];
        line.project = entry.project;
        line.rate_cents = entry.rate_cents;
    }
    for(auto& [project_id, line] : project_lines)
    {
        line.hundredths_of_hour = (project_seconds.at(project_id) + 18) / 36;
        if(line.hundredths_of_hour == 0)
            return {};
        line.subtotal_cents = (line.hundredths_of_hour * line.rate_cents + 50) / 100;
        line.vat_cents = (line.subtotal_cents * company.vat_basis_points + 5000) / 10000;
        invoice.subtotal_cents += line.subtotal_cents;
        invoice.vat_cents += line.vat_cents;
        invoice.lines.push_back(std::move(line));
    }
    return invoice;
}

std::string RenderInvoice(const Invoice& invoice)
{
    const auto& [number, issued, supply, due] = invoice.details;
    const auto& customer = invoice.company;
    const auto& supplier = invoice.supplier;
    const auto currency = customer.currency == "EUR" ? "&#8364;" : " " + Escape(customer.currency);
    std::ostringstream out;
    out << R"(<!DOCTYPE html>
<html><head><meta charset="utf-8"><style>
@page { size: A4; margin: 15mm 10mm 15mm 9mm; }
body { margin: 0; font: 11pt 'Times New Roman', serif; color: #111111; }
table { border-collapse: collapse; width: 100%; }
td, th { vertical-align: top; }
.identity td { padding: 0 6px; line-height: 15pt; }
.number { font-size: 16pt; color: #243d39; }
.name { color: #243d39; }
.lines td, .lines th { border: 1px solid #bdb38b; padding: 11px 6px; }
.lines th { background: #e0e0e0; font-weight: normal; padding: 5px 6px; }
.lines tr { page-break-inside: avoid; }
.lines thead { display: table-header-group; }
.totals td { padding: 3px 6px; }
.bank { border-top: 1px solid #bdb38b; padding: 4px 6px; line-height: 15pt; }
</style></head><body>
<table class="identity" width="100%" cellpadding="6"><tr><td width="57%"></td><td width="43%">
&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;<span class="number" style="font-size:16pt;color:#243d39">)"
        << Escape(number) << "</span><br><br><br>Invoice date: " << DisplayDate(issued)
        << "<br><strong>Payment due date: " << DisplayDate(due) << "</strong>"
        << "<br>The date of supply: " << DisplayDate(supply)
        << "</td></tr><tr><td valign=\"top\"><br><strong class=\"name\">" << Escape(supplier.name) << "</strong><br><br>";
    Field(out, "", supplier.address);
    Field(out, "Business ID: ", supplier.business_id);
    Field(out, "Tax ID: ", supplier.tax_id);
    Field(out, "VAT: ", supplier.vat_id);
    Field(out, "", supplier.email);
    Field(out, "", supplier.phone);
    out << "</td><td valign=\"top\"><br><strong class=\"name\">" << Escape(customer.name) << "</strong><br>";
    Field(out, "", customer.address);
    Field(out, "VAT ID: ", customer.vat_id);
    Field(out, "", customer.email);
    out << R"(</td></tr></table><br><br><br>
<table class="lines" width="100%" border="1" cellspacing="0" cellpadding="6"><thead><tr>
<th width="38%" bgcolor="#e0e0e0">DESCRIPTION</th><th width="14%" bgcolor="#e0e0e0">QUANTITY</th>
<th width="13%" bgcolor="#e0e0e0">UNIT PRICE</th><th width="14%" bgcolor="#e0e0e0">SUBTOTAL</th>
<th width="21%" bgcolor="#e0e0e0">VAT</th>
</tr></thead><tbody>)";
    for(const auto& line : invoice.lines)
    {
        out << "<tr><td>Project: " << Escape(line.project)
            << "</td><td align=\"center\">" << FormatDecimal(line.hundredths_of_hour)
            << "</td><td align=\"center\">" << FormatDecimal(line.rate_cents, true)
            << "</td><td align=\"center\">" << FormatDecimal(line.subtotal_cents)
            << "</td><td align=\"center\">" << FormatDecimal(customer.vat_basis_points, true) << "%</td></tr>";
    }
    out << R"(</tbody></table><br><br>
<table class="totals" width="100%" cellpadding="2"><tr><td width="70%" align="right">Total Price</td>
<td width="30%" align="right">)" << FormatDecimal(invoice.subtotal_cents) << currency
        << "</td></tr><tr><td align=\"right\">VAT</td><td align=\"right\">"
        << FormatDecimal(invoice.vat_cents, true) << (customer.currency == "EUR" && invoice.vat_cents == 0 ? " " : "") << currency
        << "</td></tr><tr><td align=\"right\"><strong>Total amount to pay</strong></td><td align=\"right\">"
        << FormatDecimal(invoice.subtotal_cents + invoice.vat_cents) << currency << "</td></tr></table><br><br>"
        << "<div class=\"bank\">Delivery: bank payment<br>";
    Field(out, "", supplier.bank);
    Field(out, "IBAN: ", supplier.iban);
    out << "</div></body></html>";
    return out.str();
}
}
