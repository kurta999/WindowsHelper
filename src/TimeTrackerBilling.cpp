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

constexpr std::string_view kInvoiceStyles = R"(
@page { size: A4; margin: 13mm 8mm 15mm 7mm; }
body { margin: 0; font: 11pt 'Times New Roman', serif; color: #111111; }
table { border-collapse: collapse; width: 100%; }
td { vertical-align: top; }
.identity td { padding: 0 6px; line-height: 15pt; }
.number { font-size: 16pt; color: #243d39; }
.name { color: #243d39; }
.lines td { border: 1px solid #bdb38b; padding: 5px 6px; }
.lines tr { page-break-inside: avoid; }
.lines thead { display: table-header-group; }
.bank { margin-left: 6px; }
)";

// Writer's HTML importer adds its own cell spacing to the height hints.
// Explicit paragraph margins prevent the default spacing after each line.
constexpr std::string_view kInvoiceItemsHeader = R"(<table class="lines" width="100%" border="1" bordercolor="#bdb38b" cellspacing="0" cellpadding="4"><thead><tr>
<td width="38%" height="12" align="center" valign="middle" bgcolor="#e0e0e0"><p style="margin-top:0.01mm;margin-bottom:0.01mm">DESCRIPTION</p></td>
<td width="14%" align="center" valign="middle" bgcolor="#e0e0e0"><p style="margin-top:0.01mm;margin-bottom:0.01mm">QUANTITY</p></td>
<td width="13%" align="center" valign="middle" bgcolor="#e0e0e0"><p style="margin-top:0.01mm;margin-bottom:0.01mm">UNIT&nbsp;PRICE</p></td>
<td width="14%" align="center" valign="middle" bgcolor="#e0e0e0"><p style="margin-top:0.01mm;margin-bottom:0.01mm">SUBTOTAL</p></td>
<td width="21%" align="center" valign="middle" bgcolor="#e0e0e0"><p style="margin-top:0.01mm;margin-bottom:0.01mm">VAT</p></td>
</tr></thead><tbody>)";

constexpr std::string_view kItemStart = R"(<tr><td height="22" valign="middle"><p style="margin-top:0.01mm;margin-bottom:0.01mm">Project: )";
constexpr std::string_view kItemNextCell = R"(</p></td><td align="center" valign="middle"><p style="margin-top:0.01mm;margin-bottom:0.01mm">)";
constexpr std::string_view kItemEnd = "</p></td></tr>";
constexpr std::string_view kTotalsStart = R"(<br>
<table class="totals" width="100%" cellspacing="0" cellpadding="4"><tr>
<td width="70%" align="right"><p style="margin-top:0.01mm;margin-bottom:0.01mm;line-height:18pt">Total Price<br>VAT<br><strong>Total amount to pay</strong></p></td>
<td width="30%" align="right"><p style="margin-top:0.01mm;margin-bottom:0.01mm;line-height:18pt">)";
constexpr std::string_view kBankStart = R"(</p></td></tr></table><br>
<hr size="1" color="#bdb38b"><div class="bank">Delivery: bank payment<br>)";

void ReplaceMarkup(std::string& text, std::string_view before, std::string_view after)
{
    std::size_t pos = 0;
    while((pos = text.find(before, pos)) != std::string::npos)
    {
        text.replace(pos, before.size(), after);
        pos += after.size();
    }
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
    out << "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><style>" << kInvoiceStyles
        << R"(</style></head><body>
<table class="identity" width="100%" cellpadding="6"><tr><td width="57%"></td><td width="43%">
&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;<span class="number" style="font-size:16pt;color:#243d39">)"
        << Escape(number) << "</span><br><br><br>Invoice date: " << DisplayDate(issued)
        << "<br><strong>Payment due date: " << DisplayDate(due) << "</strong>"
        << "<br>The date of supply: " << DisplayDate(supply)
        << "</td></tr><tr><td valign=\"top\"><strong class=\"name\">" << Escape(supplier.name) << "</strong><br><br>";
    Field(out, "", supplier.address);
    Field(out, "Business ID: ", supplier.business_id);
    Field(out, "Tax ID: ", supplier.tax_id);
    Field(out, "VAT: ", supplier.vat_id);
    Field(out, "", supplier.email);
    Field(out, "", supplier.phone);
    out << "</td><td valign=\"top\"><strong class=\"name\">" << Escape(customer.name) << "</strong><br>";
    Field(out, "", customer.address);
    Field(out, "VAT ID: ", customer.vat_id);
    Field(out, "", customer.email);
    out << "</td></tr></table><br><br>\n" << kInvoiceItemsHeader;
    for(const auto& line : invoice.lines)
    {
        out << kItemStart << Escape(line.project)
            << kItemNextCell << FormatDecimal(line.hundredths_of_hour)
            << kItemNextCell << FormatDecimal(line.rate_cents, true)
            << kItemNextCell << FormatDecimal(line.subtotal_cents)
            << kItemNextCell << FormatDecimal(customer.vat_basis_points, true) << "%" << kItemEnd;
    }
    out << "</tbody></table>" << kTotalsStart << FormatDecimal(invoice.subtotal_cents) << currency << "<br>"
        << FormatDecimal(invoice.vat_cents, true) << (customer.currency == "EUR" && invoice.vat_cents == 0 ? " " : "") << currency
        << "<br>" << FormatDecimal(invoice.subtotal_cents + invoice.vat_cents) << currency << kBankStart;
    Field(out, "", supplier.bank);
    Field(out, "IBAN: ", supplier.iban);
    out << "</div></body></html>";
    return out.str();
}

std::string RenderIssuedInvoice(const std::string& snapshot)
{
    // The first release stored the complete HTML. Apply the current layout to
    // those snapshots while using the original, escaped billing values.
    if(!snapshot.contains(".lines td, .lines th { border: 1px solid #bdb38b;"))
        return snapshot;

    constexpr std::string_view items_body = "</thead><tbody>";
    constexpr std::string_view totals_body = R"(<td width="30%" align="right">)";
    const auto styles = snapshot.find("<style>");
    const auto styles_end = snapshot.find("</style>", styles);
    const auto items = snapshot.find(R"(<table class="lines")", styles_end);
    const auto items_header_end = snapshot.find(items_body, items);
    const auto items_end = snapshot.find("</tbody></table>", items_header_end);
    const auto totals = snapshot.find(R"(<table class="totals")", items_end);
    const auto totals_header_end = snapshot.find(totals_body, totals);
    const auto bank = snapshot.find(R"(<div class="bank">Delivery: bank payment<br>)", totals_header_end);
    if(bank == std::string::npos)
        return snapshot;

    const auto style_content = styles + std::string_view("<style>").size();
    auto identity = snapshot.substr(styles_end, items - styles_end);
    ReplaceMarkup(identity, R"(<td valign="top"><br><strong class="name">)",
        R"(<td valign="top"><strong class="name">)");
    ReplaceMarkup(identity, "</td></tr></table><br><br><br>", "</td></tr></table><br><br>");
    const auto line_start = items_header_end + items_body.size();
    auto lines = snapshot.substr(line_start, items_end - line_start);
    ReplaceMarkup(lines, "<tr><td>Project: ", kItemStart);
    ReplaceMarkup(lines, R"(</td><td align="center">)", kItemNextCell);
    ReplaceMarkup(lines, "</td></tr>", kItemEnd);

    const auto amount_start = totals_header_end + totals_body.size();
    auto amounts = snapshot.substr(amount_start, bank - amount_start);
    ReplaceMarkup(amounts, R"(</td></tr><tr><td align="right">VAT</td><td align="right">)", "<br>");
    ReplaceMarkup(amounts,
        R"(</td></tr><tr><td align="right"><strong>Total amount to pay</strong></td><td align="right">)", "<br>");
    ReplaceMarkup(amounts, "</td></tr></table><br><br>", kBankStart);
    const auto bank_content = bank + std::string_view(R"(<div class="bank">Delivery: bank payment<br>)").size();

    std::ostringstream out;
    out << std::string_view(snapshot).substr(0, style_content) << kInvoiceStyles << identity << kInvoiceItemsHeader
        << lines << "</tbody></table>" << kTotalsStart << amounts << std::string_view(snapshot).substr(bank_content);
    return out.str();
}
}
