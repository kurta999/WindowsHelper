#include "pch.hpp"
#include "DirectoryUsage.hpp"

#include <condition_variable>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

wxBEGIN_EVENT_TABLE(FilePanel, wxPanel)
EVT_SIZE(FilePanel::OnSize)
EVT_TREELIST_ITEM_ACTIVATED(ID_DirList, FilePanel::OnItemActivated)
wxEND_EVENT_TABLE()

namespace
{
namespace fs = std::filesystem;

wxString DisplayPath(const fs::path& path)
{
#ifdef _WIN32
    return wxString(path.native());
#else
    return wxString::FromUTF8(path.native());
#endif
}

struct TreePath final : wxClientData
{
    explicit TreePath(fs::path value) : path(std::move(value)) {}
    fs::path path;
};
}

struct FilePanel::Scan
{
    struct Entry
    {
        fs::path path;
        std::optional<std::uintmax_t> bytes;
    };

    struct Batch
    {
        std::vector<Entry> entries;
        std::vector<std::pair<fs::path, std::uintmax_t>> totals;
        std::size_t directories = 0;
        std::size_t files = 0;
        std::uintmax_t bytes = 0;
        bool done = false;
        std::string error;
    };

    explicit Scan(fs::path path) : path(std::move(path)) {}

    void Cancel() { cancellation.request_stop(); }

    std::optional<Batch> Take()
    {
        std::scoped_lock lock(mutex);
        auto batch = std::exchange(pending, std::nullopt);
        ready.notify_one();
        return batch;
    }

    void Run()
    {
        const auto stop = cancellation.get_token();
        if(stop.stop_requested())
            return;
        constexpr std::size_t batch_size = 256;
        Batch batch;
        try
        {
            const auto root = DirectoryUsage::NormalizePath(fs::canonical(path));
            DirectoryUsage usage(root);
            batch.entries.push_back({ root, std::nullopt });

            const auto publish = [&]
            {
                batch.bytes = usage.TotalBytes();
                batch.files = usage.FileCount();
                const auto directories = batch.directories;
                Publish(std::move(batch), stop);
                batch = {};
                batch.directories = directories;
            };

            for(auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied);
                it != fs::recursive_directory_iterator() && !stop.stop_requested(); ++it)
            {
                std::error_code error;
                const auto entry_path = DirectoryUsage::NormalizePath(it->path());
                if(it->is_regular_file(error))
                {
                    const auto size = it->file_size(error);
                    if(error)
                        continue;
                    usage.AddFile(entry_path.parent_path(), size);
                    batch.entries.push_back({ entry_path, size });
                }
                else if(!error && it->is_directory(error))
                {
                    ++batch.directories;
                    batch.entries.push_back({ entry_path, std::nullopt });
                }
                if(batch.entries.size() == batch_size)
                    publish();
            }
            if(stop.stop_requested())
                return;

            for(const auto& [directory, total] : usage.All())
            {
                if(stop.stop_requested())
                    return;
                if(total.bytes != 0)
                    batch.totals.emplace_back(directory, total.bytes);
                if(batch.totals.size() == batch_size)
                    publish();
            }
            batch.bytes = usage.TotalBytes();
            batch.files = usage.FileCount();
        }
        catch(const std::exception& error)
        {
            batch.error = error.what();
        }
        batch.done = true;
        Publish(std::move(batch), stop);
    }

private:
    void Publish(Batch batch, std::stop_token stop)
    {
        std::unique_lock lock(mutex);
        if(ready.wait(lock, stop, [this] { return !pending; }) && !stop.stop_requested())
            pending = std::move(batch);
    }

    fs::path path;
    std::stop_source cancellation;
    std::mutex mutex;
    std::condition_variable_any ready;
    std::optional<Batch> pending;
};

struct FilePanel::Scanner
{
    Scanner() : worker([this](std::stop_token stop)
    {
        while(!stop.stop_requested())
        {
            std::shared_ptr<Scan> scan;
            {
                std::unique_lock lock(mutex);
                if(!ready.wait(lock, stop, [this] { return queued != nullptr; }))
                    return;
                scan = std::exchange(queued, nullptr);
            }
            scan->Run();
        }
    }) {}

    std::shared_ptr<Scan> Submit(fs::path path)
    {
        auto scan = std::make_shared<Scan>(std::move(path));
        {
            std::scoped_lock lock(mutex);
            queued = scan;
        }
        ready.notify_one();
        return scan;
    }

private:
    std::mutex mutex;
    std::condition_variable_any ready;
    std::shared_ptr<Scan> queued;
    // Join the worker before releasing the state it accesses.
    std::jthread worker;
};

int MyComparator::Compare(wxTreeListCtrl* treelist, unsigned column, wxTreeListItem item1, wxTreeListItem item2)
{
	wxString text1 = treelist->GetItemText(item1, column), text2 = treelist->GetItemText(item2, column);
	switch(column)
	{
		case 0:
			return text1.CmpNoCase(text2);

		case 1:
		{
			int64_t result = GetSizeFromText(text1) - GetSizeFromText(text2);
			if(result > 0)
				result = 1;
			else if(result < 0)
				result = -1;
			return result;
		}
	}
	return 0;
}

int64_t MyComparator::GetSizeFromText(const wxString& text) const
{
	wxString size;
	int64_t factor = 1;
	if(text.EndsWith(" GB", &size))
		factor = (int64_t)((int64_t)8 * (int64_t)1024 * (int64_t)1024 * (int64_t)1024);
	else if(text.EndsWith(" MB", &size))
		factor = (int64_t)((int64_t)8 * (int64_t)1024 * (int64_t)1024);
	else if(!text.EndsWith(" kB", &size))
		factor = (int64_t)((int64_t)8 * (int64_t)1024);
	else if(!text.EndsWith(" B", &size))
		factor = 8;
	unsigned long long n = 0;
	size.ToULongLong(&n);
	return n * factor;
}

void FilePanel::OnSize(wxSizeEvent& evt)
{
	evt.Skip();
}

void FilePanel::OnItemActivated(wxTreeListEvent& evt)
{
#ifdef _WIN32
    if(const auto* data = static_cast<const TreePath*>(tree->GetItemData(evt.GetItem())))
    {
        const std::wstring command = L"/select,\"" + data->path.native() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", command.c_str(), nullptr, SW_NORMAL);
    }
#else
    evt.Skip();
#endif
}

FilePanel::FilePanel(wxFrame* parent)
	: wxPanel(parent, wxID_ANY), m_scanTimer(this)
{
	wxBoxSizer* bSizer1 = new wxBoxSizer(wxVERTICAL);

	m_DirText = new wxTextCtrl(this, wxID_ANY, "C:\\", wxDefaultPosition, wxSize(200, 20));
	bSizer1->Add(m_DirText);
	m_ProcessInfo = new wxStaticText(this, wxID_ANY, "No info available", wxDefaultPosition, wxSize(400, 20));
	bSizer1->Add(m_ProcessInfo);

	wxBoxSizer* bSizer2 = new wxBoxSizer(wxHORIZONTAL);
	m_Generate = new wxButton(this, wxID_ANY, "Generate", wxDefaultPosition, wxDefaultSize);
	m_Generate->SetToolTip("Read dirs and get it's size");
	bSizer2->Add(m_Generate, 0, wxALL, 5);
	m_Generate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
		{
			GenerateTree();
		});
	m_Clear = new wxButton(this, wxID_ANY, "Clear", wxDefaultPosition, wxDefaultSize);
	m_Clear->SetToolTip("Clear generated tree to free up memory");
	bSizer2->Add(m_Clear, 0, wxALL, 5);
	m_Clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
		{
			ClearTree();
		});

	bSizer1->Add(bSizer2);

	tree = new wxTreeListCtrl(this, ID_DirList, wxDefaultPosition, wxSize(400, 400), wxTL_SINGLE);
	tree->AppendColumn("Directory entry", tree->WidthFor("Very long text for filenames AAAAAAAAAAA"), wxALIGN_RIGHT, wxCOL_RESIZABLE | wxCOL_SORTABLE);
	tree->AppendColumn("Size", tree->WidthFor("Key bindingsKey bindings"), wxALIGN_RIGHT, wxCOL_RESIZABLE | wxCOL_SORTABLE);
	tree->SetItemComparator(&m_comparator);

	bSizer1->Add(tree, wxSizerFlags(1).Left().Expand().Border(wxRIGHT, 30));
	SetSizerAndFit(bSizer1);
	Bind(wxEVT_TIMER, &FilePanel::ApplyScanBatch, this, m_scanTimer.GetId());
}

void FilePanel::GenerateTree()
{
    ClearTree();
    const auto text = m_DirText->GetValue();
#ifdef _WIN32
    fs::path path(text.ToStdWstring());
#else
    fs::path path(text.utf8_string());
#endif
    if(path.empty())
    {
        m_ProcessInfo->SetLabelText("Enter a directory to scan");
        return;
    }
    if(!m_scanner)
        m_scanner = std::make_unique<Scanner>();
    m_scan = m_scanner->Submit(std::move(path));
    m_ProcessInfo->SetLabelText("Scanning directory...");
    m_scanTimer.Start(25);
}

void FilePanel::ApplyScanBatch(wxTimerEvent&)
{
    if(!m_scan)
        return;
    // Each scan has its own mailbox. Clear destroys that mailbox before a new scan starts.
    const auto batch = m_scan->Take();
    if(!batch)
        return;

    for(const auto& entry : batch->entries)
    {
        const auto parent = m_directories.find(entry.path.parent_path());
        const auto name = entry.path.has_filename() ? entry.path.filename() : entry.path;
        const auto item = tree->AppendItem(parent == m_directories.end() ? tree->GetRootItem() : parent->second,
            DisplayPath(name), -1, -1, new TreePath(entry.path));
        if(entry.bytes)
            tree->SetItemText(item, 1, utils::GetDataUnit(*entry.bytes).c_str());
        else
            m_directories.emplace(entry.path, item);
        if(parent != m_directories.end())
        {
            const auto grandparent = tree->GetItemParent(parent->second);
            if(grandparent == tree->GetRootItem() || tree->GetItemParent(grandparent) == tree->GetRootItem())
                tree->Expand(parent->second);
        }
    }
    for(const auto& [directory, bytes] : batch->totals)
    {
        if(const auto item = m_directories.find(directory); item != m_directories.end())
            tree->SetItemText(item->second, 1, utils::GetDataUnit(bytes).c_str());
    }

    if(!batch->error.empty())
    {
        m_ProcessInfo->SetLabelText("Directory scan failed");
        LOG(LogLevel::Error, "Directory scan failed: {}", batch->error);
    }
    else
    {
        m_ProcessInfo->SetLabelText(wxString::FromUTF8(std::format("{}: {} ({} directories, {} files)",
            batch->done ? "Scan complete" : "Scanning", utils::GetDataUnit(batch->bytes),
            batch->directories, batch->files)));
    }

    if(batch->done)
    {
        m_scanTimer.Stop();
        m_scan.reset();
    }
}

FilePanel::~FilePanel()
{
    m_scanTimer.Stop();
    if(m_scan)
        m_scan->Cancel();
}

void FilePanel::ClearTree()
{
    m_scanTimer.Stop();
    if(m_scan)
        m_scan->Cancel();
    m_scan.reset();
    tree->DeleteAllItems();
    m_directories.clear();
    m_ProcessInfo->SetLabelText("No info available");
}
