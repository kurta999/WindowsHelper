#include "pch.hpp"
#include "TimeTrackerInvoiceExport.hpp"

#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/process.h>
#include <wx/progdlg.h>

#include <array>
#include <chrono>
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

enum class Conversion { Finished, Failed, Cancelled, TimedOut };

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

Conversion RunConverter(wxWindow* parent, const wxString& message, std::initializer_list<wxString> command)
{
    std::vector<std::wstring> args;
    args.reserve(command.size());
    for(const auto& arg : command)
        args.push_back(arg.ToStdWstring());
    std::vector<const wchar_t*> argv;
    for(const auto& arg : args)
        argv.push_back(arg.c_str());
    argv.push_back(nullptr);

    // Invoice conversion doesn't require OpenCL or GPU rendering. Avoid probing
    // graphics drivers when LibreOffice initializes the temporary profile.
    wxExecuteEnv environment;
    if(!wxGetEnvMap(&environment.env))
        return Conversion::Failed;
    environment.env["SAL_DISABLE_OPENCL"] = "1";
    environment.env["SAL_SKIA"] = "raster";

    const auto exit_code = std::make_shared<std::optional<int>>();
    auto* process = new ConverterProcess(exit_code);
    const auto pid = wxExecute(argv.data(), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_MAKE_GROUP_LEADER,
        process, &environment);
    if(!pid)
    {
        delete process;
        return Conversion::Failed;
    }
    wxProgressDialog progress("Export invoice", message, 100, parent,
        wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_ELAPSED_TIME | wxPD_AUTO_HIDE);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while(!*exit_code)
    {
        if(!progress.Pulse())
        {
            if(!*exit_code)
                wxProcess::Kill(pid, wxSIGKILL, wxKILL_CHILDREN);
            return Conversion::Cancelled;
        }
        wxYieldIfNeeded();
        if(!*exit_code && std::chrono::steady_clock::now() >= deadline)
        {
            wxProcess::Kill(pid, wxSIGKILL, wxKILL_CHILDREN);
            return Conversion::TimedOut;
        }
        wxMilliSleep(40);
    }
    return **exit_code == 0 ? Conversion::Finished : Conversion::Failed;
}

wxString FindLibreOffice([[maybe_unused]] const wxString& executable_path)
{
#ifdef __WXMSW__
    // The console launcher waits for the headless conversion and returns its exit code.
    const wxString name = "soffice.com";
    const wxFileName executable(executable_path);
    const auto bundled = wxFileName(executable.GetPathWithSep() + "LibreOffice\\program", name).GetFullPath();
    if(wxFileExists(bundled))
        return bundled;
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

Conversion ConvertWithLibreOffice(wxWindow* parent, const wxString& office, const ExportDirectory& dir)
{
    // PDF is generated from the saved DOC so both files use the same page layout.
    const wxString user_profile = "-env:UserInstallation=" + wxFileName::FileNameToURL(wxFileName(dir.path, "profile"));
    const auto doc = RunConverter(parent, "Creating the editable DOC with LibreOffice...",
        {office, user_profile, "--headless", "--norestore", "--convert-to", "doc:MS Word 97",
         "--outdir", dir.path, dir.File("invoice.html")});
    if(doc != Conversion::Finished)
        return doc;
    if(!BeginsWith(dir.File("invoice.doc"), "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1"))
        return Conversion::Failed;
    const auto pdf = RunConverter(parent, "Creating the PDF with LibreOffice...",
        {office, user_profile, "--headless", "--norestore", "--convert-to", "pdf:writer_pdf_Export",
         "--outdir", dir.path, dir.File("invoice.doc")});
    return pdf == Conversion::Finished && !BeginsWith(dir.File("invoice.pdf"), "%PDF-") ? Conversion::Failed : pdf;
}
}

void ExportTimeTrackerInvoice(wxWindow* parent, const time_tracker_billing::IssuedInvoice& invoice,
    const wxString& executable_path)
{
    const auto error = [parent](const wxString& message)
    {
        wxMessageBox(message, "Export invoice", wxOK | wxICON_ERROR, parent);
    };
    const auto office = FindLibreOffice(executable_path);
    if(office.empty())
    {
        error("LibreOffice Writer is required to create the DOC and PDF files.");
        return;
    }

    wxDirDialog dialog(parent, "Choose where to save the DOC and PDF invoices");
    if(dialog.ShowModal() != wxID_OK)
        return;

    ExportDirectory scratch;
    if(scratch.path.empty())
    {
        error("A temporary folder could not be created for export.");
        return;
    }
    {
        std::ofstream input(NativePath(scratch.File("invoice.html")), std::ios::binary);
        input << "\xef\xbb\xbf" << time_tracker_billing::RenderIssuedInvoice(invoice.html);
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
        converted = ConvertWithLibreOffice(parent, office, scratch);
    }
    if(converted == Conversion::Cancelled)
        return;
    if(converted == Conversion::TimedOut)
    {
        error("LibreOffice took too long to convert the invoice. You can retry from Invoices.");
        return;
    }
    if(converted == Conversion::Failed)
    {
        error("LibreOffice could not create the DOC and PDF files. You can retry from Invoices.");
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
