#pragma once

#include "interface/IModbusRecorder.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

// !\brief One recorded Modbus frame.
class ModbusLogEntry
{
public:
    ModbusLogEntry(uint8_t dir, uint8_t fc, ModbusErrorType error, const uint8_t* data_, size_t data_len,
        std::chrono::steady_clock::time_point timepoint) :
        direction(dir), fcode(fc), error_type(error), last_execution(timepoint)
    {
        if(data_ && data_len)
            data.insert(data.end(), data_, data_ + data_len);
    }

    std::vector<uint8_t> data;
    uint8_t direction;
    uint8_t fcode;
    ModbusErrorType error_type;
    std::chrono::steady_clock::time_point last_execution;
};

// !\brief One recorded special-register (event log) read.
class EventLogEntry
{
public:
    EventLogEntry(std::vector<uint16_t>& data_, std::chrono::steady_clock::time_point timepoint) :
        last_execution(timepoint)
    {
        data = std::move(data_);
    }

    std::vector<uint16_t> data;
    std::chrono::steady_clock::time_point last_execution;
};

// !\brief The frame recording buffer and its CSV export.
//
// This was five loose public members of ModbusEntryHandler - two vectors, a
// cap, a recording flag and a shared mutex - with the trimming and the export
// mixed into a class that also polls, writes registers and loads configuration.
// Nothing here needs a serial port, so it can be exercised on its own.
class ModbusFrameLog
{
public:
    // !\brief Record one frame. Ignored while recording is off.
    void Append(uint8_t direction, uint8_t fcode, ModbusErrorType error, const uint8_t* data, size_t len);

    // !\brief Record one special-register read.
    void AppendEvent(std::vector<uint16_t>& data);

    // !\brief Drop everything once the buffer reaches its cap.
    //
    // The whole buffer is discarded rather than the oldest entries: the GUI
    // renders it by remembering how far it had already inserted, and dropping
    // from the front would silently shift every one of those positions.
    void TrimIfFull();

    void Clear();

    [[nodiscard]] bool IsRecording() const { return m_IsRecording.load(std::memory_order_relaxed); }
    void SetRecording(bool recording) { m_IsRecording.store(recording, std::memory_order_relaxed); }

    void SetMaxEntries(size_t max_entries) { m_MaxEntries.store(max_entries, std::memory_order_relaxed); }
    [[nodiscard]] size_t GetMaxEntries() const { return m_MaxEntries.load(std::memory_order_relaxed); }

    // !\brief Write the recorded frames as CSV. False when there is nothing to
    // write or the file could not be opened.
    [[nodiscard]] bool ExportFrames(const std::filesystem::path& path,
        std::chrono::steady_clock::time_point start_time) const;

    // !\brief Write the recorded special-register reads as CSV.
    [[nodiscard]] bool ExportEvents(const std::filesystem::path& path,
        std::chrono::steady_clock::time_point start_time) const;

    // The rendering code walks these incrementally, remembering where it left
    // off, so they are exposed rather than copied out on every refresh.
    [[nodiscard]] std::vector<std::unique_ptr<ModbusLogEntry>>& Frames() { return m_Frames; }
    [[nodiscard]] const std::vector<std::unique_ptr<ModbusLogEntry>>& Frames() const { return m_Frames; }
    [[nodiscard]] std::vector<std::unique_ptr<EventLogEntry>>& Events() { return m_Events; }
    [[nodiscard]] const std::vector<std::unique_ptr<EventLogEntry>>& Events() const { return m_Events; }

    // !\brief The lock guarding the two buffers, for callers that iterate them.
    [[nodiscard]] std::mutex& Mutex() const { return m_Mutex; }

private:
    mutable std::mutex m_Mutex;
    std::vector<std::unique_ptr<ModbusLogEntry>> m_Frames;
    std::vector<std::unique_ptr<EventLogEntry>> m_Events;
    std::atomic<size_t> m_MaxEntries{ 30000 };
    std::atomic<bool> m_IsRecording{ false };
};
