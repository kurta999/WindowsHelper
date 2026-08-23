#include "pch_core.hpp"
#include "DidHandler.hpp"
#include "utils/XmlDocument.hpp"
#include "Logger.hpp"
#include "Utils.hpp"

using namespace std::chrono_literals;

constexpr const char* DID_LIST_FILENAME = "DidList.xml";

constexpr uint8_t MAX_EXTENDED_SESSION_RETRIES = 5;
constexpr auto UDS_TIMEOUT_FOR_RESPONSE = 12000ms;

constexpr auto MAIN_THREAD_SLEEP = 350ms;

DidHandler::DidHandler(IDidLoader& loader, IDidLoader& cache_loader, CanEntryHandler* can_handler) :
    m_loader(loader), m_cache_loader(cache_loader), m_can_handler(can_handler), m_Semaphore(0)
{

}

DidHandler::~DidHandler()
{
    /* Stop taking new responses first, then wake and join the worker, and only
       then drop the queues. Clearing them while the worker was still walking
       them left it popping an already empty queue. */
    m_can_handler->UnregisterObserver(this);

    m_IsAborted = true;
    if(m_worker)
        m_worker->request_stop();
    {
        std::scoped_lock lock(m_CanMessageMutex);
        m_ResponseAborted = true;
    }
    m_CanMessageCv.notify_all();
    m_Semaphore.release();
    m_worker.reset(nullptr);

    std::scoped_lock lock(m);
    m_PendingDidReads.clear();
    m_PendingDidWrites.clear();
}

void DidHandler::Init()
{
    m_loader.Load(DID_LIST_FILENAME, m_DidList);
    m_cache_loader.Load(DID_CACHE_FILENAME, m_DidList);
    m_worker = std::make_unique<std::jthread>(std::bind_front(&DidHandler::WorkerThread, this));
    if(m_worker)
        utils::SetThreadName(*m_worker, "DidHandler");
    m_can_handler->RegisterObserver(this);
}

bool DidHandler::SaveChache() const
{
    std::filesystem::path cache_path = DID_CACHE_FILENAME;
    bool ret = m_cache_loader.Save(cache_path, m_DidList);
    return ret;
}

void DidHandler::AddDidToReadQueue(uint16_t did)
{
    /* Queued from the GUI thread while the worker walks the same queue. */
    std::scoped_lock lock(m);
    m_PendingDidReads.push_back(did);
}

void DidHandler::WriteDid(uint16_t did, uint8_t* data_to_write, uint16_t size)
{
    std::scoped_lock lock(m);
    m_PendingDidWrites[did] = std::string(data_to_write, data_to_write + size);
}

void DidHandler::NotifyDidUpdate()
{
    m_Semaphore.release();
}

void DidHandler::AbortDidUpdate()
{
    {
        std::unique_lock lock{ m };
        m_PendingDidReads.clear();
        m_PendingDidWrites.clear();
    }

    m_IsAborted = true;

    {
        /* Signalled through a dedicated flag: stuffing a sentinel into the
           length made every later bounds check read a bogus size. */
        std::scoped_lock lock(m_CanMessageMutex);
        m_ResponseAborted = true;
    }
    m_CanMessageCv.notify_all();

    LOG(LogLevel::Normal, "In progress DID updating has been aborted");
}

void DidHandler::OnFrameOnBus(uint32_t frame_id, uint8_t* data, uint16_t size)
{

}

void DidHandler::OnIsoTpDataReceived(uint32_t frame_id, uint8_t* data, uint16_t size)
{
    if(data == nullptr || size == 0)
        return;

    /* The transport is allowed to hand us more than we can hold; clamp rather
       than overflowing the buffer. */
    const uint16_t copy_len = static_cast<uint16_t>(
        std::min<std::size_t>(size, sizeof(m_IsoTpBuffer)));
    if(copy_len != size)
        LOG(LogLevel::Warning, "ISO-TP response truncated from {} to {} bytes", size, copy_len);

    std::string hex;
    {
        /* Same mutex the waiter's condition variable uses, so the bytes and the
           length that describes them are always published together. */
        std::scoped_lock lock(m_CanMessageMutex);
        memcpy(m_IsoTpBuffer, data, copy_len);
        m_IsoTpBufLen = copy_len;
        utils::ConvertHexBufferToString((const char*)m_IsoTpBuffer, copy_len, hex);
    }
    m_CanMessageCv.notify_all();

    LOG(LogLevel::Debug, "OnIsoTpFrameReceived: {} | \"{}\"", copy_len, hex);
}

uint8_t DidHandler::ResponseByte(std::size_t index) const noexcept
{
    return index < m_Response.size() ? m_Response[index] : static_cast<uint8_t>(0);
}

std::string DidHandler::ResponsePayload(std::size_t header_size) const
{
    if(m_Response.size() <= header_size)
        return {};
    return std::string(m_Response.begin() + header_size, m_Response.end());
}

XmlDidLoader::~XmlDidLoader()
{

}

XmlDidCacheLoader::~XmlDidCacheLoader()
{

}

bool XmlDidLoader::Load(const std::filesystem::path& path, DidMap& m)
{
    auto document = utils::xml::Load(path);
    if(!document)
        return false;

    boost::property_tree::ptree& pt = *document;
    try
    {
        for(const boost::property_tree::ptree::value_type& v : pt.get_child("DidListXml")) /* loop over each entry */
        {
            std::string did_str = v.second.get_child("DID").get_value<std::string>();

            /* static_cast<uint16_t> after std::stoi truncated a DID above
               0xFFFF instead of rejecting it; TryParse range-checks at the
               target width. */
            const std::optional<uint16_t> parsed_did = utils::TryParse<uint16_t>(
                did_str, utils::ParseMode::Whole, 16);
            if(!parsed_did)
            {
                LOG(LogLevel::Error, "Invalid DID format, expected hexadecimal 0-FFFF (DID: {})", did_str);
                continue;
            }
            const uint16_t did = *parsed_did;

            const auto it = std::find_if(m.cbegin(), m.cend(), [&did](const auto& item) { return item.second->id == did; });
            if(it != m.cend())
            {
                LOG(LogLevel::Warning, "DID {} has been already added to the list, skipping this one", did_str);
                continue;
            }

            std::string type_str = v.second.get_child("Type").get_value<std::string>();
            DidEntryType did_value_type = GetTypeFromString(type_str);
            if(did_value_type == DidEntryType::DET_INVALID)
            {
                /* Formatted from the parsed value, not the text: "{:X}" on a string
                   throws a format_error, and that used to escape the loop and take the
                   whole DID list down with it. */
                LOG(LogLevel::Warning, "Invalid type used for DID: {:X}, type: {}", did, type_str);
                continue;
            }

            /* A missing or malformed Length has always meant 0; the bare
               catch(...) that expressed that is now the fallback argument. */
            const std::string str_len = v.second.get_child("Length").get_value<std::string>();
            const size_t len = utils::ParseOr<size_t>(str_len, 0);

            std::unique_ptr<DidEntry> entry = std::make_unique<DidEntry>(did, did_value_type, v.second.get_child("Name").get_value<std::string>(),
                v.second.get_child("Min").get_value<std::string>(), v.second.get_child("Max").get_value<std::string>(), len);
            m[did] = std::move(entry);
        }
    }
    catch(const std::exception& e)
    {
        /* utils::xml::Load already reported anything that was not well-formed,
           so what reaches here is a document that parsed but does not contain
           what this loader expects - a missing element or an unreadable value. */
        LOG(LogLevel::Error, "Malformed {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}

bool XmlDidLoader::Save(const std::filesystem::path& path, const DidMap& m) const
{
    boost::property_tree::ptree pt;
    auto& root_node = pt.add_child("DidListXml", boost::property_tree::ptree{});
    for(auto& i : m)
    {
        /* Every element Load() reads, spelled the way it reads them. This used
           to write <ID> and leave Type and Length out entirely, so a saved DID
           list was one the loader could not read back. */
        auto& frame_node = root_node.add_child("DidEntry", boost::property_tree::ptree{});
        frame_node.add("DID", std::format("{:X}", i.second->id));
        frame_node.add("Name", i.second->name);
        frame_node.add("Type", GetStringFromType(i.second->type));
        frame_node.add("Length", i.second->len);
        frame_node.add("Min", i.second->min);
        frame_node.add("Max", i.second->max);
    }

    return utils::xml::Save(path, pt);
}

bool XmlDidCacheLoader::Load(const std::filesystem::path& path, DidMap& m)
{
    if(!std::filesystem::exists(path))
    {
        LOG(LogLevel::Normal, "DID cache is missing ({}), skip loading", path.generic_string());
        return false;
    }

    auto document = utils::xml::Load(path);
    if(!document)
        return false;

    boost::property_tree::ptree& pt = *document;
    try
    {
        for(const boost::property_tree::ptree::value_type& v : pt.get_child("DidCacheXml")) /* loop over each entry */
        {
            std::string did_str = v.second.get_child("DID").get_value<std::string>();
            const std::optional<uint16_t> parsed_did = utils::TryParse<uint16_t>(
                did_str, utils::ParseMode::Whole, 16);
            if(!parsed_did)
            {
                LOG(LogLevel::Error, "Invalid DID format, expected hexadecimal 0-FFFF (DID: {})", did_str);
                continue;
            }
            const uint16_t did = *parsed_did;

            auto did_it = m.find(did);
            if(did_it == m.end())
            {
                LOG(LogLevel::Warning, "DID {} from cache isn't found on map, skipping...", did_str);
                continue;
            }

            did_it->second->value_str = v.second.get_child("Value").get_value<std::string>();

            const std::string nrc_str = v.second.get_child("NRC").get_value<std::string>();
            const std::optional<uint16_t> parsed_nrc = utils::TryParse<uint16_t>(
                nrc_str, utils::ParseMode::Whole, 16);
            if(!parsed_nrc)
            {
                LOG(LogLevel::Error, "Invalid NRC format, expected hexadecimal 0-FFFF (NRC: {})", nrc_str);
                continue;
            }
            did_it->second->nrc = *parsed_nrc;

            std::string last_update_str = v.second.get_child("Timestamp").get_value<std::string>();
            if(!last_update_str.empty())
                did_it->second->last_update = boost::posix_time::from_iso_extended_string(last_update_str);
        }
    }
    catch(const std::exception& e)
    {
        /* utils::xml::Load already reported anything that was not well-formed,
           so what reaches here is a document that parsed but does not contain
           what this loader expects - a missing element or an unreadable value. */
        LOG(LogLevel::Error, "Malformed {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}

bool XmlDidCacheLoader::Save(const std::filesystem::path& path, const DidMap& m) const
{
    boost::property_tree::ptree pt;
    auto& root_node = pt.add_child("DidCacheXml", boost::property_tree::ptree{});
    for(auto& i : m)
    {
        auto& frame_node = root_node.add_child("DidCache", boost::property_tree::ptree{});
        frame_node.add("DID", std::format("{:X}", i.second->id));
        frame_node.add("Value", i.second->value_str);
        frame_node.add("NRC", std::format("{:X}", i.second->nrc));

        std::string last_update_str;
        if(!i.second->last_update.is_not_a_date_time())
            last_update_str = boost::posix_time::to_iso_extended_string(i.second->last_update);
        frame_node.add("Timestamp", last_update_str);
    }

    return utils::xml::Save(path, pt);
}

DidEntryType XmlDidLoader::GetTypeFromString(const std::string_view& input)
{
    auto ret = std::find_if(m_DidEntryTypeMap.cbegin(), m_DidEntryTypeMap.cend(), [&input](const auto& item) { return item.second == input; });
    if(ret == m_DidEntryTypeMap.cend())
        return DidEntryType::DET_INVALID;
    return ret->first;
}

const std::string_view XmlDidLoader::GetStringFromType(DidEntryType type)
{
    auto it = m_DidEntryTypeMap.find(type);
    if(it != m_DidEntryTypeMap.end())
        return it->second;
    return m_DidEntryTypeMap[DidEntryType::DET_INVALID];
}

bool DidHandler::SendUdsFrameAndWaitForResponse(std::vector<uint8_t> frame)
{
    if(!m_can_handler)
        return false;

    {
        std::scoped_lock lock(m_CanMessageMutex);
        m_IsoTpBufLen = 0;
        m_ResponseAborted = false;
        m_Response.clear();
    }
    m_can_handler->SendIsoTpFrame(m_can_handler->GetDefaultEcuId(), frame.data(), static_cast<uint16_t>(frame.size()));
    LOG(LogLevel::Verbose, "DidHandler::SendUdsFrameAndWaitForResponse");

    bool ret = WaitForResponse();
    return ret;
}

bool DidHandler::WaitForResponse()
{
    std::string hex;
    std::size_t response_size = 0;
    {
        std::unique_lock lk(m_CanMessageMutex);
        auto now = std::chrono::system_clock::now();
        const bool signalled = m_CanMessageCv.wait_until(lk, now + UDS_TIMEOUT_FOR_RESPONSE,
            [this]() { return m_IsoTpBufLen != 0 || m_ResponseAborted; });

        if(!signalled)
        {
            LOG(LogLevel::Verbose, "DidHandler::Timeout");
            return false;
        }

        if(m_ResponseAborted)
        {
            m_Response.clear();
            return false;
        }

        /* Take a private copy while the lock is held. Everything downstream
           parses this snapshot, so a frame arriving mid-parse cannot change
           the bytes under it. */
        const std::size_t length = std::min<std::size_t>(m_IsoTpBufLen.load(), sizeof(m_IsoTpBuffer));
        m_Response.assign(m_IsoTpBuffer, m_IsoTpBuffer + length);
        response_size = length;
        utils::ConvertHexBufferToString((const char*)m_Response.data(), response_size, hex);
    }

    LOG(LogLevel::Verbose, "DidHandler::Finished waiting. Response len: {} | \"{}\"", response_size, hex);
    return true;
}

void DidHandler::ProcessReadDidResponse(std::unique_ptr<DidEntry>& entry)
{
    std::unique_lock lock(m);
    entry->nrc = 0x0;
    entry->last_update = boost::posix_time::second_clock::local_time();

    /* Response layout for a positive read: 0x62, DID high, DID low, payload... */
    constexpr std::size_t UDS_READ_HEADER_SIZE = 3;

    switch(entry->type)
    {
        case DET_UI8:
        {
            uint8_t val = ResponseByte(3);
            entry->value_str = std::format("{:X}", val);
            break;
        }
        case DET_UI16:
        {
            const uint16_t val = static_cast<uint16_t>(
                static_cast<uint16_t>(ResponseByte(3)) |
                static_cast<uint16_t>(ResponseByte(4) << 8));
            entry->value_str = std::format("{:X}", val);
            break;
        }
        case DET_UI32:
        {
            const uint32_t val =
                static_cast<uint32_t>(ResponseByte(3)) |
                (static_cast<uint32_t>(ResponseByte(4)) << 8) |
                (static_cast<uint32_t>(ResponseByte(5)) << 16) |
                (static_cast<uint32_t>(ResponseByte(6)) << 24);
            entry->value_str = std::format("{:X}", val);
            break;
        }
        case DET_UI64:
        {
            const uint64_t val =
                static_cast<uint64_t>(ResponseByte(3)) |
                (static_cast<uint64_t>(ResponseByte(4)) << 8) |
                (static_cast<uint64_t>(ResponseByte(5)) << 16) |
                (static_cast<uint64_t>(ResponseByte(6)) << 24) |
                (static_cast<uint64_t>(ResponseByte(7)) << 32) |
                (static_cast<uint64_t>(ResponseByte(8)) << 40) |
                (static_cast<uint64_t>(ResponseByte(9)) << 48) |
                (static_cast<uint64_t>(ResponseByte(10)) << 56);
            entry->value_str = std::format("{:X}", val);
            break;
        }
        case DET_STRING:
        {
            entry->value_str = ResponsePayload(UDS_READ_HEADER_SIZE);
            break;
        }
        case DET_BYTEARRAY:
        {
            const std::string response = ResponsePayload(UDS_READ_HEADER_SIZE);
            std::string hex;
            utils::ConvertHexBufferToString(response.data(), response.length(), hex);

            entry->value_str = hex;
            break;
        }
        default:
        {
            break;
        }
    }

    /* An abort can have dropped the entry while its answer was still in
       flight, so the queue is not guaranteed to still hold it. */
    if(!m_PendingDidReads.empty())
        m_PendingDidReads.pop_front();
    m_UpdatedDids.push_back(entry->id);

    LOG(LogLevel::Verbose, "Received response for DID: {:X} | \"{}\"", entry->id, entry->value_str);
}

void DidHandler::MarkDidUpdated(uint16_t did)
{
    std::scoped_lock lock(m);
    m_UpdatedDids.push_back(did);
}

void DidHandler::SetDidNrc(std::unique_ptr<DidEntry>& entry, uint8_t nrc)
{
    std::scoped_lock lock(m);
    entry->nrc = nrc;
}

void DidHandler::SetDidNrcAndTimestamp(std::unique_ptr<DidEntry>& entry, uint8_t nrc)
{
    std::scoped_lock lock(m);
    entry->nrc = nrc;
    entry->last_update = boost::posix_time::second_clock::local_time();
}

void DidHandler::ProcessRejectedNrc(std::unique_ptr<DidEntry>& entry)
{
    LOG(LogLevel::Warning, "Rejected");
    std::unique_lock lock(m);
    entry->nrc = 0x10;
    entry->last_update = boost::posix_time::second_clock::local_time();
    if(!m_PendingDidReads.empty())
        m_PendingDidReads.pop_front();
}

void DidHandler::HandleDidReading(std::stop_token& token)
{
    uint8_t extended_session_retry_count = 0;
    while(!token.stop_requested() && !m_IsAborted)
    {
        {
            /* The queue can be emptied by an abort or by teardown between two
               passes, so the emptiness check and the read of the front element
               have to happen under the same lock. */
            uint16_t curr_did = 0;
            {
                std::scoped_lock lock(m);
                if(m_PendingDidReads.empty())
                    break;
                curr_did = m_PendingDidReads.front();
            }

            auto& did_it = m_DidList[curr_did];

            //m_PendingDids.pop_front();

            bool is_ok = SendUdsFrameAndWaitForResponse({ 0x10, 0x03 });
            if(is_ok)
            {
                extended_session_retry_count = 0;
                m_IsoTpBufLen = 0;
                uint8_t data[3] = { 0x22 };
                data[1] = did_it->id >> 8 & 0xFF;
                data[2] = did_it->id & 0xFF;
                is_ok = SendUdsFrameAndWaitForResponse(std::vector<uint8_t>(data, data + 3));
                if(is_ok)
                {
                    {
                        std::unique_lock lock{ m };
                        m_CanMessageCv.wait_for(lock, token, 50ms, []() { return 0 == 1; });
                    }

                    if(ResponseByte(0) == 0x62)
                    {
                        ProcessReadDidResponse(did_it);
                    }
                    else if(ResponseByte(0) == 0x7F)
                    {
                        LOG(LogLevel::Warning, "7F received for DID ({:X} {:X}): {:X}", ResponseByte(1), ResponseByte(2), did_it->id);
                        if(ResponseByte(1) == 0x22 && ResponseByte(2) == 0x78)  /* Response pending */
                        {
                            while(!token.stop_requested() && !m_IsAborted)
                            {
                                m_IsoTpBufLen = 0;
                                bool is_recv_ok = WaitForResponse();

                                if(!is_recv_ok)
                                {
                                    LOG(LogLevel::Warning, "Pending response timeout");
                                    break;
                                }

                                if(ResponseByte(0) == 0x62)
                                {
                                    ProcessReadDidResponse(did_it);
                                    break;
                                }
                                else if(ResponseByte(1) == 0x22 && ResponseByte(2) == 0x78)
                                {
                                    LOG(LogLevel::Warning, "Pending response NRC 78");
                                    SetDidNrc(did_it, 0x78);
                                }
                                else if(ResponseByte(2) == 0x10)
                                {
                                    ProcessRejectedNrc(did_it);
                                    break;
                                }
                                else if(ResponseByte(1) == 0x22 && (ResponseByte(2) >= 0x11 && ResponseByte(2) <= 0x93))  /* byte 1 echoes the request SID, byte 2 is the NRC */
                                {
                                    LOG(LogLevel::Warning, "Pending response general NRC: {}", ResponseByte(2));
                                    SetDidNrcAndTimestamp(did_it, ResponseByte(2));
                                    break;
                                }
                                else
                                {
                                    LOG(LogLevel::Warning, "Pending response else case: {}", ResponseByte(1));
                                }
                                MarkDidUpdated(curr_did);
                            }

                            LOG(LogLevel::Warning, "Pending response base");
                        }
                        else
                        {
                            if(ResponseByte(2) == 0x10)  /* Rejected */
                            {
                                ProcessRejectedNrc(did_it);
                            }
                            else if(ResponseByte(1) == 0x22 && (ResponseByte(2) >= 0x11 && ResponseByte(2) <= 0x93))  /* byte 1 echoes the request SID, byte 2 is the NRC */
                            {
                                LOG(LogLevel::Warning, "Pending response general NRC: {}", ResponseByte(2));
                                SetDidNrcAndTimestamp(did_it, ResponseByte(2));
                                break;
                            }
                            else
                            {
                                LOG(LogLevel::Warning, "Unimplemented NRC received, rejecting this DID");
                                ProcessRejectedNrc(did_it);
                                SetDidNrc(did_it, ResponseByte(2));
                            }
                        }
                        MarkDidUpdated(curr_did);
                    }
                    else if(ResponseByte(0) == 0x50)
                    {
                        LOG(LogLevel::Verbose, "Ignoring extended session response");
                    }
                }
            }
            else
            {
                if(++extended_session_retry_count > MAX_EXTENDED_SESSION_RETRIES)
                {
                    LOG(LogLevel::Error, "No response for extended session after {} retries, abort questioning.", MAX_EXTENDED_SESSION_RETRIES);
                    extended_session_retry_count = 0;
                    {
                        std::scoped_lock lock(m);
                        m_PendingDidReads.clear();
                    }
                    break;
                }
            }
        }

        {
            std::unique_lock lock{ m };
            m_CanMessageCv.wait_for(lock, token, MAIN_THREAD_SLEEP, []() { return 0 == 1; });
        }
    }
}

void DidHandler::HandleDidWriting(std::stop_token& token)
{
    /* A write queued from the GUI while this loop runs would otherwise
       invalidate the iteration, so work from a snapshot. */
    std::map<uint16_t, std::string> pending_writes;
    {
        std::scoped_lock lock(m);
        pending_writes = m_PendingDidWrites;
    }

    if(pending_writes.size() > 0 && !token.stop_requested() && !m_IsAborted)
    {
        for(auto& [did, raw_value] : pending_writes)
        {
            bool is_ok = SendUdsFrameAndWaitForResponse({ 0x10, 0x03 });
            if(is_ok)
            {
                m_IsoTpBufLen = 0;
                std::vector<uint8_t> data_to_write = {0x2E};
                data_to_write.push_back(did >> 8 & 0xFF);
                data_to_write.push_back(did & 0xFF);
                std::copy(raw_value.begin(), raw_value.end(), std::back_inserter(data_to_write));

                is_ok = SendUdsFrameAndWaitForResponse(data_to_write);
                if(is_ok)
                {
                    if(ResponseByte(0) == 0x6E)
                    {
                        LOG(LogLevel::Warning, "Did write OK");
                    }
                    else if(ResponseByte(0) == 0x7F)
                    {
                        LOG(LogLevel::Warning, "7F received for write DID ({:X} {:X}): {:X}", ResponseByte(1), ResponseByte(2), did);
                        if(ResponseByte(1) == 0x2E && ResponseByte(2) == 0x78)  /* Response pending */
                        {
                            while(!token.stop_requested() && !m_IsAborted)
                            {
                                m_IsoTpBufLen = 0;
                                bool is_recv_ok = WaitForResponse();

                                if(!is_recv_ok)
                                {
                                    LOG(LogLevel::Warning, "Pending response timeout");
                                    break;
                                }

                                if(ResponseByte(0) == 0x6E)
                                {
                                    LOG(LogLevel::Warning, "Did write OK");
                                    break;
                                }
                                else if(ResponseByte(1) == 0x2E && ResponseByte(2) == 0x78)
                                {
                                    LOG(LogLevel::Warning, "Pending response NRC 78");
                                }
                                else if(ResponseByte(2) == 0x10)
                                {
                                    LOG(LogLevel::Warning, "Did write rejected");
                                    break;
                                }
                                else
                                {
                                    LOG(LogLevel::Warning, "Pending write response else case: {}", ResponseByte(1));
                                }
                            }

                            LOG(LogLevel::Warning, "Pending response base");
                        }
                        else
                        {
                            if(ResponseByte(2) == 0x10)  /* Rejected */
                            {
                                LOG(LogLevel::Warning, "Did write rejected");
                            }
                        }
                    }
                    else if(ResponseByte(0) == 0x50)
                    {
                        LOG(LogLevel::Verbose, "Ignoring extended session response");
                    }
                }
            }

            {
                std::unique_lock lock{ m };
                m_CanMessageCv.wait_for(lock, token, MAIN_THREAD_SLEEP, []() { return 0 == 1; });
            }
        }

        {
            std::unique_lock lock{ m };
            m_PendingDidWrites.clear();
        }
    }
    m_IsAborted = false;
}

void DidHandler::WorkerThread(std::stop_token token)
{
    while(!token.stop_requested())
    {
        m_Semaphore.acquire();
        HandleDidReading(token);
        HandleDidWriting(token);
    }
}