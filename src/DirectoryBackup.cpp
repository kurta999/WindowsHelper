#include "pch.hpp"
#include "DirectoryBackupCore.hpp"

BackupEntry::BackupEntry(std::filesystem::path&& from_, std::vector<std::filesystem::path>&& to_, std::vector<std::wstring>&& ignore_list_, int max_backups_,
	bool compress_, bool calculate_hash_, size_t hash_buf_size_) :
	from(std::move(from_)), to(std::move(to_)), ignore_list(std::move(ignore_list_)), max_backups(max_backups_),
	calculate_hash(calculate_hash_), m_Compress(compress_), hash_buf_size(hash_buf_size_)
{
	if(!IsValid())
		return;
}

bool BackupEntry::IsValid() const
{
	if(!std::filesystem::exists(from))
	{
		LOG(LogLevel::Error, "Backup source directory \"{}\" doesn't exists!", from.generic_string());
		return false;
	}

	if(std::filesystem::is_regular_file(from))
	{
		LOG(LogLevel::Error, "Backup source directory \"{}\" is a regular file, it should be directory!", from.generic_string());
		return false;
	}
	return true;
}

void DirectoryBackup::Init()
{

}

void DirectoryBackup::LoadEntry(const std::string& from, const std::string& to, const std::string& ignore, int max_backups, bool compress_, bool calculate_hash, size_t buffer_size)
{
	std::filesystem::path from_path = from;

	std::vector<std::filesystem::path> to_path;
	boost::split(to_path, to, [](char input) { return input == '|'; }, boost::algorithm::token_compress_on);

	std::wstring ignore_w;
	utils::MBStringToWString(ignore, ignore_w);
	std::vector<std::wstring> ignore_list;
	boost::split(ignore_list, ignore_w, [](wchar_t input) { return input == L'|'; }, boost::algorithm::token_compress_on);

	AddEntry(BackupEntry(std::move(from_path), std::move(to_path), std::move(ignore_list),
		max_backups, compress_, calculate_hash, buffer_size));
}

std::size_t DirectoryBackup::AddEntry(BackupEntry entry)
{
	std::scoped_lock lock(m_StateMutex);
	m_Backups.push_back(std::move(entry));
	return m_Backups.size() - 1;
}

bool DirectoryBackup::RemoveEntry(std::size_t id)
{
	std::scoped_lock lock(m_StateMutex);
	if(id >= m_Backups.size())
		return false;
	m_Backups.erase(m_Backups.begin() + static_cast<std::ptrdiff_t>(id));
	return true;
}

bool DirectoryBackup::UpdateEntry(std::size_t id, BackupEntry entry)
{
	std::scoped_lock lock(m_StateMutex);
	if(id >= m_Backups.size())
		return false;
	m_Backups[id] = std::move(entry);
	return true;
}

std::optional<BackupEntry> DirectoryBackup::GetEntry(std::size_t id) const
{
	std::scoped_lock lock(m_StateMutex);
	if(id >= m_Backups.size())
		return std::nullopt;
	return m_Backups[id];
}

std::vector<BackupEntry> DirectoryBackup::GetEntries() const
{
	std::scoped_lock lock(m_StateMutex);
	return m_Backups;
}

void DirectoryBackup::SetBackupTimeFormat(std::string format)
{
	std::scoped_lock lock(m_StateMutex);
	m_BackupTimeFormat = std::move(format);
}

std::string DirectoryBackup::GetBackupTimeFormat() const
{
	std::scoped_lock lock(m_StateMutex);
	return m_BackupTimeFormat;
}

std::string DirectoryBackup::GetCurrentFile() const
{
	std::scoped_lock lock(m_StateMutex);
	return m_CurrentFile;
}

void DirectoryBackup::SetCurrentFile(std::string current_file)
{
	std::scoped_lock lock(m_StateMutex);
	m_CurrentFile = std::move(current_file);
}

void DirectoryBackup::BackupFile(int id)
{
	if(id >= 0)
	{
		auto backup = GetEntry(static_cast<std::size_t>(id));
		if(!backup)
			return;
		if(backup_future.valid())
			backup_future.get();
		backup_future = std::async(std::launch::async,
			[this, backup = std::move(*backup)] { DoBackup(backup); });
	}
}

bool DirectoryBackup::IsInProgress() const
{
	bool ret = false;
	if(backup_future.valid())
		ret = backup_future.wait_for(std::chrono::nanoseconds(1)) != std::future_status::ready;
	return ret;
}

void DirectoryBackup::Clear()
{
	std::scoped_lock lock(m_StateMutex);
	m_Backups.clear();
}

void DirectoryBackup::DoBackup(const BackupEntry& backup)
{
	const auto started_at = std::chrono::steady_clock::now();

	if(!backup.IsValid())
		return;
	if(auto* event_sink = m_EventSink.load(std::memory_order_acquire))
		event_sink->OnBackupStarted();
	m_IsCancelled = false;
	BackupRotation(backup);

	std::vector<std::string> ignore_rules;
	ignore_rules.reserve(backup.ignore_list.size());
	for(const auto& rule : backup.ignore_list)
		ignore_rules.push_back(std::filesystem::path(rule).generic_string());
	const auto source_metrics = backup_core::MeasureSource(backup.from, ignore_rules);
	if(!source_metrics.success)
		LOG(LogLevel::Warning, "Could not calculate complete backup metrics: {}", source_metrics.error);

	std::filesystem::path backup_name = backup.from.filename();
	const auto backup_time_format = GetBackupTimeFormat();
	if(!backup_time_format.empty())
	{
		time_t current_time;
		time(&current_time);
		std::tm* now = std::localtime(&current_time);
		char datetime[64];
		strftime(datetime, sizeof(datetime), backup_time_format.c_str(), now);
		backup_name += datetime;
	}
	else
	{
		LOG(LogLevel::Warning, "Backup time isn't set, backup functionality might not work as expected!");
	}

	/* The progress text feeds a tray tooltip, so it is refreshed every few
	   seconds rather than once per file. */
	auto last_progress = std::chrono::steady_clock::now();
	const auto report_progress = [this, &last_progress](const std::filesystem::path& source_path) {
		const auto now = std::chrono::steady_clock::now();
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_progress).count();
		if(elapsed > 3500 || GetCurrentFile().empty())
		{
			SetCurrentFile(source_path.generic_string());
			last_progress = now;
		}
	};

	backup_core::Options options;
	options.ignore_rules = ignore_rules;
	options.cancelled = &m_IsCancelled;
	options.verify_hash = backup.calculate_hash;
	options.hash_buffer_bytes = backup.hash_buf_size * 1024 * 1024;
	options.after_copy_file = [&report_progress](const std::filesystem::path& source_path, const std::filesystem::path&) {
		report_progress(source_path);
	};
	options.after_create_directory = [this, &report_progress](const std::filesystem::path& source_path, const std::filesystem::path& destination_path) {
		report_progress(source_path);
		RestoreAttributes(source_path, destination_path);
	};
	if(backup.m_Compress)
	{
		options.compressor = [this](const std::filesystem::path& destination_dir) {
			SetCurrentFile("Compressing");
			return CompressBackup(destination_dir);
		};
	}

	const auto results = backup_core::CopyToDestinations(backup.from, backup.to, backup_name, options);

	bool fail = false;
	size_t dest_count = 0;
	for(const auto& result : results)
	{
		if(result.success)
		{
			++dest_count;
			continue;
		}

		fail = true;
		if(result.cancelled)
			LOG(LogLevel::Normal, "Backup was cancelled by user");
		else if(result.hash_mismatch)
			LOG(LogLevel::Critical, "Hash mismatch, destination dir: {}", result.destination.generic_string());
		else
			LOG(LogLevel::Error, "Backup to \"{}\" failed: {}", result.destination.generic_string(), result.error);
	}

	const auto finished_at = std::chrono::steady_clock::now();
	if(auto* event_sink = m_EventSink.load(std::memory_order_acquire))
	{
		BackupSummary summary;
		summary.success = !fail && !m_IsCancelled;
		summary.duration_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(finished_at - started_at).count();
		summary.file_count = source_metrics.file_count;
		summary.bytes_copied = static_cast<size_t>(source_metrics.bytes);
		summary.destination_count = dest_count;
		if(!backup.to.empty())
			summary.destination = backup.to.front();
		event_sink->OnBackupFinished(summary);
	}
	SetCurrentFile({});
}

void DirectoryBackup::BackupRotation(const BackupEntry& backup)
{
	for(auto& t : backup.to)
	{
		if(!std::filesystem::exists(t))  /* not needed to go file checking when even the directory doesns't exists */
		{
			std::error_code ec;
			std::filesystem::create_directory(t, ec);
			if(ec)
			{
				LOG(LogLevel::Error, "Error with create_directory ({}): {}", t.generic_string(), ec.message());
			}
			continue;
		}

		if(!backup_core::RotateOwnedBackups(t, backup.from.filename().string(), backup.max_backups))
			LOG(LogLevel::Error, "Failed to rotate one or more backups in {}", t.generic_string());
	}
}

void DirectoryBackup::RestoreAttributes(const std::filesystem::path& src, const std::filesystem::path& dst)
{
#ifdef _WIN32
	const DWORD attributes = GetFileAttributesW(src.generic_wstring().c_str());
	if(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0)
		SetFileAttributesW(dst.generic_wstring().c_str(), attributes);
#else
	(void)src;
	(void)dst;
#endif
}

bool DirectoryBackup::CompressBackup(const std::filesystem::path& dst)
{
	bool ret = true;

	std::string cmdline = std::format("7z a \"{}\" \"{}\"", dst.generic_string(), dst.generic_string());

	/* The uncompressed directory is removed by the caller once the archive is
	   confirmed, so a failed compression leaves the copy in place. */
	std::string result = utils::exec(cmdline.c_str());
	if(result.find("Everything is Ok") == std::string::npos)
	{
		LOG(LogLevel::Error, "Failed to compress backup with command line arguments: {}", cmdline);
		ret = false;
	}
	return ret;
}
