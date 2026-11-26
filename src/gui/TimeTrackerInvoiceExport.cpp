#include "pch.hpp"
#include "TimeTrackerInvoiceExport.hpp"

#include <wx/base64.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/filesys.h>
#include <wx/process.h>
#include <wx/progdlg.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>

namespace
{
namespace fs = std::filesystem;

fs::path NativePath(const wxString& path)
{
#ifdef __WXMSW__
    return fs::path(path.ToStdWstring());
#else
    return fs::path(path.utf8_string());
#endif
}

class ExportDirectory
{
public:
    ExportDirectory()
    {
        std::random_device entropy;
        for(int attempt = 0; attempt < 10; ++attempt)
        {
            const auto candidate = wxFileName(wxFileName::GetTempDir(),
                wxString::Format("WindowsHelper-invoice-%08x-%08x", entropy(), entropy())).GetFullPath();
            std::error_code error;
            if(fs::create_directory(NativePath(candidate), error))
            {
                path = candidate;
                break;
            }
        }
    }

    ~ExportDirectory()
    {
        if(!path.empty())
        {
            std::error_code error;
            fs::remove_all(NativePath(path), error);
        }
    }

    wxString File(const wxString& name) const { return wxFileName(path, name).GetFullPath(); }

    wxString path;
};

bool BeginsWith(const wxString& file, std::string_view signature)
{
    std::ifstream stream(NativePath(file), std::ios::binary);
    std::array<char, 8> bytes{};
    return stream.read(bytes.data(), signature.size()) &&
        std::string_view(bytes.data(), signature.size()) == signature;
}

bool IsDocumentPair(const ExportDirectory& dir)
{
    return BeginsWith(dir.File("invoice.doc"), "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1") &&
        BeginsWith(dir.File("invoice.pdf"), "%PDF-");
}

enum class Conversion { Finished, Failed, Cancelled };

class ConverterProcess : public wxProcess
{
public:
    explicit ConverterProcess(std::shared_ptr<std::optional<int>> exit_code) : m_exitCode(std::move(exit_code)) {}
    void OnTerminate(int, int status) override
    {
        *m_exitCode = status;
        delete this;
    }

private:
    std::shared_ptr<std::optional<int>> m_exitCode;
};

Conversion RunConverter(wxWindow* parent, std::initializer_list<wxString> command,
    const wxExecuteEnv* environment = nullptr)
{
    std::vector<std::wstring> args;
    args.reserve(command.size());
    for(const auto& arg : command)
        args.push_back(arg.ToStdWstring());
    std::vector<const wchar_t*> argv;
    for(const auto& arg : args)
        argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    const auto exit_code = std::make_shared<std::optional<int>>();
    auto* process = new ConverterProcess(exit_code);
    const auto pid = wxExecute(argv.data(), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_MAKE_GROUP_LEADER,
        process, environment);
    if(!pid)
    {
        delete process;
        return Conversion::Failed;
    }
    wxProgressDialog progress("Export invoice", "Converting the invoice...", 100, parent,
        wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_ELAPSED_TIME | wxPD_AUTO_HIDE);
    while(!*exit_code)
    {
        if(!progress.Pulse())
        {
            if(!*exit_code)
                wxProcess::Kill(pid, wxSIGKILL, wxKILL_CHILDREN);
            return Conversion::Cancelled;
        }
        wxYieldIfNeeded();
        wxMilliSleep(40);
    }
    return **exit_code == 0 ? Conversion::Finished : Conversion::Failed;
}

#ifdef __WXMSW__
Conversion ConvertWithWord(wxWindow* parent, const ExportDirectory& dir)
{
    wxString windows;
    if(!wxGetEnv("SystemRoot", &windows))
        return Conversion::Failed;
    const wxString powershell = windows + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    if(!wxFileExists(powershell))
        return Conversion::Failed;

    // The script only sees fixed filenames in its working directory. Invoice values stay in escaped HTML.
    const wxString script = R"PS(
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$word = $null
$doc = $null
try {
    $word = New-Object -ComObject Word.Application
    $word.Visible = $false
    $word.DisplayAlerts = 0
    $word.AutomationSecurity = 3
    $doc = $word.Documents.Open((Join-Path $root 'invoice.html'), $false, $true, $false)
    $doc.PageSetup.PaperSize = 7
    $doc.PageSetup.TopMargin = 42
    $doc.PageSetup.BottomMargin = 43
    $doc.PageSetup.LeftMargin = 25
    $doc.PageSetup.RightMargin = 28
    $doc.Tables.Item(2).Rows.Item(1).HeadingFormat = -1
    $doc.Tables.Item(2).Rows.AllowBreakAcrossPages = 0
    $doc.SaveAs2((Join-Path $root 'invoice.doc'), 0, $false, '', $false)
    $doc.ExportAsFixedFormat((Join-Path $root 'invoice.pdf'), 17)
} finally {
    if ($doc) { $doc.Close(0) }
    if ($word) { $word.Quit(0) }
}
)PS";
    wxExecuteEnv environment;
    environment.cwd = dir.path;
    const auto wide_script = script.ToStdWstring();
    const auto encoded = wxBase64Encode(wide_script.data(), wide_script.size() * sizeof(wchar_t));
    return RunConverter(parent, {powershell, "-NoLogo", "-NoProfile", "-NonInteractive", "-STA",
        "-EncodedCommand", encoded}, &environment);
}
#endif

wxString FindLibreOffice()
{
#ifdef __WXMSW__
    const wxString name = "soffice.exe";
    for(const auto* variable : {"ProgramFiles", "ProgramFiles(x86)"})
    {
        wxString root;
        if(wxGetEnv(variable, &root))
        {
            const auto file = wxFileName(root + "\\LibreOffice\\program", name).GetFullPath();
            if(wxFileExists(file))
                return file;
        }
    }
#else
    const wxString name = "soffice";
#endif
    wxPathList path;
    path.AddEnvList("PATH");
    return path.FindAbsoluteValidPath(name);
}

Conversion ConvertWithLibreOffice(wxWindow* parent, const ExportDirectory& dir)
{
    const auto office = FindLibreOffice();
    if(office.empty())
        return Conversion::Failed;

    // PDF is generated from the saved DOC so both files use the same page layout.
    const wxString user_profile = "-env:UserInstallation=" + wxFileSystem::FileNameToURL(wxFileName(dir.path, "profile"));
    const auto doc = RunConverter(parent, {office, user_profile, "--headless", "--convert-to", "doc:MS Word 97",
        "--outdir", dir.path, dir.File("invoice.html")});
    if(doc != Conversion::Finished)
        return doc;
    return RunConverter(parent, {office, user_profile, "--headless", "--convert-to", "pdf:writer_pdf_Export",
        "--outdir", dir.path, dir.File("invoice.doc")});
}

Conversion Convert(wxWindow* parent, const ExportDirectory& dir)
{
#ifdef __WXMSW__
    const auto word = ConvertWithWord(parent, dir);
    if(word == Conversion::Cancelled || (word == Conversion::Finished && IsDocumentPair(dir)))
        return word;
    // A failed Word conversion may have produced only one of the two files.
    std::error_code error;
    fs::remove(NativePath(dir.File("invoice.doc")), error);
    fs::remove(NativePath(dir.File("invoice.pdf")), error);
#endif
    const auto office = ConvertWithLibreOffice(parent, dir);
    return office == Conversion::Finished && !IsDocumentPair(dir) ? Conversion::Failed : office;
}
}

void ExportTimeTrackerInvoice(wxWindow* parent, const time_tracker_billing::IssuedInvoice& invoice)
{
    wxDirDialog dialog(parent, "Choose where to save the DOC and PDF invoices");
    if(dialog.ShowModal() != wxID_OK)
        return;

    const auto error = [parent](const wxString& message)
    {
        wxMessageBox(message, "Export invoice", wxOK | wxICON_ERROR, parent);
    };
    ExportDirectory scratch;
    if(scratch.path.empty())
    {
        error("A temporary folder could not be created for export.");
        return;
    }
    {
        std::ofstream input(NativePath(scratch.File("invoice.html")), std::ios::binary);
        input << "\xef\xbb\xbf" << invoice.html;
        input.close();
        if(!input)
        {
            error("The invoice could not be prepared for export.");
            return;
        }
    }

    Conversion converted;
    {
        const wxBusyCursor busy;
        const wxLogNull quiet;
        converted = Convert(parent, scratch);
    }
    if(converted == Conversion::Cancelled)
        return;
    if(converted == Conversion::Failed)
    {
#ifdef __WXMSW__
        error("Invoice conversion failed. Export requires a working Microsoft Word or LibreOffice installation. The invoice is still available in Invoices.");
#else
        error("Invoice conversion failed. Export requires LibreOffice (soffice on PATH). The invoice is still available in Invoices.");
#endif
        return;
    }

    wxString base = "Invoice-";
    for(char c : invoice.number)
        base += (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-'
            ? c : '_';
    const auto folder = dialog.GetPath();
    wxString stem = base;
    wxString doc;
    wxString pdf;
    for(unsigned copy = 2; ; ++copy)
    {
        doc = wxFileName(folder, stem + ".doc").GetFullPath();
        pdf = wxFileName(folder, stem + ".pdf").GetFullPath();
        if(!wxFileName::Exists(doc) && !wxFileName::Exists(pdf))
            break;
        stem = base + wxString::Format("-%u", copy);
    }

    std::error_code file_error;
    if(!fs::copy_file(NativePath(scratch.File("invoice.doc")), NativePath(doc), file_error))
    {
        error("Could not save the DOC file. Check the destination folder and try again.");
        return;
    }
    if(!fs::copy_file(NativePath(scratch.File("invoice.pdf")), NativePath(pdf), file_error))
    {
        std::error_code cleanup_error;
        fs::remove(NativePath(doc), cleanup_error);
        error(cleanup_error ? "The PDF could not be saved. The DOC remains at:\n" + doc :
            wxString("Could not save the PDF file. Check the destination folder and try again."));
        return;
    }
    wxMessageBox("Saved " + stem + ".doc and " + stem + ".pdf to:\n" + folder,
        "Export invoice", wxOK | wxICON_INFORMATION, parent);
}
